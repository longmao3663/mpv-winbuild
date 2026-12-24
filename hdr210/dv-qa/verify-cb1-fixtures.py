#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Actual opt-in CB1 GLES swapchain regression on a caller-owned isolated X11 display."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import socket
import subprocess
import time
from PIL import Image, ImageChops, ImageStat

p=argparse.ArgumentParser(description=__doc__)
p.add_argument("--mpv",type=Path,required=True)
p.add_argument("--fixtures",type=Path,required=True)
p.add_argument("--scratch",type=Path,required=True)
p.add_argument("cases",nargs="*")
a=p.parse_args()
mpv=a.mpv.resolve(strict=True)
media=a.fixtures.resolve(strict=True)
scratch=a.scratch.resolve(strict=True)
if not os.environ.get("DISPLAY") or not os.environ.get("XAUTHORITY"):
    raise SystemExit("Supply an isolated X11/XWayland DISPLAY and XAUTHORITY; never default to the user's desktop")
for n in ("home","config","cache","data"): (scratch/n).mkdir(exist_ok=True)
env=dict(os.environ,HOME=str(scratch/"home"),XDG_DATA_HOME=str(scratch/"data"),
         XDG_CONFIG_HOME=str(scratch/"config"),XDG_CACHE_HOME=str(scratch/"cache"),
         PULSE_SERVER="unix:"+str(scratch/"no-pulse"),
         DBUS_SESSION_BUS_ADDRESS="unix:path="+str(scratch/"no-bus"),
         GSETTINGS_BACKEND="memory")
commit_re=re.compile(r"CB1 Reference SDR submitted epoch=(\d+) picture=(\d+)")
common=["--no-config","--load-scripts=no","--vo=gpu-next","--hwdec=no",
        "--ao=null","--audio=no","--no-osc","--osd-level=0","--sid=no",
        "--interpolation=no","--terminal=no","--screenshot-format=png","--screenshot-tag-colorspace=yes","--msg-level=all=v"]

