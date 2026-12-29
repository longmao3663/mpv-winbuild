"""Opt-in task-local persistent native producer builds.

The caller holds the workspace lock. Historical per-job artifacts are never
promoted to cache. A generation is sealed only after successful installation.
"""
from pathlib import Path
import os
import json
import sys
import uuid
from windows_incremental import tree_digest, hash_json, sha, plain, fingerprint, cache_hit, seal_config, cache_lock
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

def setup(ns,env,dep,gcc,msys,tools,cache_exe,make,nasm):
    ns.mkdir(parents=True,exist_ok=True)
    tmp=ns/"tmp";tmp.mkdir(exist_ok=True)
    env=env.copy();env["TMP"]=env["TEMP"]=str(tmp);env["PYTHONDONTWRITEBYTECODE"]="1"
    # Remove unbuilt per-job HDR210/CB1 paths. All retained PATH entries are
    # stable and actually used by the producer subprocess.
    env["PATH"]=os.pathsep.join(p for p in env["PATH"].split(os.pathsep) if Path(p).is_dir())
    env["PKG_CONFIG_PATH"]=os.pathsep.join(p for p in env["PKG_CONFIG_PATH"].split(os.pathsep) if Path(p).is_dir())
    env["PKG_CONFIG_LIBDIR"]=env["PKG_CONFIG_PATH"]
    # Explicit tool closure; redirected roots fail closed rather than use an
    # unverified SDK. System DLLs are host OS identity, not bundled toolchain.
    roots={"dependencies":dep,"compiler":gcc.parent.parent,
           "msys-bin":msys/"usr/bin","msys-etc":msys/"etc",
           "msys-lib":msys/"usr/lib","msys-share":msys/"usr/share",
           "nasm":nasm.parent, "python":Path(sys.executable).parent}
    files={**tools,"make":make,"nasm":nasm}
    if cache_exe:files["ccache"]=cache_exe
    for name,p in list(files.items()):
        if not any(p.is_relative_to(r) for r in roots.values()):
            roots["tool-"+name]=p.parent
    system=Path(os.environ["SystemRoot"]).resolve()
    for index,entry in enumerate(env["PATH"].split(os.pathsep)):
        p=Path(entry).resolve(strict=True)
        if not p.is_relative_to(system) and not any(p.is_relative_to(r) for r in roots.values()):roots[f"path-{index}"]=p
    identity={"roots":{k:tree_digest(p) for k,p in roots.items()},
              "files":{k:{"path":str(p),"sha256":sha(plain(p))} for k,p in files.items()},
              "env":hash_json(env),"host":sys.getwindowsversion().build}
    return env,identity,roots,files

def build_lp(ns,source,native,options,identity,meson,ninja,env,run,log,jobs,reconfigure):
    ns.mkdir(exist_ok=True)
    source_identity=tree_digest(source,source=True)
    p=plan(ns,source,native,options,identity,identity,reconfigure=reconfigure)
    stamp=p.generation/"source-tree.json"
    prior=json.loads(plain(stamp).read_text(encoding="utf-8"))["source"] if not p.setup_required and stamp.is_file() else None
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
    if not hit:
        proof=build_bluray(source,g/"build",g/"prefix",native,meson,ninja,env,log,jobs,run)
        r=complete(g,p,key,proof=proof)
    return g/"prefix",r["proof"],{"generation":str(g),"reused":hit,"seal_sha256":sha(g/"producer.json")}

def build_ff(ns,source,identity,roots,files,bash,script,up,lp,gcc,make,nasm,
             jobs,bd,cache_exe,env,run,log,source_revisions,reconfigure):
    ns.mkdir(exist_ok=True)
    roots={**roots,"libplacebo-sdk":lp,"libbluray-sdk":bd}
    inputs={**files,"recipe":script}
    key=hash_json({"source":tree_digest(source,source=True),"revisions":source_revisions,
                   "tools":identity,"sdk":[tree_digest(lp),tree_digest(bd)],"recipe":sha(script),
                   "env":hash_json(env),"jobs":jobs})
    g,p,r=generation(ns,key,reconfigure,source);hit=r is not None
    b=g/"build";prefix=g/"prefix"
    if not hit:b.mkdir()
    cmd=[bash,"--noprofile","--norc",script.as_posix(),source,prefix,up,lp,gcc.parent,make,nasm.parent,jobs,bd,cache_exe or ""]
    fp=lambda:fingerprint(namespace_root=ns,build=b,source=source,prefix=prefix,command=cmd,env=env,
                          source_revisions=source_revisions,input_roots=roots,input_files=inputs)
    before=fp()
    if hit:
        if not cache_hit(b,source,prefix,before):raise ValueError("FFmpeg configuration changed; use --reconfigure")
        (g/"producer.json").unlink()
    else:
        run([*cmd,"configure-only"],env,log,b)
        if fp()!=before:raise ValueError("FFmpeg configure inputs changed")
        seal_config(b,source,prefix,before)
    run([*cmd,"skip-configure"],env,log,b)
    if not cache_hit(b,source,prefix,before) or fp()!=before:raise ValueError("FFmpeg configure identity changed during make")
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
        contents=meson_inventory(g)
        expected=json.loads(plain(seal).read_text(encoding="utf-8"))["files"]
    else:
        seal=g/"producer.json"
        contents=inventory(g,source)
        expected=json.loads(plain(seal).read_text(encoding="utf-8"))["inventory"]
    if sha(plain(seal))!=proof["seal_sha256"] or contents!=expected:
        raise ValueError("producer seal changed before importing job inputs")
    prefix_files={n[7:]:v for n,v in expected.items() if n.startswith("prefix/")}
    if not prefix_files:raise ValueError("producer SDK has no files")
    shutil.copytree(src,dest)
    if inventory(dest)!=prefix_files:raise ValueError("job producer copy differs")
    return {"generation_seal_sha256":proof["seal_sha256"],
            "copied_files_sha256":hash_json(prefix_files),"files":len(prefix_files)}
