# SPDX-License-Identifier: GPL-2.0-or-later
"""Run only the offscreen candidate. Never launch a display/physical entry."""
import hashlib
import json
import os
from pathlib import Path
import subprocess

root=Path(__file__).resolve().parents[4]
qa=root/'qa/v9-core'
exe=qa/'yu-tvled-v9-movie-qa.exe'
film='X:/BDMV/STREAM/00294.m2ts'
env=dict(os.environ,PATH=str(root/'qa/win-dv-sony-hdr-sdk/bin')+os.pathsep+os.environ['PATH'],
         TEMP=str(qa),TMP=str(qa))
with exe.open('rb') as stream:
    digest=hashlib.file_digest(stream,'sha256').hexdigest()
report={'schema':1,'sha256':digest,
        'display_setters_tested':False,'physical_picture_verified':False,'cases':[]}

def require(ok,msg):
    if not ok:raise RuntimeError(msg)
def trial(tag,args,rc=0):
    p=subprocess.run([str(exe),*args],cwd=qa,env=env,stdout=subprocess.PIPE,stderr=subprocess.STDOUT,timeout=55)
    (qa/('movie-bridge-'+tag+'.log')).write_bytes(p.stdout)
    require(p.returncode==rc,(tag,p.returncode,p.stdout[-1200:]))
    return [json.loads(l) for l in p.stdout.splitlines() if l.startswith(b'{')]
require(trial('status',['--v9-status-json'])[0]['physical_output_enabled'] is False,'status')
trial('self-check',['--self-check'])
trial('owner-contract',['--offscreen-owner-contract'])
# In contrast to --preflight, this string is not any possible physical opcode.
trial('unknown',['--v9-unrecognized-movie-option'],64)
for route in ('software','d3d11va','d3d11va-copy'):
    rows=trial(route,['--offscreen-movie',film,route,'24'])
    b,f,s=(next(r for r in rows if r.get('evidence')==name) for name in ('movie_bridge','real_offscreen','synthetic_display'))
    duration=b['last_pts_us']-b['first_pts_us']
    require(b['host_device']==1 and b['frames']==24 and b['cancelled']==0 and b['clock']=='video_pts',route)
    require(950000<duration<970000 and duration-15000<=b['wall_span_us']<=duration+500000,('clock',route,b))
    require(not b['present_calls'] and not b['physical_picture_confirmed'] and not f['present'] and f['carrier_readbacks']==0 and f['complete'],route)
    require(s['ack']==1 and not s['pending'] and s['reason']=='NORMAL',route)
    require(f['downloads']==(48 if route=='d3d11va-copy' else 0) and f['uploads']==(0 if route=='d3d11va' else 48),route)
    report['cases'].append({'tag':route,'bridge':b,'frames':f,'mock_recovery':s})
    print(route,duration,b['wall_span_us'],flush=True)
rows=trial('cancel',['--offscreen-movie-stop',film,'d3d11va','24'])
b,f,s=(next(r for r in rows if r.get('evidence')==name) for name in ('movie_bridge','real_offscreen','synthetic_display'))
require(b['frames']==3 and b['cancelled']==1 and not f['complete'] and s['reason']=='USER_STOP' and s['ack']==1 and not s['pending'],('cancel',rows))
report['cases'].append({'tag':'STOP','bridge':b,'frames':f,'mock_recovery':s})
# A demux/open failure is a playback failure, but cannot veto verified restoration.
rows=trial('io-failure',['--offscreen-movie',film+'.missing','software','24'],1)
s=next(r for r in rows if r.get('evidence')=='synthetic_display')
require(s['reason']=='FRAME' and s['ack']==1 and not s['pending'],('io-failure',rows))
report['cases'].append({'tag':'IO_FAILURE','mock_recovery':s})
(qa/'movie-bridge-verification.json').write_text(json.dumps(report,indent=2)+'\n',encoding='utf8')
print('PASS',report['sha256'],flush=True)
