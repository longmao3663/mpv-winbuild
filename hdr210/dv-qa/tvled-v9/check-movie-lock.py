# SPDX-License-Identifier: GPL-2.0-or-later
"""Verify pinned branch and build inputs. Never silently rewrite the lock."""
import hashlib
import json
from pathlib import Path
import subprocess
import sys
here=Path(__file__).resolve().parent
root=here.parents[3]
name=sys.argv[1] if len(sys.argv)==2 else 'movie-build-lock.json'
if name not in ('movie-build-lock.json','retained-build-lock.json','candidate-build-lock.json','stream-build-lock.json','stream15-build-lock.json') or len(sys.argv)>2:sys.exit('unknown lock')
lock=json.loads((here/name).read_text(encoding='utf8'))
def git(repo,*args):
    return subprocess.check_output(['git','-c','safe.directory='+repo.as_posix(),'-C',str(repo),*args],text=True).strip()
for name,item in lock['repos'].items():
    repo=(root/name).resolve(strict=True)
    if git(repo,'branch','--show-current')!=item['branch']:sys.exit(f'wrong branch: {name}')
    if item['type']=='exact':
        if git(repo,'rev-parse','HEAD')!=item['commit']:sys.exit(f'wrong baseline: {name}')
    else:git(repo,'merge-base','--is-ancestor',item['commit'],'HEAD')
for item in lock['inputs']:
    p=(root/item['path']).resolve(strict=True)
    if not p.is_relative_to(root):sys.exit('outside build root')
    data=p.read_bytes()
    if item['type']=='text-lf':data=data.replace(b'\r\n',b'\n')
    if hashlib.sha256(data).hexdigest()!=item['sha256']:sys.exit(f'source/dependency drift: {p}')
# Verify full frozen reference, not just its git name. Build repeats the check.
subprocess.run([sys.executable,'-B',str(here.parent/'v9-freeze-reference.py'),
                str(root.parent/'kodi-tvled/Kodi-TVled-YU-reference-source')],check=True)
print('PASS V9 movie QA provenance; pinned inputs',len(lock['inputs']))