class Session:
    def __init__(self,name,clip,uhd=False,opts=()):
        self.title="dv-ref-qa-"+name
        self.log=scratch/(name+".log");self.log.unlink(missing_ok=True)
        self.socket_path=scratch/"cb1-ipc"
        self.socket_path.unlink(missing_ok=True)
        if len(os.fsencode(self.socket_path))>=108:raise RuntimeError("IPC path too long")
        self.term=(scratch/(name+".term")).open("w")
        size="768x432" if uhd else "384x256"
        cmd=[str(mpv),*common,"--gpu-api=opengl","--gpu-context=x11egl","--opengl-es=yes",
             "--cb1-reference=sdr","--cb1-peak=80","--cb1-assume-gamma22=yes",
             "--pause=yes","--keep-open=yes","--force-window=yes","--geometry="+size,
             "--log-file="+str(self.log),"--input-ipc-server="+str(self.socket_path),
             "--title="+self.title,*opts,"--",str(media/(clip+".mp4"))]
        self.proc=subprocess.Popen(cmd,env=env,cwd=scratch,stdout=self.term,stderr=self.term)
        self.sock=socket.socket(socket.AF_UNIX);self.sock.settimeout(20);self.req=0
        self.file=None
        try:
            end=time.monotonic()+15
            while True:
                try:self.sock.connect(str(self.socket_path));break
                except (FileNotFoundError,ConnectionRefusedError):
                    if self.proc.poll() is not None or time.monotonic()>end:raise RuntimeError("startup failed")
                    time.sleep(.1)
            self.file=self.sock.makefile("rb")
        except BaseException:
            self.close();raise
    def close(self):
        try:self.sock.sendall(b'{"command":["quit"]}\n')
        except OSError:pass
        if self.file:self.file.close()
        self.sock.close()
        try:self.proc.wait(timeout=8)
        except subprocess.TimeoutExpired:self.proc.kill();self.proc.wait()
        self.term.close();self.socket_path.unlink(missing_ok=True)
    def __enter__(self):return self
    def __exit__(self,*_):self.close()
    def cmd(self,*args,check=True):
        self.req+=1
        self.sock.sendall(json.dumps(dict(command=args,request_id=self.req)).encode()+b"\n")
        for line in self.file:
            result=json.loads(line)
            if result.get("request_id")!=self.req:continue
            if check and result.get("error")!="success":raise RuntimeError((args,result))
            return result.get("data")
        raise RuntimeError("IPC unavailable")
    def get(self,name):return self.cmd("get_property",name,check=False)
    def commits(self):
        return [(int(e),int(n)) for e,n in commit_re.findall(self.log.read_text(errors="replace"))]
    def wait(self,condition,seconds=20):
        until=time.monotonic()+seconds
        while time.monotonic()<until:
            if self.proc.poll() is not None:raise RuntimeError(f"player exited: {self.proc.returncode}")
            if result:=condition():return result
            time.sleep(.1)
        raise RuntimeError(f"no expected CB1 submission; inspect {self.log}")
    def ready(self,pts,previous=0):
        self.wait(lambda:len(self.commits())>previous and self.get("vo-configured") and
                  not self.get("seeking") and self.get("time-pos") is not None and
                  abs(self.get("time-pos")-pts)<.065)
        return {"pts":self.get("time-pos"),"commits":self.commits(),
                "frame":self.get("video-frame-info"),"target":self.get("video-target-params")}
    def seek(self,pts):
        count=len(self.commits())
        self.cmd("seek",str(pts),"absolute+exact")
        return self.ready(pts,count)
    def capture(self,filename,black_fixture=False):
        # The CB1 window screenshot path reads the already-resolved, committed
        # RGB cache. It must not fall back to a raw decoder or native rerender.
        dest=scratch/(filename+".png")
        dest.unlink(missing_ok=True)
        before=self.log.read_text(errors="replace").count("CB1 window screenshot: exact committed")
        self.cmd("screenshot-to-file",str(dest),"window")
        self.wait(lambda:dest.exists() and dest.stat().st_size>100 and
                  self.log.read_text(errors="replace").count("CB1 window screenshot: exact committed")>before)
        picture=Image.open(dest).convert("RGB")
        if black_fixture:
            # Public profile5.bin maps luma to zero and chroma to constant
            # neutral 0.5 (ffprobe: Y poly_coef=0,0). Black is expected.
            assert all(hi==0 for lo,hi in picture.getextrema()),picture.getextrema()
        elif max(hi-lo for lo,hi in picture.getextrema())<5:
            raise RuntimeError("non-degenerate CB1 RGB fixture is blank/uniform")
        return dest

def positive(name,clip,el=False,seek=True):
    with Session(name,clip,uhd=clip.startswith("cb1-")) as s:
        first=s.ready(0)
        assert first["frame"].get("dolby-vision-mapped-metadata") is True,first
        if el:
            assert first["frame"].get("dolby-vision-el-associated") is True,first
            expected="layer=MEL el-associated=1 fel-reconstructed=0" if name=="mel" else "layer=FEL el-associated=1 fel-reconstructed=1"
            assert expected in s.log.read_text(errors="replace"),expected
        shot=s.capture(name+"-first",black_fixture=name=="p5")
        # Repeated exposure while paused must not commit another picture identity.
        epoch=s.commits()[-1][0]; count=len(s.commits())
        time.sleep(.25)
        repeated=s.capture(name+"-paused",black_fixture=name=="p5")
        assert shot.read_bytes()==repeated.read_bytes(),"same paused picture changed"
        assert len(s.commits())==count
        forbidden=scratch/(name+"-wrong-source.png")
        forbidden.unlink(missing_ok=True)
        s.cmd("screenshot-to-file",str(forbidden),"video",check=False)
        assert not forbidden.exists(),"CB1 window capture silently replaced with native file"
        assert "CB1 screenshot requires window mode" in s.log.read_text(errors="replace")
        second=None
        if seek:
            second=s.seek(2/24 if clip.startswith("cb1-") else .625)
            assert second["commits"][-1][0]>epoch,second
            s.capture(name+"-seek",black_fixture=name=="p5")
        return {"first":first,"seek":second,"image":str(shot)}

