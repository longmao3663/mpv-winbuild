# SPDX-License-Identifier: MIT
import json, os, pathlib, socket, subprocess, sys, time, traceback
import argparse
p=argparse.ArgumentParser(description="Run synthetic DV/EL/seek regression on a caller-supplied isolated X11/Vulkan display.")
p.add_argument("--mpv",required=True,type=pathlib.Path)
p.add_argument("--fixtures",required=True,type=pathlib.Path)
p.add_argument("--scratch",required=True,type=pathlib.Path)
p.add_argument("--hdr10-source",type=pathlib.Path,help="authorized local synthetic 1080p HDR10 clip for optional MADVR regression")
p.add_argument("cases",nargs="*")
args=p.parse_args()
mpv=args.mpv.resolve(strict=True)
q=args.scratch.resolve(strict=True); logs=q/"logs"; caps=q/"captures"; media=args.fixtures.resolve(strict=True)
for path in (logs,caps,q/"home",q/"app-conf",q/"data",q/"cache"):path.mkdir(exist_ok=True)
config=q/"app-conf";(config/"script-opts").mkdir(exist_ok=True)
env=os.environ.copy()
if not env.get("DISPLAY"):raise SystemExit("Provide an isolated X11/XWayland DISPLAY and XAUTHORITY")
env.update(HOME=str(q/"home"), XDG_DATA_HOME=str(q/"data"), XDG_CONFIG_HOME=str(config),
           XDG_CACHE_HOME=str(q/"cache"), GSETTINGS_BACKEND="memory",
           PULSE_SERVER="unix:"+str(q/"no-pulse"),DBUS_SESSION_BUS_ADDRESS="unix:path="+str(q/"no-bus"))
vk=['--vo=gpu-next','--gpu-api=vulkan','--gpu-context=x11vk','--geometry=768x432','--target-trc=gamma2.2','--target-prim=bt.709','--target-peak=80','--hdr-compute-peak=no','--dither-depth=no']
keys=['dolby-vision-profile','dolby-vision-compatibility-id','dolby-vision-rpu-declared','dolby-vision-bl-declared','dolby-vision-el-declared']
fkeys=['dolby-vision-bl-rpu-buffer','dolby-vision-bl-parsed-metadata','dolby-vision-el-rpu-buffer','dolby-vision-el-parsed-metadata','dolby-vision-mapped-metadata','dolby-vision-el-associated','dolby-vision-residual-signaled','dolby-vision-el-type-signaled']
class Session:
    def __init__(self,name,path,opts=(),gpu=True,configdir=False):
        self.n=0; self.name=name; self.sk=q/'test-ipc'; self.sk.unlink(missing_ok=True)
        assert len(os.fsencode(self.sk)) < 108
        self.log=logs/f'qa-{name}.log'; self.term=open(logs/f'qa-{name}.term','w')
        args=[f'--config-dir={config}','--load-scripts=no'] if configdir else ['--no-config','--load-scripts=no']
        args+=list(vk if gpu else ['--vo=null'])
        args+=['--hwdec=no','--ao=null','--pause=yes','--keep-open=yes','--audio=no','--osc=no','--osd-level=0','--terminal=no',
               '--msg-level=all=v,enhancement_pair=trace',f'--log-file={self.log}',f'--input-ipc-server={self.sk}',f'--title=dv-qa-{name}']
        self.proc=subprocess.Popen([str(mpv),*args,*opts,'--',str(path)],env=env,cwd=q,stdout=self.term,stderr=self.term)
        self.sock=socket.socket(socket.AF_UNIX)
        self.sock.settimeout(15)
        deadline=time.monotonic()+15
        while True:
            try:self.sock.connect(str(self.sk));break
            except (FileNotFoundError,ConnectionRefusedError):
                if self.proc.poll()!=None or time.monotonic()>deadline:
                    raise RuntimeError(f'{name} failed startup {self.proc.poll()}')
                time.sleep(.1)
        self.file=self.sock.makefile('rb')
    def __enter__(self):return self
    def __exit__(self,*a):
        try:self.sock.sendall(b'{"command":["quit"]}\n')
        except OSError:pass
        self.file.close(); self.sock.close()
        try:self.proc.wait(timeout=8)
        except subprocess.TimeoutExpired:self.proc.kill();self.proc.wait()
        self.term.close(); self.sk.unlink(missing_ok=True)
    def cmd(self,*arg,check=True):
        self.n+=1; self.sock.sendall(json.dumps(dict(command=arg,request_id=self.n)).encode()+b'\n')
        for row in self.file:
            obj=json.loads(row)
            if obj.get('request_id')!=self.n:continue
            if check and obj.get('error')!='success':raise RuntimeError((arg,obj))
            return obj.get('data')
        raise RuntimeError('IPC disconnected')
    def get(self,p):return self.cmd('get_property',p,check=False)
    def wait(self,f,seconds=18):
        deadline=time.monotonic()+seconds
        while time.monotonic()<deadline:
            if z:=f():return z
            time.sleep(.1)
        raise RuntimeError(f'{self.name} timeout: {self.get("time-pos")}, VO {self.get("current-vo")} frame {self.get("video-frame-info")}')
    def snap(self):
        out={k:self.get('current-tracks/video/'+k) for k in keys}
        out.update({k:self.get('video-frame-info/'+k) for k in fkeys})
        out.update({k:self.get(k) for k in ['time-pos','vo-configured','current-vo','video-dec-params','hwdec-current']})
        return out
    def ready(self):
        self.wait(lambda:self.get('vo-configured') and self.get('video-frame-info'))
        return self.snap()
    def seek(self,sec):
        self.cmd('seek',sec,'absolute+exact')
        self.wait(lambda:not self.get('seeking') and self.get('time-pos') is not None and abs(self.get('time-pos')-sec)<.08 and self.get('video-frame-info'))
        return self.snap()
    def capture(self,suffix):
        dst=caps/f'{self.name}-{suffix}.png';dst.unlink(missing_ok=True)
        self.cmd('screenshot-to-file',str(dst),'window')
        assert dst.stat().st_size>100
        return dst.name
