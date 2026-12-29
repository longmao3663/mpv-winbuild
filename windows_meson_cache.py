"""Persistent libplacebo Meson generation; task/profile-specific state.

Run plan/finish and all Meson/Ninja operations under workspace lock.
Changed SDK/options/toolchain select a NEW generation, retaining old ones.
Ordinary source changes are handled by Meson/Ninja dependencies.
"""
from dataclasses import dataclass
from pathlib import Path
import json
import os
import uuid
from windows_incremental import hash_json, plain, sha
SEAL = "sealed.json"


def inventory(base):
    files = {}
    stack = [plain(base, directory=True)]
    while stack:
        directory=stack.pop()
        for path in sorted(directory.iterdir()):
            if path==base/SEAL:continue
            if path.is_dir():
                stack.append(plain(path,directory=True))
            else:
                files[path.relative_to(base).as_posix()]=sha(plain(path))
    return files


@dataclass(frozen=True)
class Plan:
    generation: Path
    build: Path
    prefix: Path
    native: Path
    source: Path
    fingerprint: str
    options: tuple
    active: Path
    setup_required: bool

    def setup_args(self, meson):
        if not self.setup_required:
            return None
        return [str(meson),"setup",str(self.build),str(self.source),
                "--native-file",str(self.native),"--prefix",str(self.prefix),
                *self.options]


def save(path, data):
    tmp=path.with_name(path.name+"."+uuid.uuid4().hex+".tmp")
    with tmp.open("x",encoding="utf-8") as f:
        json.dump(data,f,sort_keys=True)
        f.flush()
        os.fsync(f.fileno())
    os.replace(tmp,path)


def plan(namespace_root, source, native_file, options, sdk_identity, tool_identity, *,
         reconfigure=False):
    """Choose stable directory by complete verified SDK/toolchain hashes.

    Caller must guard input trees/worktree with the workspace lock and pass
    actual verified SDK inventories, full tool identities and relevant
    compiler env hash (not version labels or potentially credential-bearing
    raw env). The caller verifies producer outputs before finish, then copies
    byte-identical files to a per-job stage with the generation receipt.
    """
    root=plain(namespace_root,directory=True)
    source=plain(source,directory=True)
    native_file=plain(native_file)
    if not sdk_identity or not tool_identity:
        raise ValueError("Missing SDK/toolchain fingerprint")
    options=tuple(map(str,options))
    if any(opt in {"--wipe","--reconfigure"} or opt.startswith(("--prefix","--native-file","--cross-file")) for opt in options):
        raise ValueError("Generation owns prefix/native file and reconfigure")
    fingerprint=hash_json({"schema":1,"contract":sha(Path(__file__)),"source":str(source),
        "native":sha(native_file),"sdk":sdk_identity,"tools":tool_identity,"options":options})
    active=root/(fingerprint+".active.json")
    if active.exists() and not reconfigure:
        data=json.loads(plain(active).read_text(encoding="utf-8"))
        if data.get("fingerprint")!=fingerprint:
            raise ValueError("Incorrect active fingerprint")
        name=data.get("generation","")
        if name!=Path(name).name or not name.startswith(fingerprint+"-"):
            raise ValueError("Invalid generation pointer")
        generation=plain(root/name,directory=True)
        seal=json.loads(plain(generation/SEAL).read_text(encoding="utf-8"))
        if seal.get("fingerprint")!=fingerprint or seal.get("files")!=inventory(generation):
            raise ValueError("Libplacebo cache changed; preserve it and request --reconfigure")
        required=(generation/"build/meson-private/coredata.dat",generation/"build/build.ninja",generation/"native.ini")
        if not all(p.is_file() for p in required):
            raise ValueError("Incomplete Meson generation")
        if sha(generation/"native.ini")!=sha(native_file):
            raise ValueError("Native file changed")
        return Plan(generation,generation/"build",generation/"prefix",generation/"native.ini",
                    source,fingerprint,options,active,False)
    generation=root/(fingerprint+"-"+uuid.uuid4().hex[:12])
    generation.mkdir()
    (generation/"native.ini").write_bytes(native_file.read_bytes())
    return Plan(generation,generation/"build",generation/"prefix",generation/"native.ini",
                source,fingerprint,options,active,True)


def invalidate_before_build(plan):
    """A failed/interrupt build must not retain a passing seal."""
    path=plan.generation/SEAL
    if path.exists():
        plain(path)
        path.rename(plan.generation/(".prior-seal-"+uuid.uuid4().hex+".json"))


def finish(plan):
    """Only after successful Ninja install and producer verification."""
    for p in (plan.build/"meson-private/coredata.dat",plan.build/"build.ninja",plan.native):
        plain(p)
    plain(plan.prefix,directory=True)
    files=inventory(plan.generation)
    if not any(n.startswith("prefix/") for n in files):
        raise ValueError("No installed libplacebo artifacts")
    save(plan.generation/SEAL,{"fingerprint":plan.fingerprint,"files":files})
    save(plan.active,{"fingerprint":plan.fingerprint,"generation":plan.generation.name})
