# SPDX-License-Identifier: GPL-2.0-or-later
"""Offline-only V9 regression. No image export or display access."""
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import sys

root = Path(__file__).resolve().parents[4]
qa = root / 'qa/v9-core'
exe = qa / 'yu-tvled-v9.exe'
env = dict(os.environ, TEMP=str(qa), TMP=str(qa))
film = sys.argv[1] if len(sys.argv)>1 else 'X:/BDMV/STREAM/00294.m2ts'
report = dict(sha256=hashlib.sha256(exe.read_bytes()).hexdigest(), real=[], synthetic=[], diagnostic={})


def check(value, reason):
    if not value:
        raise RuntimeError(reason)


def run(tag,*args,code=0):
    p = subprocess.run([str(exe),*args],cwd=qa,env=env,capture_output=True,timeout=55)
    (qa/(tag+'.log')).write_bytes(p.stderr+p.stdout)
    check(p.returncode==code,(tag,p.returncode,p.stderr[-500:]))
    return [json.loads(line) for line in p.stdout.splitlines() if line.startswith(b'{')]


check(run('status','--v9-status-json')==[dict(schema=1,physical_output_enabled=False,
      backend='kodi-exact',reason='physical_output_disabled')],'status')
run('refusal','--preflight',code=64)
run('refusal-live','--one-shot-profile',code=64)
report['synthetic']=run('self-check','--self-check')
env['PATH']=str(root/'qa/win-dv-sony-hdr-sdk/bin')+os.pathsep+env['PATH']
for mode in ['seek','hash','hash-600']:
    expected=None
    for route in ['software','d3d11va','d3d11va-copy']:
        tag=mode+'-'+route
        rows=run(tag,'--offscreen-'+mode,film,route,'6')
        metrics=[r for r in rows if r['evidence']=='real_offscreen']
        synthetic=[r for r in rows if r['evidence']=='synthetic_display']
        hashes=[r for r in rows if r['evidence']=='diagnostic_bgra8']
        check(len(metrics)==len(synthetic)==(2 if mode=='seek' else 1),tag)
        check(all(r['ack']==1 and r['observer']==1 and not r['pending'] for r in synthetic),tag)
        for r in metrics:
            check(r['complete'] and r['frames']==6 and r['route']==route and not r['present'],tag)
            check(r['downloads']==(12 if route=='d3d11va-copy' else 0),tag)
            check(r['uploads']==(0 if route=='d3d11va' else 12),tag)
            check(r['gpu_copies']+r['gpu_direct']==(12 if route=='d3d11va' else 0),tag)
            check(r['carrier_readbacks']==len(hashes)==(0 if mode=='seek' else 6),tag)
        if mode=='seek':
            pts=re.findall(rb'epoch=(\d+) pts=(\d+)',(qa/(tag+'.log')).read_bytes())
            check(len(pts)==12 and int(pts[6][1])>int(pts[5][1]),tag)
        else:
            check(expected is None or expected==hashes,tag+' mismatch')
            if mode=='hash-600':
                check(len({r['sha256'] for r in hashes})>=3,tag+' static')
            expected=hashes
            report['diagnostic'][mode]=hashes
        report['real'].extend(dict(mode=mode,**r) for r in metrics)
        print(tag,'PASS',flush=True)
(qa/'verified.json').write_text(json.dumps(report,indent=2)+'\n')
print(report['sha256'])