def negative(name,opts,reason):
    log=scratch/(name+".log");log.unlink(missing_ok=True)
    cmd=[str(mpv),*common,"--gpu-api=opengl","--gpu-context=x11egl","--opengl-es=yes",
         "--cb1-reference=sdr","--cb1-assume-gamma22=yes","--geometry=384x256",
         "--frames=3","--log-file="+str(log),*opts,"--",str(media/"p5.mp4")]
    proc=subprocess.run(cmd,env=env,cwd=scratch,stdout=subprocess.DEVNULL,stderr=subprocess.DEVNULL,timeout=15)
    text=log.read_text(errors="replace")
    assert reason in text,text[-1000:]
    assert not commit_re.search(text) and "CB1 Reference HDR10 submitted" not in text
    return {"exit":proc.returncode,"reason":reason}

names=a.cases or ["p5","p81","p84","mel","fel","fel-alt","hdr-reject","vulkan-reject"]
results={}
for name in names:
    if name in ("p5","p81","p84"):results[name]=positive(name,name)
    elif name=="mel":results[name]=positive(name,"cb1-p7mel",el=True)
    elif name=="fel":results[name]=positive(name,"cb1-p7fel",el=True)
    elif name=="fel-alt":results[name]=positive(name,"cb1-p7fel-alt",el=True)
    elif name=="hdr-reject":results[name]=negative(name,["--cb1-reference=hdr10","--cb1-panel=oled","--cb1-gamut=bt2020","--cb1-peak=500"],"HDR10 not negotiated")
    elif name=="vulkan-reject":results[name]=negative(name,["--gpu-api=vulkan","--gpu-context=x11vk"],"matched native GLES adapter not available")
    else:raise RuntimeError("unknown case "+name)
    print("PASS",name,flush=True)
if "fel" in results and "fel-alt" in results:
    def logical_layers(clip):
        nals=[u for u in re.split(b'\x00\x00(?:\x00)?\x01',(media/(clip+".hevc")).read_bytes()) if u]
        # The generator wraps each external EL NAL inside type 63; BL+RPU remain untouched.
        return ([x for x in nals if ((x[0]>>1)&63)!=63],
                [x for x in nals if ((x[0]>>1)&63)==63])
    bl_a,el_a=logical_layers("cb1-p7fel")
    bl_b,el_b=logical_layers("cb1-p7fel-alt")
    assert bl_a==bl_b and el_a!=el_b and el_a and el_b
    bl_rpu_sha256=hashlib.sha256(b"".join(b'\x00\x00\x00\x01'+n for n in bl_a)).hexdigest()
    pic1=Image.open(results["fel"]["image"]).convert("RGB")
    pic2=Image.open(results["fel-alt"]["image"]).convert("RGB")
    assert pic1.size==pic2.size
    diff=ImageChops.difference(pic1,pic2)
    channel_mean=ImageStat.Stat(diff).mean
    changed=sum(max(pixel)>0 for pixel in diff.getdata())
    assert changed>0,"changing only the synthetic FEL residual had no effect"
    results["fel-pixel-ab"]={"raster":list(pic1.size),"same_bl_and_rpu":True,"bl_rpu_sha256":bl_rpu_sha256,
                             "changed_pixels":changed,"mean_abs_rgb8":channel_mean}
    print("PASS FEL pixel A/B",results["fel-pixel-ab"],flush=True)
(scratch/"results.json").write_text(json.dumps(results,indent=2)+"\n")
