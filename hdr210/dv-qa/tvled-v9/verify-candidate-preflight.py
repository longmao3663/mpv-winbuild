# SPDX-License-Identifier: GPL-2.0-or-later
"""Allowlist of read-only/negative checks. No call to --one-shot-profile."""
import hashlib,json,os,subprocess
from pathlib import Path
root=Path(__file__).resolve().parents[4]
qa=root/'qa/v9-core'
exe=qa/'yu-tvled-v9-hdr42212-p7-once.exe'
with exe.open('rb') as f:digest=hashlib.file_digest(f,'sha256').hexdigest()
report={'sha256':digest,'physical_attempts':0,'physical_picture_confirmed':False,'tests':[]}
# Child-specific token must not leak from any earlier experiment.
env={k:v for k,v in os.environ.items() if k.upper()!='KODI_EXACT_SAMPLE_TOKEN'}
env.update(TEMP=str(qa),TMP=str(qa))
# Never clean or overwrite any original pending journal.
pending={'kodi-exact-one-shot-pending.txt','kodi-exact-owner-pending.txt',
         'hdr42212-start-pending.bin','kodi-exact-baseline-pending.bin','dolbyvision-colour.bin'}
assert not any((qa/n).exists() for n in pending),'unresolved physical journal'
checks=[('default',[],0),('self-check',['--self-check'],0),('runtime-check',['--runtime-check'],0),
        ('wrong-mode',['--one-shot'],64),
        ('forged-owner',['--one-shot-owner','0','0'],64),
        ('forged-helper',['--dv-exit-helper','1'],64),
        ('forged-partner',['--dv-exit-helper','1','partner'],64),
        ('preflight',['--preflight'],0)]
for name,args,expected in checks:
 p=subprocess.run([str(exe),*args],cwd=qa,env=env,capture_output=True,timeout=50)
 (qa/('candidate-'+name+'.log')).write_bytes(p.stdout+p.stderr)
 report['tests'].append({'name':name,'return_code':p.returncode,'expected':expected})
 if name=='preflight':
    report['preflight_ready']=p.returncode==0 and b'READY_WITH_EXPLICIT_APPROVAL' in p.stdout and b'setter_calls=0 physical_attempts=0' in p.stdout
    if not report['preflight_ready']:
        # A genuine baseline refusal is a successful fail-closed safety test,
        # NOT authority to present. Missing pins or ambiguous status fail QA.
        assert p.returncode==66 and b'REFUSED' in p.stdout and b'setter_calls=0 physical_attempts=0' in p.stdout,(
            name,p.returncode,p.stdout[-1500:],p.stderr[-400:])
        print('PHYSICAL ENTRY BLOCKED: read-only baseline mismatch',flush=True)
 else:assert p.returncode==expected,(name,p.returncode,p.stdout[-900:],p.stderr[-300:])
 print(name,'PASS',flush=True)
# Actual movie preflight and delayed first-sink regression of PTS anchoring.
# This is a separate executable containing no physical dispatch.
offline=qa/'yu-tvled-v9-candidate-check.exe'
offline_env=dict(env,PATH=str(root/'qa/win-dv-sony-hdr-sdk/bin')+os.pathsep+env['PATH'])
for name,cmd,count in [('movie-delayed-first','--offscreen-retained-entry-delay',6),
                       ('movie-complete','--offscreen-retained',24),
                       ('movie-stop','--offscreen-retained-stop',24)]:
 p=subprocess.run([str(offline),cmd,'X:/BDMV/STREAM/00294.m2ts','software',str(count)],
         cwd=qa,env=offline_env,capture_output=True,timeout=40)
 (qa/('candidate-'+name+'.log')).write_bytes(p.stderr+p.stdout)
 assert p.returncode==0,(name,p.returncode,p.stdout[-1200:],p.stderr[-600:])
 rows=[json.loads(l) for l in p.stdout.splitlines() if l.startswith(b'{')]
 final=rows[-1]
 assert final['ack'] and not final['present'] and final['model_restored']
 if name=='movie-stop':assert final['submitted']==3 and final['cancelled']
 else:
    assert final['submitted']==count and final['complete']
    assert abs(final['wall_span_us']-(final['last_pts_us']-final['first_pts_us']))<350000
 report['tests'].append({'name':name,'receipt':final})
 print(name,'PASS',flush=True)
assert not any((qa/n).exists() for n in pending),'unexpected physical journal'
(qa/'candidate-preflight-verification.json').write_text(json.dumps(report,indent=2)+'\n')
print('READ-ONLY CHECKS PASS; PHYSICAL READY='+str(report['preflight_ready']),digest,flush=True)
