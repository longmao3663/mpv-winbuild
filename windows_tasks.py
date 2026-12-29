"""Windows QA task lifecycle. Local commits, exact source identities, no release.

Caller holds the workspace lock for every command (including selection and build).
The baseline remains untouched: tasks override only selected repositories.
"""
import configparser
import json
import os
from pathlib import Path
import re
import stat
import subprocess as sp
from datetime import datetime, timezone

REPOS = ('mpv-winbuild','ffmpeg','libplacebo','cb1','hdr210-gpu','mpv','yuplayer','libbluray')
PROTECTED = {'main', 'master', 'head', 'br_dev_dv'}
HEX = re.compile(r'[0-9a-f]{40}|[0-9a-f]{64}')


def git(repo, *args):
    return sp.check_output(['git', '-C', str(repo), *map(str,args)], encoding='utf-8').strip()


def _git(repo, *args):
    sp.run(['git', '-C', str(repo), *map(str,args)], check=True)


def task_name(name):
    # Cross-platform and NTFS-safe; case cannot alias another task.
    if not isinstance(name,str) or not re.fullmatch(r'[a-z0-9][a-z0-9-]{0,47}', name):
        raise ValueError('Invalid task name: use lowercase letters, digits and hyphens')
    if name in {'con','prn','aux','nul'} or re.fullmatch(r'(com|lpt)[1-9]', name):
        raise ValueError('Reserved Windows filename')
    return name


def checked(root, path):
    root, path = Path(root), Path(path)
    if not path.is_relative_to(root) or '..' in path.relative_to(root).parts:
        raise ValueError(f'Path outside workspace: {path}')
    for p in (path, *path.parents):
        if p == root:
            break
        try:
            s = p.lstat()
        except FileNotFoundError:
            continue
        if p.is_symlink() or getattr(s,'st_file_attributes',0) & stat.FILE_ATTRIBUTE_REPARSE_POINT:
            raise ValueError(f'Redirected workspace path: {p}')
    if path.resolve() != path:
        raise ValueError(f'Noncanonical workspace path: {path}')
    return path


def branch_name(branch):
    if branch.lower() in PROTECTED or not re.fullmatch(r'(feat|build)/[a-z0-9][a-z0-9-]{0,47}', branch):
        raise ValueError('Windows QA task branches must use feat/ or build/<lowercase-task-name>')
    return branch


def clean_source(repo, *, ignored=False, allowed=()):
    if Path(git(repo,'rev-parse','--show-toplevel')).resolve() != repo:
        raise ValueError(f'Incorrect repository root: {repo}')
    index = git(repo,'ls-files','-v').splitlines()
    if any(row and (row[0].islower() or row[0]=='S') for row in index):
        raise ValueError(f'Hidden index entries: {repo}')
    lines = git(repo,'status','--porcelain','--untracked-files=all','--ignore-submodules=none',*(('--ignored=matching',) if ignored else ())).splitlines()
    # mpv's pinned ignored civetweb source is explicitly verified separately.
    unexpected = [line for line in lines if line not in allowed and not (ignored and repo.name=='mpv' and line in ('!! subprojects/cinema-civetweb/','!! subprojects/.wraplock'))]
    if unexpected:
        raise ValueError(f'Local changes/artifacts retained: {repo}')


def nested_spec(repo):
    entries = git(repo,'ls-tree','-r','HEAD').splitlines()
    result = {}
    for line in entries:
        if not line.startswith('160000 '):
            continue
        left, rel = line.split('\t',1)
        sha = left.split()[2]
        if not HEX.fullmatch(sha) or not re.fullmatch(r'[A-Za-z0-9_./-]+',rel):
            raise ValueError('Invalid nested source entry')
        checked(repo,repo/rel)
        result[rel] = sha
    civet = civetweb_spec(repo)
    if civet is not None:
        result['subprojects/cinema-civetweb'] = civet[0]
    return result


