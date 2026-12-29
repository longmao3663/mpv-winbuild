"""Explicit same-source reuse of a previously passed *native QA* producer set.

This does not compile the selected three producers or turn a previous QA
receipt into a new build/publish proof. Every consumed prefix byte is
inventoried now, and historically sealed runtime bytes must match.
"""
from pathlib import Path
import hashlib
import json
import os
import re
import shutil
import shlex
import subprocess as sp
from windows_incremental import plain, sha, hash_json
from windows_incremental_producers import inventory as _inventory

NAMES=("libplacebo","libbluray","ffmpeg")
FF_DLLS=("avcodec-63.dll","avdevice-63.dll","avfilter-12.dll",
         "avformat-63.dll","avutil-61.dll","swresample-7.dll","swscale-10.dll")

def require(ok,message):
    if not ok:raise ValueError(message)

def inventory(root):
    require(not (root/"producer.json").exists() and not (root/"producer.json").is_symlink(),"unexpected producer marker in imported prefix")
    return _inventory(root)
def byte_sha(b):
    return hashlib.sha256(b).hexdigest()

def git_blob(repo,rev,path):
    return sp.check_output(["git","-C",str(repo),"show",f"{rev}:{path}"])

def checked_manifest(base,expected,exclude=()):
    now=inventory(base)
    for name in exclude:now.pop(name,None)
    require(now==expected,f"complete file inventory differs: {base}")

def receipt_stage(origin,r):
    expected={Path(n).relative_to("stage").as_posix():v for n,v in r["artifacts"].items()}
    checked_manifest(origin/"stage",expected)
    return expected

def recipe_flags(script):
    m=re.search(r"(?ms)^args=\((.*?)\)\s*$",script)
    require(m is not None,"FFmpeg recipe flags absent")
    return {x for x in shlex.split(m[1]) if not x.startswith(("--cc=","--cxx=","--ld=","--ldxx="))}

def ff_config(origin,old_script,new_script,deps):
    old=recipe_flags(old_script);new=recipe_flags(new_script)
    require(old==new,"FFmpeg feature/configuration recipe differs")
    command=lambda text:re.search(r'(?ms)^bash "\$src/configure".+?"\$\{args\[@\]\}"',text)
    before,after=command(old_script),command(new_script)
    require(before is not None and after is not None and before[0]==after[0],"FFmpeg configure invocation changed")
    config=(origin/"ffmpeg/ffbuild/config.mak").read_text(encoding="utf-8")
    line=re.search(r"(?m)^FFMPEG_CONFIGURATION=(.+)$",config)
    require(line is not None,"FFmpeg actual configuration absent")
    args=shlex.split(line[1])
    flags={x for x in args if x.startswith(("--enable-","--disable-","--arch=","--target-os="))}
    require(flags==old,"FFmpeg actual feature flags differ from recipe")
    expect_prefix=(origin/"prefix/ffmpeg").as_posix()
    require("--prefix="+expect_prefix in args,"FFmpeg original prefix mismatch")
    require("--cc=gcc" in args and "--cxx=g++" in args,"unexpected producer compiler")
    pkg=(deps/"ucrt64/bin/pkgconf.exe").as_posix()
    msys="/"+pkg[0].lower()+pkg[2:]
    require("--pkg-config="+msys in args or "--pkg-config="+pkg in args,"FFmpeg did not configure against migrated SDK")
    expected_cflags=" ".join("-I"+x.as_posix() for x in (origin/"prefix/libbluray/include",origin/"prefix/libplacebo/include",deps/"ucrt64/include"))
    expected_ldflags=" ".join("-L"+x.as_posix() for x in (origin/"prefix/libbluray/lib",origin/"prefix/libplacebo/lib",deps/"ucrt64/lib"))
    require("--extra-cflags="+expected_cflags in args and "--extra-ldflags="+expected_ldflags in args,"FFmpeg actual dependency paths differ")
    return {"feature_sha256":hash_json(sorted(flags)),"flags":sorted(flags),
            "configuration_sha256":sha(origin/"ffmpeg/ffbuild/config.mak"),
            "compiler_wrapping_or_serial_links_not_a_feature_change":True}

