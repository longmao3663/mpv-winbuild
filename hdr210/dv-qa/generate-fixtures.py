#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Generate silent, reproducible QA video and attach public test RPU data."""
import argparse,json,pathlib,re,shlex,subprocess
p=argparse.ArgumentParser(description=__doc__)
p.add_argument("--dovi-tool",required=True,type=pathlib.Path)
p.add_argument("--output",required=True,type=pathlib.Path,help="existing approved scratch")
p.add_argument("--encoder-ffmpeg",default="ffmpeg",help="a local x265-enabled encoder")
p.add_argument("--include-uhd",action="store_true",help="six-frame 3840x2160 BL/1920x1080 EL synthetic Reference samples")
a=p.parse_args()
root=a.output.resolve(strict=True)
here=pathlib.Path(__file__).resolve().parent
lock=json.loads((here.parent/'dv-development.lock.json').read_text())['fixtures']
src=a.dovi_tool.resolve(strict=True)
rev=subprocess.check_output(['git','-C',str(src),'rev-parse','HEAD'],text=True).strip()
assert rev==lock['revision'],rev
data=src/'assets/tests'
def run(*cmd):subprocess.run([str(x) for x in cmd],check=True,cwd=root)
x=a.encoder_ffmpeg
for typ,filterstr in [('bl','testsrc2=size=384x256:rate=24:duration=1.5'),('el','color=c=gray:size=384x256:rate=24:duration=1.5')]:
 run(x,'-hide_banner','-loglevel','error','-f','lavfi','-i',filterstr,'-vf','format=yuv420p10le','-an','-threads','1','-c:v','libx265','-preset','ultrafast','-x265-params','pools=1:frame-threads=1:wpp=0:keyint=12:min-keyint=12:scenecut=0:bframes=0:aud=1:repeat-headers=1:log-level=error','-colorspace','bt2020nc','-color_primaries','bt2020','-color_trc','smpte2084','-f','hevc','-y',f'{typ}.hevc')
run(x,'-v','error','-framerate','24','-i','el.hevc','-c','copy','-y','el.mp4')
sc=b'\x00\x00\x00\x01'
def units(path):return [x for x in re.split(b'\x00\x00(?:\x00)?\x01',path.read_bytes()) if x]
def groups(values,expected=36):
 result=[]
 for value in values:
  if ((value[0]>>1)&63)==35:result.append([])
  if not result:result.append([])
  result[-1].append(value)
 assert len(result)==expected,len(result)
 return result
bl=groups(units(root/'bl.hevc'));el=groups(units(root/'el.hevc'))
el_cfg=[u for u in el[0] if ((u[0]>>1)&63) in (32,33,34)]
sei=next(u for u in el[0] if ((u[0]>>1)&63)==39)
specs=[('p5','profile5.bin',5,0),('p81','profile8.bin',8,1),('p84','profile84.bin',8,4),('p7mel','mel_rpu.bin',7,6),('p7fel','fel_rpu.bin',7,6),('p7missing','fel_rpu.bin',7,6),('bad','profile5.bin',5,0),('p7broken','fel_rpu.bin',7,6),('p7missing-long','fel_rpu.bin',7,6)]
cc=shlex.split(subprocess.check_output(['pkg-config','--cflags','--libs','libavformat','libavcodec','libavutil'],text=True))
run('cc','-std=c11','-O2','-Wall','-Wextra','-Werror',here/'mux-dovi.c','-o',root/'mux-dovi',*cc)
for name,meta,profile,compat in specs:
 rp=units(data/meta);assert rp and rp[0][0]==0x19
 nals=[]
 for i in range(144 if name in ('p7broken','p7missing-long') else 36):
  j=i%36;nals.extend(bl[j])
  if profile==7:
   if name=='p7broken':ens=(el_cfg if j==0 else [])+[sei]
   elif name in ('p7missing','p7missing-long') and 12<=j<24:ens=[]
   else:ens=[u for u in el[j] if ((u[0]>>1)&63)!=35]
   nals.extend(b'\x7e\x01'+u for u in ens)
  payload=rp[i%len(rp)];nals.append(b'\x7c\x01'+(payload[:18] if name=='bad' else payload))
 (root/f'{name}.hevc').write_bytes(b''.join(sc+u for u in nals))
 run(root/'mux-dovi',f'{name}.hevc',f'{name}.mp4',profile,compat,*(['el.mp4'] if profile==7 else []))