def civetweb_spec(repo):
    """Resolve mpv's pinned wrap and tracked Meson patch, never trust child HEAD."""
    rel='subprojects/cinema-civetweb.wrap'
    wrap=checked(repo,repo/rel)
    child=checked(repo,repo/'subprojects/cinema-civetweb')
    if not wrap.exists() and not child.exists():
        return None
    wrapper_rel='subprojects/packagefiles/cinema-civetweb/meson.build'
    wrapper=checked(repo,repo/wrapper_rel)
    if not wrap.is_file() or not wrapper.is_file():
        raise ValueError('Missing CivetWeb wrap or tracked Meson wrapper')
    for source in (rel,wrapper_rel):
        if git(repo,'ls-files','--',source)!=source:
            raise ValueError('Untracked CivetWeb wrap or Meson wrapper')
    cfg=configparser.ConfigParser(interpolation=None)
    cfg.read(wrap,encoding='utf-8')
    try:
        spec=cfg['wrap-git']; sha=spec['revision']
        url=spec['url'].lower().rstrip('/')
        if url not in ('https://github.com/civetweb/civetweb','https://github.com/civetweb/civetweb.git') or not re.fullmatch(r'[0-9a-f]{40}',sha) or spec['directory']!='cinema-civetweb' or spec['patch_directory']!='cinema-civetweb':
            raise ValueError('Unexpected CivetWeb wrap')
    except KeyError as exc:
        raise ValueError('Invalid CivetWeb wrap') from exc
    return sha,wrapper


def verify_nested(repo, spec, *, ignored=False):
    for rel, sha in spec.items():
        child = checked(repo, repo/rel)
        allowed=()
        if rel=='subprojects/cinema-civetweb':
            pin, wrapper=civetweb_spec(repo)
            generated=checked(repo,child/'meson.build')
            if pin!=sha or not generated.is_file() or generated.read_bytes()!=wrapper.read_bytes():
                raise ValueError('CivetWeb generated wrapper missing or differs from pinned tracked wrapper')
            if git(child,'ls-files','--others','--exclude-standard','--','meson.build')!='meson.build':
                raise ValueError('CivetWeb generated wrapper must be the single expected untracked file')
            allowed=('?? meson.build',)
        clean_source(child, ignored=ignored,allowed=allowed)
        if git(child,'rev-parse','HEAD') != sha:
            raise ValueError(f'Nested source revision differs: {repo.name}/{rel}')
    return spec


def registered(base, dst):
    if not (dst/'.git').is_file() or (dst/'.git').is_symlink():
        raise ValueError(f'Not linked worktree: {dst}')
    common = lambda p: Path(git(p,'rev-parse','--path-format=absolute','--git-common-dir')).resolve(strict=True)
    if common(base) != common(dst):
        raise ValueError(f'Wrong git common-dir: {dst}')
    if Path(git(dst,'rev-parse','--show-toplevel')).resolve() != dst:
        raise ValueError(f'Wrong worktree root: {dst}')
    registered_paths = [Path(s[9:]).resolve() for s in git(base,'worktree','list','--porcelain').splitlines() if s.startswith('worktree ')]
    if dst not in registered_paths:
        raise ValueError(f'Unregistered worktree: {dst}')