def meson_options(origin,name,expected):
    path=plain(origin/name/"meson-info/intro-buildoptions.json")
    table={x["name"]:x["value"] for x in json.loads(path.read_text(encoding="utf-8"))}
    for opt,value in expected.items():
        require(table.get(opt)==value,f"{name} producer feature differs: {opt}")
    return {"options":expected,"actual_options_sha256":sha(path)}

def meson_install(origin,name,source,manifest):
    """Cross-check installed prefix bytes with producer build/source records."""
    prefix=origin/"prefix"/name
    data=json.loads(plain(origin/name/"meson-info/intro-installed.json").read_text(encoding="utf-8"))
    verified=set()
    for old,dest in data.items():
        target=Path(dest).resolve(strict=True)
        require(target.is_relative_to(prefix),"Meson installed destination escaped prefix")
        src=Path(old).resolve(strict=True)
        require(src.is_relative_to(origin/name) or src.is_relative_to(source),"Meson install source escaped build/source")
        rel=target.relative_to(prefix).as_posix()
        require(manifest.get(rel)==sha(plain(src)),f"{name} installed file differs: {rel}")
        verified.add(rel)
    require(verified==set(manifest),f"{name} installed file mapping incomplete")
    return len(verified)

def ff_install(origin,source,manifest):
    """Match consumed code/header/import/metadata to prior build or source."""
    build=origin/"ffmpeg"
    checked=set()
    for rel,digest in manifest.items():
        p=Path(rel);parts=p.parts
        if parts[0]=="bin":
            name=p.name
            lib=next((x for x in ("avcodec","avdevice","avfilter","avformat","avutil","swresample","swscale")
                      if name.startswith(x)),None)
            candidates=[build/name]
            if lib:candidates.append(build/("lib"+lib)/name)
        elif parts[0]=="include":
            tail=Path(*parts[1:])
            candidates=[build/tail,source/tail]
        elif parts[0]=="lib":
            match=re.match(r"^(?:lib)?(avcodec|avdevice|avfilter|avformat|avutil|swresample|swscale)",p.name)
            candidates=[build/("lib"+match[1])/p.name] if match else []
        else:
            # Generated presets and examples are not link/compile inputs.
            require(parts[0]=="share","unexpected FFmpeg installed file")
            continue
        require(any(q.is_file() and sha(plain(q))==digest for q in candidates),f"FFmpeg installed input differs from build/source: {rel}")
        checked.add(rel)
    return {"matched_build_or_source_files":len(checked),"share_files_current_snapshot_only":len(manifest)-len(checked)}

def relocate_pcs(prefixes,old_prefixes,manifests):
    rewrites={}
    for name,dest in prefixes.items():
        expected=dict(manifests[name])
        changes={}
        for rel,before in list(expected.items()):
            if not rel.endswith(".pc"):continue
            pc=plain(dest/rel)
            raw=pc.read_bytes()
            require(byte_sha(raw)==before,"metadata changed before relocation")
            new=raw
            for kind,old in old_prefixes.items():
                new=new.replace(old.as_posix().encode(),prefixes[kind].as_posix().encode())
                new=new.replace(str(old).encode(),str(prefixes[kind]).encode())
            require(all(old.as_posix().encode().lower() not in new.lower().replace(b"\\",b"/") for old in old_prefixes.values()),"unresolved producer origin in .pc")
            if new!=raw:
                pc.write_bytes(new);expected[rel]=byte_sha(new)
                changes[rel]={"before":before,"after":expected[rel]}
        require(inventory(dest)==expected,"producer prefix differs after controlled metadata relocation")
        rewrites[name]={"rewrites":changes,"manifest_sha256":hash_json(expected),"files":len(expected),"manifest":expected}
    return rewrites

