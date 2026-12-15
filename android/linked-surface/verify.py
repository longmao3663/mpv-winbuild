#!/usr/bin/env python3
"""Verify only the exact G2 center-crop coordinates sampled by the G3 Surface preview."""
import argparse
import hashlib
from pathlib import Path
import re
import struct

SRC_W, SRC_H, W, H, CROP = 1920, 640, 384, 128, 32
RECORD = 40+293*4+(64*36*2)+1024*2+CROP*CROP*8
PXR3_SHA = {
    "main": "6dbea3fdccd517f9fa06dee51300e876ee8771c8258b6b879606c0e5afc70187",
    "fork": "92c4fdbb4cfb03913e64b3a4339dc36a8ff3199ace704229f2a41a718befe21a",
}
CROP_X, CROP_Y = (SRC_W-CROP)//2, (SRC_H-CROP)//2
POINTS = [(x,y,x*5+2,y*5+2) for y in range(H) for x in range(W)
          if CROP_X <= x*5+2 < CROP_X+CROP and CROP_Y <= y*5+2 < CROP_Y+CROP]


def refs(path, sequence):
    b=path.read_bytes()
    assert hashlib.sha256(b).hexdigest()==PXR3_SHA[sequence], "unexpected frozen G2 readback SHA"
    assert struct.unpack_from("<4s5I",b)==(b"PXR3",SRC_W,SRC_H,3,CROP,RECORD)
    assert len(b)==24+3*RECORD
    metadata=[]
    crops=[]
    for i in range(3):
        record=24+i*RECORD
        ordinal,previous,reduced,_,_,target,_,_,scalar=struct.unpack_from("<6IfId",b,record)
        assert (ordinal,previous,reduced)==(i+1,int(i>0),int(i>0))
        metadata.append((previous,reduced,target,scalar))
        start=24+(i+1)*RECORD-CROP*CROP*8
        crops.append(tuple(struct.iter_unpack("<4H",b[start:start+CROP*CROP*8])))
    return crops,metadata


def quant(x):
    return max(0,min(255,int(255*x+0.5)))


def gamma_to_srgb(w):
    g=w/65535
    linear=g**2.4
    out=12.92*linear if linear<=0.0031308 else 1.055*linear**(1/2.4)-0.055
    return quant(out)


def pixelcopy(path):
    b=path.read_bytes()
    assert len(b)==W*H*4 and all(v==255 for v in b[3::4]), f"invalid opaque sRGB bitmap {path}"
    return b


def compare(label,b,crop):
    normal=[]; flipped=[]; raw_tag=[]
    for x,y,sx,sy in POINTS:
        index=(sy-CROP_Y)*CROP+(sx-CROP_X)
        flip_x=SRC_W-1-sx
        assert CROP_X<=flip_x<CROP_X+CROP
        mirror_index=(sy-CROP_Y)*CROP+(flip_x-CROP_X)
        target=crop[index]
        mirror=crop[mirror_index]
        assert target[3]==65535 and mirror[3]==65535
        rgb=b[4*(y*W+x):4*(y*W+x)+3]
        normal.extend(abs(c-gamma_to_srgb(t)) for c,t in zip(rgb,target[:3]))
        raw_tag.extend(abs(c-quant(t/65535)) for c,t in zip(rgb,target[:3]))
        flipped.extend(abs(c-gamma_to_srgb(t)) for c,t in zip(rgb,mirror[:3]))
    print(f"{label}: checked {len(POINTS)} exact lattice pixels ({len(normal)} RGB components); "
          f"max {max(normal)}, nonzero {sum(v!=0 for v in normal)}, over 1 {sum(v>1 for v in normal)}; "
          f"negative raw-tag max {max(raw_tag)}, horizontal flip max {max(flipped)}")
    assert max(normal)<=1, f"{label}: correct G2 witness comparison exceeds 1 RGB8 code"
    return max(raw_tag),max(flipped)


