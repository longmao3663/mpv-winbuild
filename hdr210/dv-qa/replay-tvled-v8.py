"""Offline V8 evidence reducer/replayer. Reads text; never starts a player or accesses a display."""
from __future__ import annotations
import argparse, hashlib, json, re, subprocess, sys
from pathlib import Path

FIELDS = ('get mode format range bpc output w h tw th hf vf hs vs hb vb hp vp interlaced clk10 rr1000 timing_status').split()
TIMING = re.compile(r'(\d+)x(\d+) total (\d+)x(\d+) porch (\d+)/(\d+) sync (\d+)/(\d+) border (\d+)/(\d+) polarity (\d+)/(\d+) interlaced (\d+), pclk (\d+), rrx1k (\d+), [\d.]+ Hz, status (0x[0-9a-fA-F]+)')
def digest(b): return hashlib.sha256(b).hexdigest()
class TextSource:
    def __init__(self, path):
        self.raw=path.read_bytes()
        self.sha=digest(self.raw)
        self.rows=self.raw.splitlines()
    def find(self, predicate, *, last=False):
        hits=[]
        for i,raw in enumerate(self.rows,1):
            s=raw.decode('utf-8-sig',errors='strict')
            if predicate(s): hits.append((i,s,raw))
        if not hits: raise ValueError('missing expected event')
        if len(hits)>1 and not last: raise ValueError('ambiguous source event')
        i,s,raw=hits[-1]; return (s, {'line':i,'sha256':digest(raw)})
def event(name, fields, expected, anchors, **facts):
    return dict(name=name,fields=fields,expected=expected,anchors=anchors,facts=facts)
def fmt(s):
    m=re.search(r'driver HDR mode (?:is|changed to): (\d+) \([^)]*\), format (\d+), range (\d+), bpc code (\d+)',s)
    if not m: raise ValueError('reference mode schema changed')
    return dict(zip(('mode','format','range','bpc'),map(int,m.groups())),get=0)
def timing(s):
    m=TIMING.search(s)
    if not m: raise ValueError('reference timing schema changed')
    v=list(map(int,m.groups()[:-1]))+[int(m.group(16),16)]
    return dict(zip(FIELDS[6:],v))
def reference(ref):
    events=[]
    for phase,stem,prefix,label,mode in (
        ('during output','is','2026-12-26 08:51:19','reference_play','tagged7'),
        ('after leaving','changed to','2026-12-26 08:52:09','reference_exit','ordinary0')):
        def row(term):
            return ref.find(lambda s:s.startswith(prefix) and ('state '+phase+', '+term+' '+stem+':') in s)
        h,ha=row('driver HDR mode'); t,ta=row('timing')
        f=fmt(h)|timing(t); a={'hdr':ha,'timing':ta}
        diag={'source':'reference','observed_hdr_read':True}
        if phase=='during output':
            o,oa=row('output mode'); f['output']=int(re.search(r'output mode is: (\d+)',o)[1]);a['output']=oa
            for key,expr,rx in (('vrr','VRR / G-SYNC (GetVRRInfo)',r'active now (\d+), possible (\d+), requested (\d+), display in VRR mode (\d+)'),
                              ('avi','AVI infoframe',r'VIC (\d+), colour space (\d+), colorimetry (\d+)/(\d+), RGB range (\d+)'),
                              ('colour','output colour',r'format (\d+) \([^)]*\), colorimetry (\d+), range (\d+) \([^)]*\), bpc code (\d+)')):
                s,ra=row(expr); a[key]=ra;diag[key]=list(map(int,re.search(rx,s).groups()))
            s,ra=ref.find(lambda s:s.startswith(prefix) and 'DXGI exclusive fullscreen' in s)
            diag['exclusive_fse']=re.search(r'exclusive fullscreen (yes|no)',s)[1]=='yes';a['exclusive_fse']=ra
            s,ra=ref.find(lambda s:s.startswith(prefix) and 'presentation is COMPOSED' in s)
            diag['presented_composed']=True;a['presented_composed']=ra
        events.append(event(label,f,[mode,str(f['mode'])],a,**diag))
    return events
