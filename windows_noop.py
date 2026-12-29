"""A no-op attempt must reuse a fully verified native job, never create a fresh receipt."""
from pathlib import Path
import json, hashlib, stat, subprocess as sp

def tracked_source_fingerprints(paths):
    """Verify bytes of tracked and recursively pinned nested source files.
    Known ignored CivetWeb wrapper is validated by attest_selected; never
    hash arbitrary local user data or generated application build caches.
    """
    from windows_tasks import nested_spec
    from windows_incremental import plain, sha, hash_json
    def repo(p,allow_nested):
        raw=sp.check_output(["git","-c","safe.directory="+p.as_posix(),"-C",p,"ls-files","--cached","--stage","-z"])
        inventory={}
        for entry in raw.split(b"\0"):
            if not entry:continue
            meta,name=entry.split(b"\t",1);mode,_,stage=meta.split()
            if stage!=b"0":raise ValueError("unmerged source state")
            n=name.decode("utf-8");rel=Path(n)
            if rel.is_absolute() or ".." in rel.parts:raise ValueError("unsafe tracked source path")
            if mode==b"160000":continue
            inventory[n]=sha(plain(p/rel))
        for rel,_ in nested_spec(p).items() if allow_nested else ():
            inventory["nested/"+rel]=repo(p/rel,False)
        return hash_json(inventory)
    return {k:repo(Path(v),True) for k,v in paths.items()}

def request_contract(receipt, a, deps, native, identity, paths):
    # identity is computed from real input files/environment in the current
    # locked build transaction, not supplied by the caller or a previous job.
    contract={"schema":1,"profile":receipt["profile"],"sources":receipt["sources"],
        "builder_revision":receipt["builder_revision"],"builder_files":receipt["builder_files"],
        "tools":receipt["tools"],"resources":receipt["resources"],"dependency_inputs":receipt["dependency_inputs"],
        "identity":identity,"deps_root":str(deps),"native_sha256":__import__("windows_sdk_contract").digest(native),
        "source_ffmpeg":bool(a.source_ffmpeg),"msys_root":str(Path(a.msys_root).resolve()),
        "cache_exe":str(Path(a.ccache).resolve()) if a.ccache else None}
    contract["source_tree_fingerprints"]=tracked_source_fingerprints(paths)
    return json.loads(json.dumps(contract))

def match(out, contract, *, reconfigure=False):
    """Return a previous real native job or None. A corrupt prior match fails closed."""
    if reconfigure:return None
    loc=out/"latest.json"
    if not loc.is_file():return None
    import re
    tag=json.loads(loc.read_text())["id"]
    if not re.fullmatch(r"\d{8}-\d{6}-[a-f0-9]{6}",tag):
        raise ValueError("Invalid previous native ID")
    job=out/"build"/tag
    if job.resolve(strict=True)!=job:raise ValueError("Redirected previous native job")
    old=json.loads((job/"receipt.json").read_text())
    if old.get("build_request_contract")!=contract:return None
    if old.get("state")!="passed" or not old.get("native_sdk") or old.get("physical_output_tested") is not False:
        raise ValueError("Matching previous native job is not an eligible passing QA source build")
    return job