def verify_native(log_path, metas, mode):
    log=log_path.read_text(errors="replace")
    wsi=re.findall(r"WSI epoch=([12]).*? extent=384x128 format=(\d+) colorspace=(\d+) "
                   r"srgb_attachment=([01]) swap_images=\d+ present_fences=1 final_view=(0x[0-9a-f]+)", log)
    assert len(wsi)==2 and {x[0] for x in wsi}=={"1","2"}, "missing native WSI configuration"
    swap={}
    for epoch,fmt,colorspace,srgb,view in wsi:
        assert colorspace=="0"
        assert int(fmt) in (43,50) if srgb=="1" else int(fmt) in (37,44)
        if mode=="unorm":
            assert srgb=="0", "UNORM branch not exercised"
        swap[int(epoch)]=(fmt,srgb,view)
    frames=re.findall(r"PRESENT_QUEUED epoch=([12]) ordinal=([123]) previous=([01]) reduced=([01]) "
                      r"scalar=(\S+) target=(\d+) image=\d+ direct_final_view=(0x[0-9a-f]+) "
                      r"stats_readback=(\d+) rgba_readback=(\d+) window_format=(\d+)",log)
    assert [(int(f[0]),int(f[1])) for f in frames]==[(e,i) for e in (1,2) for i in (1,2,3)]
    for epoch,ordinal,prev,reduced,scalar,target,view,stats,rgba,fmt in frames:
        n,e=int(ordinal),int(epoch)
        assert (int(prev),int(reduced),int(target),float.fromhex(scalar))==metas[n-1]
        assert fmt==swap[e][0] and view==swap[e][2] and stats=="5780" and rgba=="0"
    retired=re.findall(r"STOP epoch=([12]) successful_ordinals=3 retired=1",log)
    assert retired==["1","2"]
    print(f"Native: formats {tuple(x[0] for x in swap.values())}, two joined present-fence stops; "
          "each of 6 steps logs 5780 statistics/motion bytes, zero RGBA readback, correct final VkImageView, "
          "and G2 history/scalar/target.")

def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("g2_pxr",type=Path)
    p.add_argument("captures",type=Path)
    p.add_argument("sequence",choices=sorted(PXR3_SHA))
    p.add_argument("--logcat",type=Path)
    p.add_argument("--mode",choices=("default","unorm"),default="default")
    args=p.parse_args()
    images,metas=refs(args.g2_pxr,args.sequence)
    if args.logcat:
        verify_native(args.logcat,metas,args.mode)
    assert len(POINTS)==36
    print(f"G2 crop origin ({CROP_X},{CROP_Y}) has 36 exact Surface lattice locations;")
    print("dest x:",sorted({x for x,_,_,_ in POINTS}),"dest y:",sorted({y for _,y,_,_ in POINTS}))
    print("source x:",sorted({x for _,_,x,_ in POINTS}),"source y:",sorted({y for _,_,_,y in POINTS}))
    firsts=[]; ng=[]
    for epoch in (1,2):
        pics=[]
        for i,ref in enumerate(images,1):
            name=f"e{epoch}-f{i}"
            b=pixelcopy(args.captures/f"{name}.rgba8")
            pics.append(b)
            ng.append(compare(name,b,ref))
        assert len(set(pics))==3, f"epoch {epoch}, outputs did not advance"
        firsts.append(pics)
    hold=pixelcopy(args.captures/"e1-held.rgba8")
    ng.append(compare("e1-held",hold,images[0]))
    assert hold==firsts[0][0], "idle on same Surface changed pixels"
    assert firsts[0]==firsts[1], "destroy/recreate reset did not reproduce each of the three whole Surface captures"
    assert max(a for a,_ in ng)>1 and max(b for _,b in ng)>1, "wrong reference did not distinguish transfer/orientation"
    print("PASS: validated G2-overlapping sRGB samples, discriminated wrong-tag and mirrored reference; "
          "complete copies stable on idle/recreate. No pixel-reference claim outside the 36 positions per frame.")


if __name__=="__main__":
    main()
