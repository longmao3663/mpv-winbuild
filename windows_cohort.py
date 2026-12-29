"""Source-built P3 products and helper input locations; independent of the archive."""
from pathlib import Path
from windows_sdk_contract import digest

AUDIO = "libmpv-p1-audio.dll"
BASE = ("mpv.exe", "mpv.com", "libmpv-2.dll")

def mpv_configuration(source):
    """Old pinned commits build normally. A mismatched half-patch never produces a proof."""
    source=Path(source)
    opt="option('windows-p1-audio'" in (source/"meson.options").read_text(encoding="utf-8")
    target="shared_library('mpv-p1-audio'" in (source/"meson.build").read_text(encoding="utf-8")
    if opt != target:
        raise ValueError("Incomplete source-built Windows P1 audio ABI declaration")
    return (["-Dwindows-p1-audio=true"], (*BASE,AUDIO)) if opt else ([],BASE)

def capture_prefixes(job, **prefixes):
    root=Path(job).resolve(strict=True)
    result={}
    for name, value in prefixes.items():
        p=Path(value).resolve(strict=True)
        if not p.is_dir() or not p.is_relative_to(root) or p==root:
            raise ValueError("Not a proved same-job producer prefix: "+name)
        result[name]=p.relative_to(root).as_posix()
    return result

def verify_audio(stage, direct):
    p=Path(direct)
    if p.name!=AUDIO or digest(p)!=digest(Path(stage)/AUDIO):
        raise ValueError("P1 audio provider is not the native job's source-built target")
    if digest(p)==digest(Path(stage)/"libmpv-2.dll"):
        raise ValueError("P1 audio provider was copied from ordinary mpv")

def pkgconfig_view(old,new,destination):
    """Generate current-job package metadata without changing the sealed SDK.
    DLLs/import libs/headers retain their verified original bytes.
    """
    import re
    from windows_incremental import plain
    old,new=Path(old).resolve(strict=True),Path(new).resolve(strict=True)
    directory=plain(new/"lib/pkgconfig",directory=True)
    destination.mkdir(parents=True,exist_ok=False)
    receipt={}
    for pc in sorted(directory.glob("*.pc")):
        raw=plain(pc).read_text(encoding="utf-8")
        # Both native Windows and portable slash forms appear in generated pc files.
        relocated=raw.replace(old.as_posix(),new.as_posix()).replace(str(old),str(new))
        if not re.search(r"(?m)^prefix=",relocated):raise ValueError("Package missing prefix: "+pc.name)
        relocated=re.sub(r"(?m)^prefix=.*$",lambda m:"prefix="+new.as_posix(),relocated,count=1)
        if old.as_posix().lower() in relocated.lower().replace("\\","/"):
            raise ValueError("Unrelocated generated package "+pc.name)
        out=destination/pc.name;out.write_bytes(relocated.replace("\r\n","\n").encode("utf-8"))
        receipt[pc.name]={"original_sha256":digest(pc),"relocated_sha256":digest(out)}
    if not receipt:raise ValueError("No current-job package metadata: "+new.name)
    return receipt
