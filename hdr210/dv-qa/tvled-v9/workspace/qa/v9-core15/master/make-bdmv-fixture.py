"""Offline title fixture. Split the local synthetic P7 stream into two HEVC PIDs."""
from pathlib import Path
import re, struct, subprocess
here = Path(__file__).parent.resolve()
root = here/'FEL-双层'/'BDMV'
for folder in ('PLAYLIST','STREAM','CLIPINF'):
    (root/folder).mkdir(exist_ok=True, parents=True)
def ff(*args):
    subprocess.run(['ffmpeg','-nostdin','-loglevel','error','-y',*args],cwd=here,check=True)
ff('-i','title23976.mp4','-map','0:v','-c','copy','-bsf:v','hevc_mp4toannexb','-f','hevc','combined.hevc')
with (here/'bl.hevc').open('wb') as bl, (here/'el.hevc').open('wb') as el:
    for nal in re.split(b'\x00\x00+\x01',(here/'combined.hevc').read_bytes()):
        if not nal:continue
        kind=nal[0]>>1 & 63
        if kind not in (62,63):bl.write(b'\0\0\0\1'+nal)
        if kind in (35,62,63):el.write(b'\0\0\0\1'+(nal[2:] if kind==63 else nal))
for index in (1,2):
    ff('-r','24000/1001','-i','bl.hevc','-r','24000/1001','-i','el.hevc',
       '-f','lavfi','-i','anullsrc=channel_layout=stereo:sample_rate=48000:duration=12.012',
       '-map','0:v','-map','1:v','-map','2:a','-c:v','copy','-c:a','ac3','-b:a','192k',
       '-streamid','0:0x1011','-streamid','1:0x1015','-streamid','2:0x1100',
       '-output_ts_offset',str(8+index),'-muxdelay','0','-mpegts_m2ts_mode','1',
       root/'STREAM'/f'{index:05}.m2ts')
