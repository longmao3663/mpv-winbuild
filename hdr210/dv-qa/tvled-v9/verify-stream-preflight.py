# SPDX-License-Identifier: GPL-2.0-or-later
"""Read-only/candidate rejection and actual sustained offscreen movie tests only."""
import hashlib,json,os,subprocess
from pathlib import Path
root=Path(__file__).resolve().parents[4]
qa=root/'qa/v9-core'
exe=qa/'yu-tvled-v9-hdr42212-p7-stream-once.exe'
offline=qa/'yu-tvled-v9-stream-check.exe'
def sha(p):
 with p.open('rb') as f:return hashlib.file_digest(f,'sha256').hexdigest()
report={'sha256':sha(exe),'offline_sha256':sha(offline),'physical_attempts':0,'physical_picture_confirmed':False,'tests':[]}
env={k:v for k,v in os.environ.items() if k.upper()!='KODI_EXACT_SAMPLE_TOKEN'}
env.update(TEMP=str(qa),TMP=str(qa))
# Prior physical evidence is read-only throughout this new candidate acceptance.
pending_names={'kodi-exact-one-shot-pending.txt','kodi-exact-owner-pending.txt','hdr42212-start-pending.bin',
               'kodi-exact-baseline-pending.bin','dolbyvision-colour.bin','color-restore-attempted.marker',
               'hdr-disable-attempted.marker','hdr-restore-attempted.marker','wcg-exit-restore-attempted.marker'}
evidence_names={'exact-supervisor-9352.log','exact-owner-17504.log','exact-helper-11972.log','exact-helper-16796.log'}
def snapshot():
 return {n:sha(qa/n) for n in pending_names|evidence_names if (qa/n).is_file()}
before=snapshot()
report['prior_evidence_sha256']=before
def run(executable,name,args,expected=None,custom_env=env):
 p=subprocess.run([str(executable),*args],cwd=qa,env=custom_env,capture_output=True,timeout=45)
 (qa/('stream-'+name+'.log')).write_bytes(p.stderr+p.stdout)
 if expected is not None:assert p.returncode==expected,(name,p.returncode,p.stderr[-1500:],p.stdout[-1000:])
 print(name,'rc',p.returncode,flush=True)
 return p
for name,args,expected in [('default',[],0),('status',['--v9-stream-status-json'],0),
                           ('self-check',['--self-check'],0),('runtime',['--runtime-check'],0),
                           ('wrong-mode',['--one-shot'],64),('forged-owner',['--one-shot-owner','0','0'],64),
                           ('forged-helper',['--dv-exit-helper','1'],64),
                           ('forged-partner',['--dv-exit-helper','1','partner'],64)]:
 p=run(exe,name,args,expected)
 if name=='status':
    assert json.loads(p.stdout)=={'schema':1,'backend':'kodi-exact','physical_test_candidate':True,
                                      'production_output_enabled':False,'fixed_source':'E-disc-P7',
                                      'motion_frames':191,'audio':False}
 report['tests'].append({'name':name,'return_code':expected})
# Real inherited pipe: quiet open pipe does not stop, bytes/EOF do stop.
with subprocess.Popen([str(exe),'--v9-stream-pipe-check'],cwd=qa,env=env,stdin=subprocess.PIPE,
                      stdout=subprocess.PIPE,stderr=subprocess.PIPE) as proc:
    assert proc.wait(timeout=5)==65,'quiet inherited pipe requested STOP'
report['tests'].append({'name':'quiet-pipe','return_code':65})
for name,data in [('stop-pipe',b'STOP\n'),('closed-pipe',b'')]:
 p=subprocess.run([str(exe),'--v9-stream-pipe-check'],cwd=qa,env=env,input=data,capture_output=True,timeout=5)
 assert p.returncode==0,(name,p.returncode)
 report['tests'].append({'name':name,'return_code':0})
 print(name,'PASS',flush=True)
p=run(exe,'preflight',['--preflight'])
report['preflight_ready']=p.returncode==0 and b'READY_WITH_EXPLICIT_APPROVAL' in p.stdout
assert b'setter_calls=0 physical_attempts=0' in p.stdout,(p.returncode,p.stdout[-1000:],p.stderr[-400:])
if pending_names&before.keys():
 assert p.returncode==66 and b'journal_pending=1' in p.stdout and not report['preflight_ready']
else:
 assert p.returncode in (0,66)
report['tests'].append({'name':'preflight-read-only','return_code':p.returncode})
offline_env=dict(env,PATH=str(root/'qa/win-dv-sony-hdr-sdk/bin')+os.pathsep+env['PATH'])
for name,cmd,count,expected in [('motion','--offscreen-stream',191,0),
                                ('slow-first','--offscreen-stream-delay',191,0),
                                ('stop','--offscreen-stream-stop',191,0),
                                ('missing','--offscreen-stream',24,1)]:
 source='X:/BDMV/STREAM/00294.m2ts'+('.missing' if name=='missing' else '')
 p=run(offline,name,[cmd,source,'software',str(count)],expected,offline_env)
 rows=[json.loads(l) for l in p.stdout.splitlines() if l.startswith(b'{')]
 r=rows[-1];flow=next(x for x in rows if x.get('evidence')=='stream_flow')
 assert flow['queued_peak']<=4 and not r['present'] and not r['physical_picture_confirmed'] and r['ack'] and not r['stale_reuse'],(name,rows)
 if name=='missing':assert not r['model_started'] and not r['prepared'] and not r['submitted']
 else:
    assert flow['prepared_count']==24 and r['model_started'] and r['model_restored'] and r['observer']
    if name=='stop':assert r['submitted']==30 and r['cancelled'] and not r['complete']
    else:
       assert r['submitted']==191 and r['complete'],(name,rows)
       assert 7900000<=r['wall_span_us']<=8100000,(name,r)
 report['tests'].append({'name':name,'receipt':r,'flow':flow})
assert snapshot()==before,'prior physical evidence changed'
(qa/'stream-preflight-verification.json').write_text(json.dumps(report,indent=2)+'\n',encoding='utf8')
print('PASS',report['sha256'],'physical_ready',report['preflight_ready'],flush=True)