if a.include_uhd:
 for typ,spec in [('bl','testsrc2=size=3840x2160:rate=24:duration=0.25'),('el','color=c=gray:size=1920x1080:rate=24:duration=0.25')]:
  run(x,'-hide_banner','-loglevel','error','-f','lavfi','-i',spec,'-frames:v','6','-vf','format=yuv420p10le','-an','-threads','1','-c:v','libx265','-preset','ultrafast','-x265-params','pools=1:frame-threads=1:wpp=0:keyint=6:min-keyint=6:scenecut=0:bframes=0:aud=1:repeat-headers=1:log-level=error','-colorspace','bt2020nc','-color_primaries','bt2020','-color_trc','smpte2084','-f','hevc','-y',f'cb1-{typ}.hevc')
 run(x,'-v','error','-framerate','24','-i','cb1-el.hevc','-c','copy','-y','cb1-el.mp4')
 full=groups(units(root/'cb1-bl.hevc'),6)
 residual=groups(units(root/'cb1-el.hevc'),6)
 for name,meta,profile,compat in [('cb1-p5','profile5.bin',5,0),('cb1-p7mel','mel_rpu.bin',7,6),('cb1-p7fel','fel_rpu.bin',7,6)]:
  rp=units(data/meta);assert rp and rp[0][0]==0x19
  nals=[]
  for i,base in enumerate(full):
   nals.extend(base)
   if profile==7: nals.extend(b'\x7e\x01'+u for u in residual[i] if ((u[0]>>1)&63)!=35)
   nals.append(b'\x7c\x01'+rp[i%len(rp)])
  (root/f'{name}.hevc').write_bytes(b''.join(sc+u for u in nals))
  run(root/'mux-dovi',f'{name}.hevc',f'{name}.mp4',profile,compat,*(['cb1-el.mp4'] if profile==7 else []))
  specs.append((name,meta,profile,compat))
 # A/B residual test: exactly the same coded BL and RPU, only EL pictures differ.
 run(x,'-hide_banner','-loglevel','error','-f','lavfi','-i','color=c=0x606060:size=1920x1080:rate=24:duration=0.25','-frames:v','6','-vf','format=yuv420p10le','-an','-threads','1','-c:v','libx265','-preset','ultrafast','-x265-params','pools=1:frame-threads=1:wpp=0:keyint=6:min-keyint=6:scenecut=0:bframes=0:aud=1:repeat-headers=1:log-level=error','-colorspace','bt2020nc','-color_primaries','bt2020','-color_trc','smpte2084','-f','hevc','-y','cb1-el-alt.hevc')
 run(x,'-v','error','-framerate','24','-i','cb1-el-alt.hevc','-c','copy','-y','cb1-el-alt.mp4')
 alt=groups(units(root/'cb1-el-alt.hevc'),6)
 rp=units(data/'fel_rpu.bin');nals=[]
 for i,base in enumerate(full):
  nals.extend(base)
  nals.extend(b'\x7e\x01'+u for u in alt[i] if ((u[0]>>1)&63)!=35)
  nals.append(b'\x7c\x01'+rp[i%len(rp)])
 (root/'cb1-p7fel-alt.hevc').write_bytes(b''.join(sc+u for u in nals))
 run(root/'mux-dovi','cb1-p7fel-alt.hevc','cb1-p7fel-alt.mp4',7,6,'cb1-el-alt.mp4')
 specs.append(('cb1-p7fel-alt','fel_rpu.bin',7,6))
(root/'fixture-provenance.json').write_text(json.dumps({'pictures':'generated testsrc2/gray; no music or audio','public_RPU_source':lock,'files':[a[0] for a in specs]},indent=2)+'\n')
