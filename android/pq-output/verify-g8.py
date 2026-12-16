#!/usr/bin/env python3
"""Compare adapted full-frame BT.2020/PQ with independent float64 inverse EOTF."""
import argparse
import hashlib
from pathlib import Path
import numpy as np

def digest(path):
    with path.open("rb") as f:
        return hashlib.file_digest(f,"sha256").hexdigest()

def unpack(pixels, red_low):
    low=pixels&1023
    mid=(pixels>>10)&1023
    high=(pixels>>20)&1023
    return np.stack((low,mid,high) if red_low else (high,mid,low),axis=-1)

def inverse_thresholds(scale):
    # Invert each *half-code* luminance boundary instead of repeating the shader OETF.
    n=np.arange(1023,dtype=np.float64)
    m=((n+0.5)/1023.0)**(32.0/2523.0)
    p=np.maximum(m-3424.0/4096.0,0.0)/(2413.0/128.0-2392.0/128.0*m)
    return p**(16384.0/2610.0)*10000.0/scale

def verify(out, mode, reference_fp16, reference_lut):
    w,h=1920,1080
    dw,dh=(w,h) if mode=="full" else (w//5,h//5)
    assert digest(out/"linear.bin")==digest(reference_fp16), "motion/tone pixels changed"
    assert digest(out/"lut.bin")==digest(reference_lut), "controller LUT changed"
    expected_shape=(3,h,w,4)
    assert (out/"linear.bin").stat().st_size==np.prod(expected_shape)*2, "not exactly 3 mapped frames"
    assert (out/"lut.bin").stat().st_size==3*1024*2
    linear=np.memmap(out/"linear.bin",mode="r",dtype="<f2",shape=expected_shape)
    thresholds=inverse_thresholds(400.0)
    bad_scale=inverse_thresholds(100.0)
    x=((2*np.arange(dw)+1)*w)//(2*dw)
    y=((2*np.arange(dh)+1)*h)//(2*dh)
    full_count=0
    total_wrong_scale=0
    total_swap=0
    discrepancies=[0,0]
    last=None
    for red_low,name in [(True,"r-low.bin"),(False,"b-low.bin")]:
        assert (out/name).stat().st_size==3*dw*dh*4, name
    red=np.memmap(out/"r-low.bin",mode="r",dtype="<u4",shape=(3,dh,dw))
    blue=np.memmap(out/"b-low.bin",mode="r",dtype="<u4",shape=(3,dh,dw))
    for frame in range(3):
        samples=linear[frame,y[:,None],x[None,:]]
        assert np.isfinite(samples).all() and np.all(samples[...,3]==1.0)
        selected=np.clip(samples[...,:3].astype(np.float64),0,1)
        expected=np.searchsorted(thresholds,selected).astype(np.int16)
        r=unpack(red[frame],True).astype(np.int16)
        b=unpack(blue[frame],False).astype(np.int16)
        assert np.all(red[frame]>>30==3) and np.all(blue[frame]>>30==3)
        assert np.array_equal(r,b), f"channel order mismatch at frame {frame+1}"
        for i,codes in enumerate((r,b)):
            err=np.abs(codes-expected)
            assert int(err.max())<=1, (mode,frame,err.max())
            discrepancies[i]+=int(np.count_nonzero(err))
        rbswap=np.abs(r[...,::-1]-expected)
        scaled=np.searchsorted(bad_scale,selected).astype(np.int16)
        total_swap+=np.count_nonzero(rbswap>1)
        total_wrong_scale+=np.count_nonzero(np.abs(r-scaled)>1)
        full_count+=r.size
        changed=0 if last is None else np.count_nonzero(r!=last)
        if last is not None: assert changed>r.size//16, "fixture did not exercise a scene change"
        last=r
        print(f"{mode} frame={frame+1} packed_PQ_max={r.max()} changed_from_prev={changed}")
    assert total_wrong_scale>full_count//5 and total_swap>full_count//20, "negative control weak"
    print(f"PASS {mode}: {full_count*2:,} RGB channels over both 10-bit packings, "
          f"within 1 code {discrepancies}; wrong 100 nits={total_wrong_scale:,}, "
          f"R/B swap={total_swap:,}, 3 frames with opaque alpha, exact original FP16 and LUT")

if __name__=="__main__":
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("result",type=Path)
    p.add_argument("mode",choices=["full","preview"])
    p.add_argument("reference_fp16",type=Path)
    p.add_argument("reference_lut",type=Path)
    args=p.parse_args()
    verify(args.result,args.mode,args.reference_fp16,args.reference_lut)