def get(s,short):return s['dolby-vision-'+short]
def case(name,p,compat,expected_el,expected_type=None):
    with Session(name,media/f'{name}.mp4') as m:
        a=m.ready(); passes=m.get('vo-passes'); shot=m.capture('initial')
        if expected_type=='FEL':
            assert any('enhancement layer' in v.get('desc','') for v in (passes or {}).get('fresh',[])),passes
        b=m.seek(.6); shot2=m.capture('seek600')
        for t in (a,b):
            assert get(t,'profile')==p,t
            assert get(t,'compatibility-id')==compat,t
            assert get(t,'rpu-declared') is True,t
            assert get(t,'bl-rpu-buffer') is True,t
            assert get(t,'bl-parsed-metadata') is True,t
            assert get(t,'el-associated')==expected_el,t
            if expected_type:assert get(t,'el-type-signaled')==expected_type,t
        return dict(initial=a,seek=b,caps=[shot,shot2],gpu_passes=passes)
def missing():
    with Session('p7missing',media/'p7missing.mp4') as m:
        start=m.ready()
        a=m.seek(.6); ca=m.capture('missing600')
        b=m.seek(1.125); cb=m.capture('recover1125')
        assert get(start,'el-associated') is True,start
        assert get(a,'el-associated') is False,a
        assert get(a,'bl-parsed-metadata') is True,a
        assert get(b,'el-associated') is True,b
        return dict(initial=start,missing=a,recovered=b,caps=[ca,cb])
def malformed():
    with Session('bad-rpu',media/'bad.mp4') as m:
        a=m.ready(); assert get(a,'profile')==5,a
        assert get(a,'bl-parsed-metadata') is False,a
        assert get(a,'el-associated') is False,a
        assert get(a,'mapped-metadata') is False,a
        return a
