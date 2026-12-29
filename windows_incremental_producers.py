"""Opt-in task-local persistent native producer builds.

The caller holds the workspace lock. Historical per-job artifacts are never
promoted to cache. A generation is sealed only after successful installation.
"""
from pathlib import Path
import os
import json
import sys
import uuid
from windows_incremental import tree_digest, hash_json, sha, plain, cache_hit, seal_config, cache_lock
from windows_meson_cache import plan, invalidate_before_build, finish, save

def inventory(root, source=None):
    root=plain(root,directory=True)
    out={}
    todo=[root]
    while todo:
        d=todo.pop()
        for p in d.iterdir():
            if p==root/"producer.json":continue
            if source is not None and p==root/"build/src":
                if p.resolve(strict=True)!=source.resolve():raise ValueError("invalid FFmpeg source link")
                continue
            if p.is_dir():todo.append(plain(p,directory=True))
            else:out[p.relative_to(root).as_posix()]=sha(plain(p))
    return out

def generation(ns,key,reconfigure,source=None):
    pointer=ns/(key+".active.json")
    if pointer.exists() and not reconfigure:
        name=json.loads(plain(pointer).read_text(encoding="utf-8"))["generation"]
        if name!=Path(name).name or not name.startswith(key+"-"):raise ValueError("bad producer pointer")
        g=plain(ns/name,directory=True)
        r=json.loads(plain(g/"producer.json").read_text(encoding="utf-8"))
        if r["key"]!=key or r["inventory"]!=inventory(g,source):raise ValueError("producer cache changed; use --reconfigure")
        return g,pointer,r
    g=ns/(key+"-"+uuid.uuid4().hex[:12]);g.mkdir()
    return g,pointer,None

def complete(g,p,key,source=None,**proof):
    record={"key":key,"inventory":inventory(g,source),**proof}
    save(g/"producer.json",record);save(p,{"generation":g.name})
    return record

# Only pass the actual environment used by native producer subprocesses.
# In particular, invocation IDs, opaque executor credentials, session
# tokens, PWD and transient Python/MSYS settings do not reach the build.
ENV_KEYS = frozenset("""
    SYSTEMROOT WINDIR SYSTEMDRIVE COMSPEC PATHEXT HOME USERPROFILE
    HOMEDRIVE HOMEPATH APPDATA LOCALAPPDATA PROGRAMDATA ALLUSERSPROFILE
    PROGRAMFILES PROGRAMFILES(X86) PROGRAMW6432 COMMONPROGRAMFILES
    COMMONPROGRAMFILES(X86) COMMONPROGRAMW6432 USERNAME USERDOMAIN
    OS NUMBER_OF_PROCESSORS PROCESSOR_ARCHITECTURE PROCESSOR_IDENTIFIER
    PROCESSOR_LEVEL PROCESSOR_REVISION LANG LC_ALL TZ PATH
    PKG_CONFIG PKG_CONFIG_PATH PKG_CONFIG_LIBDIR
    CCACHE_DIR CCACHE_COMPILERCHECK CCACHE_BASEDIR CCACHE_DISABLE
""".split())

def producer_env(env,tmp):
    # Windows environment names are case-insensitive. Use a deterministic
    # canonical spelling and reject contradictory input variants.
    child={}
    for name,value in env.items():
        name=name.upper()
        if name in ENV_KEYS:
            if name in child and child[name]!=value:raise ValueError(f"conflicting environment key {name}")
            child[name]=value
    child["TMP"]=child["TEMP"]=str(tmp)
    child["PYTHONDONTWRITEBYTECODE"]="1"
    child["PYTHONUTF8"]="1"
    for key in ("PATH","PKG_CONFIG_PATH"):
        child[key]=os.pathsep.join(p for p in child.get(key,"").split(os.pathsep) if p and Path(p).is_dir())
    child["PKG_CONFIG_LIBDIR"]=child["PKG_CONFIG_PATH"]
    return child

def dep_identity(dep,proof):
    from windows_dependencies import MANIFEST
    dep=plain(dep,directory=True)
    if proof.get("mode") not in (None,"verified-import"):
        raise ValueError("incremental dependency input must have verified manifest")
    manifest=plain(dep/MANIFEST)
    digest=sha(manifest)
    if not proof.get("files") or digest!=proof.get("manifest_sha256"):
        raise ValueError("verified dependency identity changed")
    return {"path":dep.as_posix(),"manifest_sha256":digest,"files":proof["files"]}

def roots_disjoint(roots):
    unique=sorted({plain(p,directory=True) for p in roots.values()},key=lambda p:(len(p.parts),p.as_posix().lower()))
    result=[]
    for p in unique:
        if not any(p.is_relative_to(q) for q in result):result.append(p)
    return {p.as_posix():p for p in result}