def manifest(root, name):
    name = task_name(name)
    ws = checked(root, root/'worktrees'/name)
    data = json.loads(checked(root,ws/'workspace.json').read_text(encoding='utf-8'))
    if data.get('schema')!=1 or data.get('platform')!='windows-x64' or data.get('task')!=name or data.get('profile')!='qa' or data.get('publishable') is not False:
        raise ValueError('Invalid Windows QA task manifest')
    branch_name(data['branch'])
    if set(data['base_revisions']) != set(REPOS) or any(not HEX.fullmatch(s) for s in data['base_revisions'].values()):
        raise ValueError('Invalid baseline revisions')
    overrides = data['overrides']
    if not overrides or set(overrides)-set(REPOS):
        raise ValueError('Invalid task overrides')
    layout = data.get('layout','nested')
    if layout not in ('nested','adopted-direct') or len(set(overrides.values())) != len(overrides):
        raise ValueError('Invalid task source layout')
    for repo, rel in overrides.items():
        if layout=='nested':
            dst = checked(root,ws/repo)
        else:
            parts = Path(rel).parts
            if len(parts)!=2 or parts[0]!='worktrees' or task_name(parts[1])==name:
                raise ValueError('Adopted worktree must be a direct sibling of the task manifest')
            dst = checked(root,root/'worktrees'/parts[1])
        if rel != dst.relative_to(root).as_posix():
            raise ValueError('Noncanonical task override')
        registered(checked(root,root/'src'/repo),dst)
        if git(dst,'symbolic-ref','--short','HEAD') != data['branch']:
            raise ValueError(f'Task branch changed: {repo}')
    if set(data['nested'])!=set(overrides):
        raise ValueError('Invalid recorded nested source inventory')
    return data, ws


def select(root, heads, task, profile='qa'):
    if profile!='qa':
        raise ValueError('Windows FULL is not qualified; use QA')
    paths = {name:checked(root, root/'src'/name) for name in REPOS}
    selected = dict(heads)
    out = checked(root,root/'out/windows-x64/qa')
    for name,p in paths.items():
        clean_source(p)
        if git(p,'rev-parse','HEAD') != heads[name]:raise ValueError(f'Baseline changed during selection: {name}')
        verify_nested(p,nested_spec(p))
    if not task:
        return paths,selected,out
    data, ws = manifest(root, task)
    for name in REPOS:
        if name not in data['overrides'] and heads[name]!=data['base_revisions'][name]:
            raise ValueError(f'Baseline advanced for shared repository {name}; create a fresh task')
    for name in data['overrides']:
        p = checked(root,root/data['overrides'][name])
        clean_source(p)
        spec = nested_spec(p)
        # New gitlinks require explicit task baseline re-provisioning; never fetch or mix versions implicitly.
        if spec != data['nested'][name]:
            raise ValueError(f'Nested source list/revision changed: {name}; create a fresh task')
        verify_nested(p,spec)
        selected[name] = git(p,'rev-parse','HEAD')
        if sp.run(['git','-C',str(p),'merge-base','--is-ancestor',data['base_revisions'][name],selected[name]]).returncode:
            raise ValueError(f'Task history is not based on recorded baseline: {name}')
        paths[name] = p
    return paths,selected,checked(root,out/'tasks'/task)


def create(root, args, heads):
    name = task_name(args.name)
    if args.profile!='qa':
        raise ValueError('Windows FULL is not qualified')
    chosen = list(dict.fromkeys(args.repos.split(',')))
    if not chosen or set(chosen)-set(REPOS):
        raise ValueError('Unknown --repos entry')
    branch = branch_name(args.branch or f'feat/{name}')
    ws = checked(root,root/'worktrees'/name)
    if ws.exists():
        raise ValueError('Task already exists')
    sources,_,_ = select(root,heads,None,'qa')
    for repo in chosen:
        if sp.run(['git','-C',str(sources[repo]),'show-ref','--verify','--quiet',f'refs/heads/{branch}']).returncode==0:
            raise ValueError(f'Existing task branch retained: {repo}/{branch}; choose a fresh task name')
    # Preflight all nested inputs before creating anything.
    nested = {repo:verify_nested(sources[repo],nested_spec(sources[repo])) for repo in chosen}
    ws.mkdir(parents=True,exist_ok=False)
    overrides = {}
    data = {'schema':1,'platform':'windows-x64','profile':'qa','publishable':False,'task':name,'branch':branch,'created_at':datetime.now(timezone.utc).isoformat(),'base_revisions':heads,'overrides':overrides,'nested':nested}
    # Failed partial task setup is retained, not recursively discarded.
    for repo in chosen:
        base, dst = sources[repo], checked(root,ws/repo)
        _git(base,'-c','core.autocrlf=false','worktree','add','-b',branch,dst,heads[repo])
        overrides[repo] = dst.relative_to(root).as_posix()
        registered(base,dst)
        for rel,sha in nested[repo].items():
            target = checked(root,dst/rel)
            source = checked(root,base/rel)
            # Offline standalone clone of pinned baseline objects; no remote fetch.
            _git(base,'-c','core.autocrlf=false','clone','--local','--no-hardlinks','--no-checkout',source,target)
            _git(target,'-c','core.autocrlf=false','checkout','--detach',sha)
            if rel=='subprojects/cinema-civetweb':
                pin,wrapper=civetweb_spec(dst)
                generated=checked(root,target/'meson.build')
                if pin!=sha or generated.exists():raise ValueError('CivetWeb wrapper hydration would overwrite a file')
                generated.write_bytes(wrapper.read_bytes())
        verify_nested(dst,nested[repo])
        clean_source(dst)
    # No manifest is issued until every source is proven usable.
    (ws/'workspace.json').write_text(json.dumps(data,indent=2,sort_keys=True)+'\n',encoding='utf-8')
    print(f'Created Windows QA task {name}: {ws}')


