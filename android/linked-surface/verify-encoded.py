#!/usr/bin/env python3
"""Verify actual FFmpeg input timestamps, direct Surface output, and G2 pixel overlap."""
import argparse
import hashlib
from pathlib import Path
import re
import struct
from verify import CROP, RECORD, SRC_H, SRC_W, compare, pixelcopy, refs


def encoded_reference(path,n):
    if n==3:
        return refs(path,"main")
    b=path.read_bytes()
    assert hashlib.sha256(b).hexdigest()=="aeb103ebad620239e12a0cb51b04e8740d27bcc01f00f9e89aba25b33816961e"
    assert struct.unpack_from("<4s5I",b)==(b"PXR3",SRC_W,SRC_H,6,CROP,RECORD)
    assert len(b)==24+n*RECORD
    crops=[]; metas=[]
    for i in range(n):
        record=24+i*RECORD
        ordinal,prev,reduced,_,_,target,_,_,scalar=struct.unpack_from("<6IfId",b,record)
        assert (ordinal,prev,reduced)==(i+1,int(i>0),int(i>0))
        metas.append((prev,reduced,target,scalar))
        start=record+RECORD-CROP*CROP*8
        crops.append(tuple(struct.iter_unpack("<4H",b[start:start+CROP*CROP*8])))
    return crops,metas


def decoded(log, n):
    coded,crop=("1936x656","8/8") if n==6 else ("1920x640","0/0")
    result=[]
    for line in log.splitlines():
        if "DECODE_FEED " not in line:
            continue
        info=dict(re.findall(r"(\w+)=(\S+)",line.split("DECODE_FEED ",1)[1]))
        keys=("epoch","ordinal","pts","duration","tb","coded","crop","bytes","input","mapped_p010","raw_spool")
        assert all(k in info for k in keys),info
        e,i=int(info["epoch"]),int(info["ordinal"])
        assert int(info["pts"])==(i-1)*1001 and info["duration"]=="1001" and info["tb"]=="1/24000",info
        assert info["coded"]==coded and info["crop"]==crop and info["bytes"]=="3686400",info
        assert info["input"]=="ffmpeg9.1_software" and info["mapped_p010"]=="1" and info["raw_spool"]=="0",info
        result.append((e,i))
    assert result==[(e,i) for e in (1,2) for i in range(1,n+1)],result
    feeds=list(re.finditer(r"DECODE_FEED epoch=([12]) ordinal=(\d+)",log))
    drains=list(re.finditer(r"DECODE_DRAIN epoch=([12]) frames=(\d+) eof=1",log))
    presents=list(re.finditer(r"PRESENT_QUEUED epoch=([12]) ordinal=(\d+)",log))
    assert len(drains)==2 and [(int(x[1]),int(x[2])) for x in drains]==[(1,n),(2,n)]
    assert len(presents)==len(feeds)==2*n
    for j,(f,p) in enumerate(zip(feeds,presents)):
        assert f.groups()==p.groups() and f.start()<p.start()
        if (j+1)%n==0: assert f.start()<drains[j//n].start()<p.start()
    print(f"PASS: 2×{n} FFmpeg n9.1 software-decoded packed P010 feeds, display-order PTS, crop and EOS; no raw spool.")
    return result


def native(log,n,metas,mode):
    rows=re.findall(r"WSI epoch=([12]).*? extent=384x128 format=(\d+) colorspace=(\d+) "
                    r"srgb_attachment=([01]) swap_images=\d+ present_fences=1 final_view=(0x[0-9a-f]+)",log)
    assert len(rows)==2 and {x[0] for x in rows}=={"1","2"}
    formats={}
    for e,fmt,colorspace,srgb,view in rows:
        assert colorspace=="0" and (int(fmt) in ((43,50) if srgb=="1" else (37,44)))
        if mode=="unorm": assert srgb=="0"
        formats[int(e)]=(fmt,view)
    frames=re.findall(r"PRESENT_QUEUED epoch=([12]) ordinal=(\d+) previous=([01]) reduced=([01]) "
                      r"scalar=(\S+) target=(\d+) image=\d+ direct_final_view=(0x[0-9a-f]+) "
                      r"stats_readback=(\d+) rgba_readback=(\d+) window_format=(\d+)",log)
    assert [(int(x[0]),int(x[1])) for x in frames]==[(e,i) for e in (1,2) for i in range(1,n+1)]
    observed={}
    for epoch,ordinal,prev,reduced,scalar,target,view,stats,rgba,fmt in frames:
        e,i=int(epoch),int(ordinal)
        assert (fmt,view)==formats[e] and stats=="5780" and rgba=="0"
        state=(int(prev),int(reduced),int(target),float.fromhex(scalar))
        assert state==metas[i-1],"inconsistent with independent Linux raw-source history/target/scalar"
        if e==1: observed[i]=state
        else: assert state==observed[i],"controller metadata differs after epoch reset"
    assert re.findall(r"STOP epoch=([12]) successful_ordinals="+str(n)+r" retired=1",log)==["1","2"]
    print("PASS: actual Android swapchain direct final engine image, renderer 0 RGBA readback, 2 fence joins; "
          "all controller states match independent Linux raw-source values and repeat after reset.")


def captures(path,n,crops):
    first={}
    for e in (1,2):
        by_frame=[]
        for i in range(1,n+1):
            label=f"e{e}-f{i}"
            b=pixelcopy(path/f"{label}.rgba8")
            by_frame.append(b)
            compare(label,b,crops[i-1])
            if e==1: first[i]=b
            else: assert b==first[i],f"{label} not byte-identical after reset"
        assert len(set(by_frame[:3]))==3,"preview did not advance across the first triplet"
    held=pixelcopy(path/"e1-held.rgba8")
    assert held==first[1],"held Surface changed without a step"
    compare("e1-held",held,crops[0])
    print(f"PASS: {2*n+1} captures, 36 independently checked crop-overlap pixels per capture; "
          "full copies deterministic after idle and reset. No reference claim outside the crop overlap.")


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("g2_reference",type=Path)
    p.add_argument("evidence",type=Path)
    p.add_argument("input",choices=("main","padded"))
    p.add_argument("format",choices=("default","unorm"))
    a=p.parse_args()
    n=6 if a.input=="padded" else 3
    crop,meta=encoded_reference(a.g2_reference,n)
    log=(a.evidence/"logcat.txt").read_text(errors="replace")
    decoded(log,n)
    native(log,n,meta,a.format)
    captures(a.evidence,n,crop)


if __name__=="__main__":
    main()