def guard(g):
    events=[]
    for name,part in (('v77_before_first','mode-v7-owner-entry-last mask='),
                      ('v77_off_remaining','mode-owner-direct-off-last mask='),('v77_verify_sentinel','mode-last mask=')):
        s,anchor=g.find(lambda s:part in s,last=name=='v77_verify_sentinel')
        kv=dict(re.findall(r'\b(\w+)=(-?\d+)\b',s))
        raw_keys=('nv_hdr_get','mode','HDR_format','HDR_range','HDR_bpc')
        f={a:int(kv[b]) for a,b in zip(FIELDS[:5],raw_keys)}
        events.append(event(name,f,['unknown',str(f['mode'])],{'hdr':anchor},
                            source='v77_guard', nv_timing_unknown=True, presented_dv_unknown=True))
    s,off=g.find(lambda s:'owner_direct OFF pid=' in s); fields=dict(re.findall(r'\b(\w+)=(-?\d+)\b',s))
    events[-2]['anchors']['off']=off
    events[-2]['facts'].update(off_status=int(fields['status']),off_read_count=int(fields['reads']))
    return events
def import_evidence(args):
    ref,g,c=map(TextSource,(args.reference,args.guard,args.child))
    data={'schema':'yu.tvled.v8.replay.1','field_order':FIELDS,'sources':{'reference':ref.sha,'v77_guard':g.sha,'v77_child':c.sha},
        'events':reference(ref)+guard(g)}
    x,anc=c.find(lambda s:'v7.6 film result split=' in s)
    m=re.search(r'actual_pairs=(\d+) rendered=(\d+) committed=(\d+)',x)
    data['child']={'source':'v77_child','anchor':anc,'paired':int(m[1]),'rendered':int(m[2]),'committed':int(m[3])}
    if args.late:
        q=TextSource(args.late); data['sources']['late_report']=q.sha
        line,anc=q.find(lambda s:'11:25:06/07' in s and 'status=-1' in s)
        code=int(re.search(r'legacy HDR GET status=(-?\d+)',line)[1])
        data['events'].append(event('v77_delayed_get_error',{'get':code,'output':0},['unknown','?'],
              {'report':anc},source='late_report',evidence_kind='secondary_report',physical_no_signal='user_reported'))
    return data
def run(data, exe):
    if data.get('schema')!='yu.tvled.v8.replay.1' or data.get('field_order')!=FIELDS: raise ValueError('bad schema')
    cases=data['events']; lines=[]
    for ev in cases:
        if not set(ev['fields']).issubset(FIELDS) or not re.fullmatch('[a-z0-9_]+',ev['name']): raise ValueError('bad row')
        lines.append(' '.join([ev['name']]+[str(ev['fields'].get(f,'?')) for f in FIELDS]))
    result=subprocess.run([str(exe.resolve()),'--replay'],input='\n'.join(lines)+'\n',text=True,capture_output=True,timeout=15,check=True)
    expect=[' '.join([e['name'],*e['expected'],'0','0']) for e in cases]
    actual=result.stdout.splitlines()
    if actual!=expect: raise ValueError(f'replay mismatch: {actual!r} != {expect!r}')
    print(result.stdout,end='');print(f'replay={len(actual)}/{len(expect)}; foreign receipts cannot authorize PLAY; physical_output=off')
def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--reference',type=Path);p.add_argument('--guard',type=Path);p.add_argument('--child',type=Path);p.add_argument('--late',type=Path)
    p.add_argument('--fixture',type=Path,default=Path(__file__).with_name('v8-link-replay-evidence.json'))
    p.add_argument('--write-fixture',action='store_true');p.add_argument('--exe',type=Path,required=True)
    a=p.parse_args()
    if a.reference:
        if not a.guard or not a.child:p.error('--guard and --child required for import')
        data=import_evidence(a)
        if not a.write_fixture and data!=json.loads(a.fixture.read_text('utf-8')):raise ValueError('evidence source changed; review manually')
    else:
        if a.write_fixture or a.guard or a.child or a.late:p.error('partial import')
        data=json.loads(a.fixture.read_text('utf-8'))
    run(data,a.exe)
    if a.write_fixture:
        with a.fixture.open('w',encoding='utf-8',newline='\n') as out:out.write(json.dumps(data,indent=2,sort_keys=True)+'\n')
if __name__=='__main__':main()