def adopt(root,args,heads):
    """Explicitly register existing clean linked worktrees without moving or editing refs."""
    name=task_name(args.name);branch=branch_name(args.branch)
    ws=checked(root,root/'worktrees'/name)
    if ws.exists():raise ValueError('Task already exists')
    baseline,_,_=select(root,heads,None,'qa')
    overrides={};nested={}
    for item in args.repos.split(','):
        repo, sep, directory=item.partition('=')
        if not sep or repo not in REPOS or repo in overrides or task_name(directory)==name:
            raise ValueError('Expected unique repo=existing-worktree-directory')
        dst=checked(root,root/'worktrees'/directory)
        registered(baseline[repo],dst)
        if git(dst,'symbolic-ref','--short','HEAD')!=branch:
            raise ValueError(f'Worktree branch differs: {repo}')
        clean_source(dst)
        if sp.run(['git','-C',str(dst),'merge-base','--is-ancestor',heads[repo],git(dst,'rev-parse','HEAD')]).returncode:
            raise ValueError(f'Adopted worktree does not descend from baseline: {repo}')
        # Existing nested source must match actual gitlinks and baseline ignored pins.
        expected=nested_spec(baseline[repo]);found=nested_spec(dst)
        if expected!=found:
            raise ValueError(f'Adopted nested source differs: {repo}')
        verify_nested(dst,found)
        rel=dst.relative_to(root).as_posix()
        if rel in overrides.values():raise ValueError('Duplicate adopted worktree')
        overrides[repo]=rel;nested[repo]=found
    if not overrides:raise ValueError('No worktrees to adopt')
    data={'schema':1,'layout':'adopted-direct','platform':'windows-x64','profile':'qa','publishable':False,'task':name,'branch':branch,'created_at':datetime.now(timezone.utc).isoformat(),'base_revisions':heads,'overrides':overrides,'nested':nested}
    ws.mkdir(parents=True,exist_ok=False)
    (ws/'workspace.json').write_text(json.dumps(data,indent=2,sort_keys=True)+'\n',encoding='utf-8')
    print(f'Adopted existing worktrees into Windows QA task {name}: {ws}')

