"""Short real Windows app work directories with explicit task-local pointers.

Do not rely on symlinks, global SUBST drives or weakening plugin builds.
"""
from pathlib import Path
import hashlib,json,re

ID=re.compile(r"\d{8}-\d{6}-[a-f0-9]{6}")

def root_for(out):
    out=Path(out).resolve()
    root=next((p for p in out.parents if (p/"init_workspace.py").is_file()),None)
    if root is None or not out.is_relative_to(root/"out/windows-x64/qa"):
        raise ValueError("Not a Windows QA workspace output path")
    return root

def relative_job(root,out,runid):
    if not ID.fullmatch(runid):raise ValueError("Invalid app run ID")
    root, out=Path(root).resolve(),Path(out).resolve()
    if root!=root_for(out):raise ValueError("App job outside current workspace")
    task=out.relative_to(root).as_posix()
    token=hashlib.sha256((task+"\0"+runid).encode()).hexdigest()[:12]
    return Path("out/windows-x64/qa/a")/token

def allocate(root,out,runid):
    root=Path(root).resolve();rel=relative_job(root,out,runid);job=root/rel
    if job.resolve()!=job:raise ValueError("Redirected app job")
    job.mkdir(parents=True,exist_ok=False)
    return job,{"id":runid,"job_path":rel.as_posix()}

def resolve_job(out, pointer=None):
    out=Path(out).resolve();pointer=pointer or json.loads((out/"app-latest.json").read_text())
    runid=pointer["id"]
    if not ID.fullmatch(runid):raise ValueError("Invalid app run ID")
    if "job_path" not in pointer:
        job=out/"build"/("app-"+runid)
    else:
        root=root_for(out);rel=relative_job(root,out,runid)
        if pointer["job_path"]!=rel.as_posix():raise ValueError("Short app pointer does not belong to this task/ID")
        job=root/rel
    if job.resolve(strict=True)!=job:raise ValueError("Redirected app job")
    r=json.loads((job/"receipt.json").read_text())
    if "job_path" in pointer:
        if r.get("id")!=runid or r.get("job_path")!=pointer["job_path"]:
            raise ValueError("Short app job receipt differs from pointer")
    return job