def import_current(origin,expected_receipt_sha256,job,paths,heads,deps,provenance,tools,gcc,make,nasm,builder):
    from windows_tasks import clean_source,nested_spec,verify_nested,git
    origin=plain(origin,directory=True);job=plain(job,directory=True)
    root=next((p for p in job.parents if (p/"init_workspace.py").is_file()),None)
    require(root is not None and origin.is_relative_to(root/"out/windows-x64/qa") and origin.parent.name=="build" and origin!=job,"origin must be completed native QA inside the current workspace")
    receipt_file=plain(origin/"receipt.json")
    require(re.fullmatch(r"[0-9a-f]{64}",expected_receipt_sha256) is not None and sha(receipt_file)==expected_receipt_sha256,"origin receipt SHA differs")
    r=json.loads(receipt_file.read_text(encoding="utf-8"))
    require(r.get("state")=="passed" and r.get("profile")=="qa" and r.get("id")==origin.name,"origin not a passed native QA job")
    require(provenance.get("mode")==r["dependency_inputs"].get("mode")=="verified-import" and provenance["manifest_sha256"]==r["dependency_inputs"]["manifest_sha256"],"different/unverified dependency manifest")
    from windows_dependencies import MANIFEST
    require(sha(plain(deps/MANIFEST))==provenance["manifest_sha256"],"current dependency manifest changed")
    nested={}
    for name in NAMES:
        source=plain(paths[name],directory=True)
        require(heads[name]==r["sources"][name]==git(source,"rev-parse","HEAD"),f"{name} source revision differs")
        clean_source(source)
        nested[name]=verify_nested(source,nested_spec(source))
    bdproof=r["libbluray_from_source"];ffproof=r["ffmpeg_from_source"]
    require(bdproof["sources"]=={"libbluray":heads["libbluray"],"libudfread":nested["libbluray"]["contrib/libudfread"]} and bdproof["libudfread_embedded"] and bdproof["version"]=="1.5.2" and not bdproof["bdj_jar_built"],"Blu-ray source provider differs")
    require(ffproof["revision"]==heads["ffmpeg"],"FFmpeg source receipt differs")
    for name,old in r["tools"].items():
        require(name in tools and sha(plain(tools[name]))==old["sha256"],f"tool differs: {name}")
    for name,p in (("compiler_sha256",gcc),("make_sha256",make),("nasm_sha256",nasm)):
        require(sha(plain(p))==ffproof[name],f"FFmpeg {name} differs")
    # Origin recipe must be the actual checked revision, not an arbitrary script.
    old_blob=git_blob(builder,r["builder_revision"],"windows_ffmpeg.sh")
    require(byte_sha(old_blob)==ffproof["configure_script_sha256"]==r["builder_files"]["windows_ffmpeg.sh"],"origin FFmpeg recipe differs")
    ffopts=ff_config(origin,old_blob.decode("utf-8"),(builder/"windows_ffmpeg.sh").read_text(encoding="utf-8"),deps)
    stage=receipt_stage(origin,r)
    require(r["native_sdk"]["path"]=="sdk","unexpected origin SDK path")
    sdk=plain(origin/"sdk",directory=True)
    sm=plain(sdk/"manifest.json")
    require(sha(sm)==r["native_sdk"]["manifest_sha256"],"origin SDK manifest SHA differs")
    m=json.loads(sm.read_text(encoding="utf-8"))
    require(m["sources"]==r["sources"] and m.get("publishable") is False and m["profile"]=="qa","origin SDK identity differs")
    checked_manifest(sdk,m["files"],exclude=("manifest.json",))
    old_prefixes={n:plain(origin/"prefix"/n,directory=True) for n in NAMES}
    archived={n:inventory(p) for n,p in old_prefixes.items()}
    products={}
    for name,dlls in (("ffmpeg",FF_DLLS),("libplacebo",("libplacebo-420.dll",)),("libbluray",("libbluray-4.dll",))):
        for dll in dlls:
            digest=archived[name]["bin/"+dll]
            require(digest==r["source_products"][dll]==stage[dll]==m["files"]["bin/"+dll],f"sealed producer bytes differ: {dll}")
            products[dll]=digest
    require(archived["ffmpeg"]["bin/ffprobe.exe"]==m["files"]["bin/ffprobe.exe"],"same-source FFprobe differs")
    for rel,digest in bdproof["artifacts"].items():
        require(archived["libbluray"].get(rel)==digest,f"sealed libbluray artifact differs: {rel}")
    lpfeature=meson_options(origin,"libplacebo",{"default_library":"shared","buildtype":"release","d3d11":"enabled","vulkan":"enabled","opengl":"enabled","dovi":"enabled","libdovi":"enabled","shaderc":"enabled","lcms":"enabled","xxhash":"enabled","gl-proc-addr":"enabled","vk-proc-addr":"enabled","glslang":"disabled","unwind":"disabled","tests":False,"demos":False})
    bdfeature=meson_options(origin,"libbluray",{"default_library":"shared","buildtype":"release","bdj_jar":"disabled","freetype":"enabled","libxml2":"enabled","embed_udfread":True,"libudfread:embed_udfread":True,"enable_tools":True,"enable_examples":False,"enable_devtools":False})
    require(sha(plain(origin/"libbluray/contrib/libudfread/src/libudfread.a"))==bdproof["udfread_static"]["libudfread.a"],"embedded libudfread archive differs")
    mapped={n:meson_install(origin,n,paths[n],archived[n]) for n in ("libplacebo","libbluray")}
    mapped["ffmpeg"]=ff_install(origin,paths["ffmpeg"],archived["ffmpeg"])
    prefixes={n:job/"prefix"/n for n in NAMES}
    for name,dest in prefixes.items():
        require(dest.resolve()==dest and not dest.exists(),"invalid or occupied current producer destination")
        shutil.copytree(old_prefixes[name],dest)
        require(inventory(dest)==archived[name],"producer copy differs")
    rewritten=relocate_pcs(prefixes,old_prefixes,archived)
    pc=plain(deps/"ucrt64/bin/pkgconf.exe")
    env=os.environ.copy();env["PKG_CONFIG_PATH"]=env["PKG_CONFIG_LIBDIR"]=os.pathsep.join(str(p/"lib/pkgconfig") for p in (prefixes["ffmpeg"],prefixes["libplacebo"],prefixes["libbluray"],deps/"ucrt64"))
    for package,kind in (("libavcodec","ffmpeg"),("libavformat","ffmpeg"),("libplacebo","libplacebo"),("libbluray","libbluray")):
        pcdir=Path(sp.check_output([pc,"--variable=pcfiledir",package],env=env,text=True).strip()).resolve()
        require(pcdir==(prefixes[kind]/"lib/pkgconfig").resolve(),f"pkgconf import selected wrong {package}")
        flags=sp.check_output([pc,"--cflags","--libs",package],env=env,text=True).lower().replace("\\","/")
        require(origin.as_posix().lower() not in flags,f"pkgconf still references origin {package}")
    require(sha(receipt_file)==expected_receipt_sha256 and sha(sm)==r["native_sdk"]["manifest_sha256"],"origin receipt changed during import")
    record={"mode":"explicit-current-source-producer-import-not-recompiled","origin_job":str(origin),
            "origin_receipt_sha256":expected_receipt_sha256,"origin_sdk_sha256":sha(sm),
            "sources":{n:heads[n] for n in NAMES},"nested":nested,"source_products":products,
            "origin_prefix_actual_snapshot_sha256":{n:hash_json(v) for n,v in archived.items()},
            "origin_prefix_not_independently_historically_sealed":True,
            "origin_prefix_inventory":archived,
            "validated_build_mapping":mapped,"ffmpeg_features":ffopts,"libplacebo_features":lpfeature,
            "libbluray_features":bdfeature,"imported":rewritten,
            "ffmpeg_from_source":ffproof,"libbluray_from_source":bdproof}
    return prefixes["libplacebo"],prefixes["libbluray"],prefixes["ffmpeg"],record