def remove(root,args,heads):
    name = task_name(args.name)
    data, ws = manifest(root,name)
    if set(p.name for p in ws.iterdir()) != ({'workspace.json'} if data.get('layout')=='adopted-direct' else {'workspace.json', *data['overrides']}):
        raise ValueError('Unknown files in task root; retain task')
    # All worktrees preflight before removing any. Never force-remove nested clones.
    for repo in data['overrides']:
        dst = checked(root,root/data['overrides'][repo])
        base = checked(root,root/'src'/repo)
        if data['nested'][repo]:
            raise ValueError(f'Nested worktree requires separate verified cleanup: {repo}; retained')
        clean_source(base);clean_source(dst,ignored=True)
        if sp.run(['git','-C',str(base),'merge-base','--is-ancestor',git(dst,'rev-parse','HEAD'),heads[repo]]).returncode:
            raise ValueError(f'Unmerged task commits: {repo}; retained')
    for repo in data['overrides']:
        base,dst = checked(root,root/'src'/repo),checked(root,root/data['overrides'][repo])
        _git(base,'worktree','remove',dst)
        if args.delete_branch:
            _git(base,'branch','-d',data['branch'])
    checked(root,ws/'workspace.json').unlink()
    ws.rmdir()
    print(f'Cleaned {name}; task build outputs and receipts retained')


def add_parser(sub):
    t=sub.add_parser('task',help='manage isolated Windows QA task sources')
    ts=t.add_subparsers(dest='task_cmd',required=True)
    c=ts.add_parser('create');c.add_argument('name');c.add_argument('--repos',required=True);c.add_argument('--branch');c.add_argument('--profile',choices=['qa','full'],default='qa')
    a=ts.add_parser('adopt');a.add_argument('name');a.add_argument('--repos',required=True);a.add_argument('--branch',required=True)
    ts.add_parser('list')
    d=ts.add_parser('clean');d.add_argument('name');d.add_argument('--delete-branch',action='store_true')


def dispatch(root,args,heads):
    if args.task_cmd=='create':return create(root,args,heads)
    if args.task_cmd=='adopt':return adopt(root,args,heads)
    if args.task_cmd=='clean':return remove(root,args,heads)
    wt=checked(root,root/'worktrees')
    for ws in sorted(wt.iterdir()) if wt.is_dir() else []:
        if not (ws/'workspace.json').is_file():continue
        try:
            data,_=manifest(root,ws.name)
            select(root,heads,ws.name,'qa')
            print(f"{ws.name}\tqa\t{data['branch']}\t{','.join(data['overrides'])}\tready")
        except (ValueError,OSError,sp.CalledProcessError,KeyError) as e:
            print(f'{ws.name}\tretained/not-ready\t{type(e).__name__}')


def job_budget(requested=0, *, cpus=None, total_bytes=None, available_bytes=None):
    """Conservative global stage budget; zero selects bounded automatic parallelism."""
    if not isinstance(requested,int) or not 0 <= requested <= 64:
        raise ValueError('--jobs must be 0..64')
    if cpus is None:
        cpus = os.cpu_count() or 1
    if total_bytes is None or available_bytes is None:
        if os.name != 'nt':
            raise ValueError('Windows memory measurement unavailable')
        import ctypes
        class Memory(ctypes.Structure):
            _fields_=[('length',ctypes.c_ulong),('load',ctypes.c_ulong)]+[(key,ctypes.c_ulonglong) for key in ('total','available','total_page','avail_page','total_virtual','avail_virtual','avail_extended')]
        info=Memory();info.length=ctypes.sizeof(info)
        if not ctypes.windll.kernel32.GlobalMemoryStatusEx(ctypes.byref(info)):
            raise OSError('Cannot measure Windows memory budget')
        total_bytes,available_bytes=info.total,info.available
    # Leave 1 GiB for Windows and build drivers. Bound parallel compiler work
    # by 1.5 GiB/job, both from installed and current available RAM estimates.
    if min(cpus,total_bytes,available_bytes)<=0:
        raise ValueError('Invalid CPU/memory measurements')
    gib=1024**3
    maximum=min(64,max(1,cpus),max(1,int((total_bytes-gib)//(1.5*gib))),max(1,int((available_bytes-gib)//(1.5*gib))))
    if requested and requested>maximum:
        print(f'Requested {requested} jobs exceeds measured budget; using {maximum}')
    return min(requested or maximum,maximum)