def snapshot(dep,dep_proof,roots,files,env):
    # Dependency pack bytes were verified by the workspace caller. That
    # exact verified manifest digest binds all bytes; don't walk it again.
    return {"dependencies":dep_identity(dep,dep_proof),
            "roots":{k:tree_digest(p) for k,p in roots.items()},
            "files":{k:{"path":str(p),"sha256":sha(plain(p))} for k,p in files.items()},
            "env":hash_json(env),"host":sys.getwindowsversion().build}

def setup(ns,env,dep,gcc,msys,tools,cache_exe,make,nasm,dep_proof):
    ns.mkdir(parents=True,exist_ok=True)
    tmp=ns/"tmp";tmp.mkdir(exist_ok=True)
    env=producer_env(env,tmp)
    roots={"compiler":gcc.parent.parent,
           "msys-bin":msys/"usr/bin","msys-etc":msys/"etc",
           "msys-lib":msys/"usr/lib","msys-share":msys/"usr/share",
           "nasm":nasm.parent, "python":Path(sys.executable).parent}
    files={**tools,"make":make,"nasm":nasm}
    if cache_exe:files["ccache"]=cache_exe
    for name,p in list(files.items()):
        if not p.is_relative_to(dep) and not any(p.is_relative_to(r) for r in roots.values()):
            roots["tool-"+name]=p.parent
    system=Path(os.environ["SystemRoot"]).resolve()
    for index,entry in enumerate(env["PATH"].split(os.pathsep)):
        if not entry:continue
        p=Path(entry).resolve(strict=True)
        if not p.is_relative_to(system) and not p.is_relative_to(dep) and not any(p.is_relative_to(r) for r in roots.values()):roots[f"path-{index}"]=p
    from windows_dependencies import PACKS
    packs=[dep/name for name in PACKS]
    def covered(p):
        if not p.is_relative_to(dep):return False
        if not any(p.is_relative_to(pack) for pack in packs):
            raise ValueError("dependency tool lies outside verified manifest packs")
        return True
    for f in files.values():covered(f)
    roots=roots_disjoint({k:p for k,p in roots.items() if not covered(p)})
    if any(dep.is_relative_to(p) for p in roots.values()):
        raise ValueError("tool root improperly encompasses dependency cache")
    identity=snapshot(dep,dep_proof,roots,files,env)
    return env,identity,roots,files

def verify_snapshot(dep,identity,roots,files,env):
    from windows_dependencies import verify
    # Real bytes are read again once after all producer operations. An
    # altered tool/SDK cannot create an accepted job or reusable generation.
    after=snapshot(dep,verify(dep),roots,files,env)
    if identity!=after:raise ValueError("native producer input changed during build")
    return hash_json(after)

def pending_path(g):
    return g.parent/(".pending-"+g.name)

def begin_generation(g):
    # Outside generation so it is not part of inventory. No reset of stale
    # pending markers: explicit --reconfigure makes a different generation.
    try:
        with pending_path(g).open("x",encoding="utf-8") as f:
            f.write("pending input verification\n"); f.flush(); os.fsync(f.fileno())
    except FileExistsError as ex:
        raise ValueError("producer transaction was not verified; use --reconfigure") from ex

def finish_transaction(proofs):
    # Called only after the post byte check and verified job prefix imports.
    for proof in proofs.values():
        pending=plain(pending_path(Path(proof["generation"])))
        pending.unlink()

def ff_signature(source,lp,bd):
    return {"source":tree_digest(source,source=True),
            "libplacebo-sdk":tree_digest(lp),"libbluray-sdk":tree_digest(bd)}

def ff_config_key(ns,b,source,prefix,cmd,env,revisions,identity,signature,script):
    # All bulk-tool bytes already read in the same locked transaction.
    # Bind every actual location, invocation and producer SDK identity.
    return hash_json({"schema":2,"contract_sha256":sha(Path(__file__)),
                      "namespace":str(ns.resolve()),"build":str(b.resolve()),
                      "source":str(source.resolve()),"prefix":str(prefix.resolve()),
                      "argv":list(map(str,cmd)),"environment":hash_json(env),
                      "revisions":revisions,"verified_input":identity,
                      "producer_bytes":signature,"recipe":sha(script)})