def native_hdr210():
    f=args.hdr10_source.resolve(strict=True)
    opts=['--pause=no','--hwdec=vaapi','--hwdec-codecs=all','--vaapi-device=/dev/dri/renderD128','--vf=madvr-hdr210=native-gpu=yes:recovered-controller=yes:recovered-picture=yes:recovered-mode1=yes:compare=yes:presentation=display:target-gamut=bt709:peak-nits=80:measure-peak-nits=80:out-w=768:out-h=432']
    with Session('hdr10-hdr210',f,opts) as m:
        m.wait(lambda:(m.get('hdr210-output') or {}).get('mapped'))
        output=m.get('hdr210-output'); assert output['view-mode']=='split',output
        assert m.get('hwdec-current')=='vaapi'
        result=m.snap(); result['hdr210-output']=output; result['capture']=m.capture('split')
        return result
def seek_stress():
    elapsed=time.monotonic()
    with Session('seek-stress',media/'p7missing-long.mp4') as m:
        initial=m.ready(); assert get(initial,'el-associated') is True,initial
        evidence=[]
        for when,expect in [(.75,False),(1.25,True),(2.25,False),(2.75,True),(.125,True),(3.75,False),(4.25,True),(0.,True)]:
            state=m.seek(when)
            assert get(state,'el-associated') is expect,(when,state)
            assert get(state,'bl-parsed-metadata') is True
            evidence.append((when,state['time-pos'],get(state,'el-associated')))
    assert m.proc.returncode==0,m.proc.returncode
    return dict(seeks=evidence,wall_s=round(time.monotonic()-elapsed,3),process_exit=m.proc.returncode)
def broken_stress():
    elapsed=time.monotonic()
    with Session('broken-stress',media/'p7broken.mp4',['--pause=no','--untimed=yes']) as m:
        # A 144-picture stream carries declared EL NALs but no decodable EL.
        # 500ms per picture would take >60s; one recovery budget must not.
        m.wait(lambda:m.get('eof-reached'),seconds=15)
        state=m.snap()
        assert get(state,'el-associated') is False,state
        assert state['time-pos'] is not None and state['time-pos']>5.7,state
    assert m.proc.returncode==0,m.proc.returncode
    wall=time.monotonic()-elapsed
    import re
    text=m.log.read_text()
    matches=re.findall(r'\[\s*([0-9.]+)\]\[v\]\[enhancement_pair\] emitting unmatched BL .*?\(bl_pending=(\d+) el_pending=(\d+)\)',text)
    assert matches, 'no BL fallback evidence'
    times=[float(t) for t,_,_ in matches]
    waits=sum(b-a>=.4 for a,b in zip(times,times[1:]))
    blmax=max(int(b) for _,b,_ in matches); elmax=max(int(e) for _,_,e in matches)
    assert blmax<=8 and elmax<=8,(blmax,elmax)
    assert wall<15 and waits<=1,(wall,waits)
    return dict(pictures=144,fallback_logs=len(matches),max_pending_bl=blmax,max_pending_el=elmax,
                intervals_ge_400ms=waits,wall_s=round(wall,3),state=state,exit_code=m.proc.returncode)
cases={'p5':lambda:case('p5',5,0,False),'p81':lambda:case('p81',8,1,False),'p84':lambda:case('p84',8,4,False),
       'p7mel':lambda:case('p7mel',7,6,True,'MEL'),'p7fel':lambda:case('p7fel',7,6,True,'FEL'),'p7missing':missing,'bad':malformed,'seek-stress':seek_stress,'broken-stress':broken_stress,'hdr10-hdr210':native_hdr210}
def main():
    results={}
    for name,fun in cases.items():
        if args.cases and name not in args.cases:continue
        if name=='hdr10-hdr210' and not args.hdr10_source:
            print('SKIP',name,'provide --hdr10-source',flush=True); continue
        try:
            info=fun(); results[name]={'status':'PASS','data':info}; print('PASS',name,flush=True)
        except Exception as e:
            results[name]={'status':'FAIL','error':repr(e),'trace':traceback.format_exc()}; print('FAIL',name,repr(e)[:500],flush=True)
        (logs/'dv-smoke.json').write_text(json.dumps(results,ensure_ascii=False,indent=2))
    return int(any(x['status']!='PASS' for x in results.values()))
if __name__=='__main__':raise SystemExit(main())
