# SPDX-License-Identifier: GPL-2.0-or-later
"""Retained clip QA, never a physical entry."""
import hashlib,json,os,subprocess
from pathlib import Path
root=Path(__file__).resolve().parents[4]
qa=root/'qa/v9-core'
exe=qa/'yu-tvled-v9-retained-qa.exe'
with exe.open('rb') as f:digest=hashlib.file_digest(f,'sha256').hexdigest()
report={'sha256':digest,'disarmed_linked_real_owner':True,'physical_output_enabled':False,'tests':[]}
env=dict(os.environ,PATH=str(root/'qa/win-dv-sony-hdr-sdk/bin')+os.pathsep+os.environ['PATH'],TEMP=str(qa),TMP=str(qa))
film='X:/BDMV/STREAM/00294.m2ts'
def test(name,args,rc):
 p=subprocess.run([str(exe),*args],cwd=qa,env=env,capture_output=True,timeout=45)
 (qa/('retained-'+name+'.log')).write_bytes(p.stderr+p.stdout)
 assert p.returncode==rc,(name,p.returncode,p.stderr[-1500:],p.stdout[-1000:])
 rows=[json.loads(l) for l in p.stdout.splitlines() if l.startswith(b'{')]
 report['tests'].append({'name':name,'return_code':rc,'rows':rows})
 print(name,'PASS',flush=True)
 return rows
assert test('status',['--v9-status-json'],0)[0]['physical_output_enabled'] is False
audit=qa/'yu-tvled-v9-original-owner-audit.exe'
with audit.open('rb') as f:report['original_owner_audit_sha256']=hashlib.file_digest(f,'sha256').hexdigest()
for tag,args,rc in [
 ('audit-status',['--v9-realowner-audit-status'],0),
 ('audit-refuse',['--one-shot-profile'],64),
 ('audit-no-owner',['--one-shot-owner','0','0'],64),
 ('audit-no-helper',['--dv-exit-helper'],64)]:
 p=subprocess.run([str(audit),*args],cwd=qa,env=env,capture_output=True,timeout=5)
 (qa/('retained-'+tag+'.log')).write_bytes(p.stderr+p.stdout)
 assert p.returncode==rc,(tag,p.returncode,p.stderr)
 if not rc:
    assert json.loads(p.stdout)=={'schema':1,'linked_original_movie_owner':True,
        'physical_output_enabled':False,'helper_dispatch_enabled':False}
 report['tests'].append({'name':tag,'return_code':rc})
 print(tag,'PASS',flush=True)
test('self-check',['--self-check'],0)
test('owner-check',['--offscreen-owner-contract'],0)
# Original helper/realOwner dispatcher is absent in this executable.
test('refuse-live',['--one-shot-profile'],64)
for route in ('software','d3d11va','d3d11va-copy'):
 rows=test(route,['--offscreen-retained',film,route,'24'],0)
 prep=next(r for r in rows if r.get('evidence')=='prepared_clip')
 r=next(r for r in rows if r.get('evidence')=='retained_movie_owner')
 assert prep['frames']==24 and prep['gpu_bytes']==796262400
 assert r['prepared'] and r['model_started'] and r['submitted']==24 and r['complete']
 assert r['ack'] and r['sentinel_stop'] and r['model_restored'] and r['observer']
 assert not r['present'] and not r['physical_picture_confirmed'] and not r['stale_reuse']
 assert r['last_pts_us']-r['first_pts_us']==prep['last_pts_us']-prep['first_pts_us']
 assert 930000<=r['wall_span_us']<=1500000,(route,r)
 print(route,r['wall_span_us'],flush=True)
rows=test('stop',['--offscreen-retained-stop',film,'d3d11va','24'],0)
r=rows[-1]
assert r['submitted']==3 and r['cancelled'] and r['ack'] and not r['complete'] and not r['stale_reuse']
r=test('missing',['--offscreen-retained',film+'.missing','software','24'],1)[-1]
assert not r['prepared'] and not r['model_started'] and not r['submitted'] and r['ack']
test('over-cap',['--offscreen-retained',film,'software','25'],64)
(qa/'retained-clip-verification.json').write_text(json.dumps(report,indent=2)+'\n',encoding='utf8')
print('PASS',digest,flush=True)