def build_lp(ns,source,native,options,identity,meson,ninja,env,run,log,jobs,reconfigure):
    ns.mkdir(exist_ok=True)
    source_identity=tree_digest(source,source=True)
    p=plan(ns,source,native,options,identity,identity,reconfigure=reconfigure)
    stamp=p.generation/"source-tree.json"
    prior=json.loads(plain(stamp).read_text(encoding="utf-8"))["source"] if not p.setup_required and stamp.is_file() else None
    begin_generation(p.generation)
    invalidate_before_build(p)
    if p.setup_required:run(p.setup_args(meson),env,log)
    elif prior!=source_identity:run([ninja,"-C",p.build,"-t","clean"],env,log)
    run([ninja,"-C",p.build,"-j",jobs,"install"],env,log)
    dll=plain(p.prefix/"bin/libplacebo-420.dll")
    if tree_digest(source,source=True)!=source_identity:raise ValueError("libplacebo source changed during build")
    save(stamp,{"source":source_identity})
    finish(p)
    return p.prefix,{"generation":str(p.generation),"setup_required":p.setup_required,
                     "source_tree_sha256":source_identity,"producer_sha256":sha(dll),"seal_sha256":sha(p.generation/"sealed.json")}

def build_bd(ns,source,native,identity,meson,ninja,env,run,log,jobs,reconfigure):
    from windows_bluray import build_bluray
    ns.mkdir(exist_ok=True)
    key=hash_json({"source":tree_digest(source,source=True),"tools":identity,
                   "native":sha(native),"environment":hash_json(env),"helper":sha(Path(__file__).with_name("windows_bluray.py"))})
    g,p,r=generation(ns,key,reconfigure)
    hit=r is not None
    begin_generation(g)
    if not hit:
        local_native=g/"native.ini";local_native.write_bytes(native.read_bytes())
        proof=build_bluray(source,g/"build",g/"prefix",local_native,meson,ninja,env,log,jobs,run)
        r=complete(g,p,key,proof=proof)
    return g/"prefix",r["proof"],{"generation":str(g),"reused":hit,"seal_sha256":sha(g/"producer.json")}

def build_ff(ns,source,identity,roots,files,bash,script,up,lp,gcc,make,nasm,
             jobs,bd,cache_exe,env,run,log,source_revisions,reconfigure):
    ns.mkdir(exist_ok=True)
    signature=ff_signature(source,lp,bd)
    key=hash_json({"source":signature,"revisions":source_revisions,
                   "tools":identity,"recipe":sha(script),"contract":sha(Path(__file__)),
                   "env":hash_json(env),"jobs":jobs})
    g,p,r=generation(ns,key,reconfigure,source);hit=r is not None
    begin_generation(g)
    b=g/"build";prefix=g/"prefix"
    if not hit:b.mkdir()
    cmd=[bash,"--noprofile","--norc",script.as_posix(),source,prefix,up,lp,gcc.parent,make,nasm.parent,jobs,bd,cache_exe or ""]
    before=ff_config_key(ns,b,source,prefix,cmd,env,source_revisions,identity,signature,script)
    if hit:
        if not cache_hit(b,source,prefix,before):raise ValueError("FFmpeg configuration changed; use --reconfigure")
        (g/"producer.json").unlink()
    else:
        run([*cmd,"configure-only"],env,log,b)
        if ff_signature(source,lp,bd)!=signature:raise ValueError("FFmpeg configure source/SDK inputs changed")
        seal_config(b,source,prefix,before)
    run([*cmd,"skip-configure"],env,log,b)
    if (not cache_hit(b,source,prefix,before) or ff_signature(source,lp,bd)!=signature or
            ff_config_key(ns,b,source,prefix,cmd,env,source_revisions,identity,signature,script)!=before):
        raise ValueError("FFmpeg configure identity changed during make")
    for name in ("bin/ffmpeg.exe","bin/ffprobe.exe","bin/avformat-63.dll"):plain(prefix/name)
    r=complete(g,p,key,source,configuration=before)
    return prefix,{"generation":str(g),"configure_hit":hit,"seal_sha256":sha(g/"producer.json")}

def import_prefix(src,dest,proof,kind,source=None):
    """Recheck complete sealed generation, then copy into immutable job inputs."""
    import shutil
    g=Path(proof["generation"])
    if src!=g/"prefix":raise ValueError("unexpected producer prefix")
    if kind=="libplacebo":
        from windows_meson_cache import inventory as meson_inventory
        seal=g/"sealed.json"
        expected=json.loads(plain(seal).read_text(encoding="utf-8"))["files"]
    else:
        seal=g/"producer.json"
        expected=json.loads(plain(seal).read_text(encoding="utf-8"))["inventory"]
    if sha(plain(seal))!=proof["seal_sha256"]:
        raise ValueError("producer seal changed before importing job inputs")
    prefix_files={n[7:]:v for n,v in expected.items() if n.startswith("prefix/")}
    if not prefix_files:raise ValueError("producer SDK has no files")
    if inventory(src)!=prefix_files:raise ValueError("producer prefix changed before import")
    shutil.copytree(src,dest)
    if inventory(dest)!=prefix_files:raise ValueError("job producer copy differs")
    return {"generation_seal_sha256":proof["seal_sha256"],
            "copied_files_sha256":hash_json(prefix_files),"files":len(prefix_files)}
