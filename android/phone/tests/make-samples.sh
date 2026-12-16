#!/usr/bin/env bash
# Offline synthetic fixtures. No source media, fonts, codecs or renderers bundled.
set -euo pipefail
out="${1:-$(dirname "$0")/../src/main/assets}"
mkdir -p "$out"
font="/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf"
# A time-varying playhead, 440/880 Hz tracks at low gain and 3 selectable text events.
ffmpeg -hide_banner -loglevel error -n \
    -f lavfi -i 'color=c=0x101D2C:s=640x360:r=24:d=16' \
    -f lavfi -i 'sine=frequency=440:sample_rate=48000:duration=16' \
    -f lavfi -i 'sine=frequency=880:sample_rate=48000:duration=16' \
    -f srt -i "$(dirname "$0")/demo.srt" \
    -map 0:v -map 1:a -map 2:a -map 3:s \
    -filter:v "drawbox=x=58:y=184:w=524:h=5:color=0x344862:t=fill,drawtext=fontfile=$font:text='A/V   01':fontsize=18:fontcolor=0x80E5D0:x=58:y=55,drawtext=fontfile=$font:text='STEREO TEST':fontsize=42:fontcolor=white:x=58:y=101,drawtext=fontfile=$font:text='I':fontsize=28:fontcolor=0x76E7D7:x=58+519*t/16:y=176,drawtext=fontfile=$font:text='440 Hz     /     880 Hz                             24 fps':fontsize=18:fontcolor=0xADBED8:x=58:y=221" \
    -filter:a 'volume=0.38,pan=stereo|c0=c0|c1=c0,afade=t=in:d=0.08,afade=t=out:st=15.85:d=0.15' \
    -c:v libx264 -pix_fmt yuv420p -threads:v 1 -crf 18 -g 24 \
    -color_primaries bt709 -colorspace bt709 -color_trc bt709 \
    -c:a aac -b:a 64k -metadata:s:a:0 language=eng -metadata:s:a:1 language=zho \
    -disposition:a:0 default -disposition:a:1 0 -c:s mov_text -metadata:s:s:0 language=zho \
    -disposition:s:0 default -movflags +faststart "$out/av-test.mp4"
# Neutral 10-bit legal-range luma steps. 64..508 codes, BT.2020, PQ. Not a calibration reference.
ffmpeg -hide_banner -loglevel error -n -f lavfi \
    -i "nullsrc=size=960x540:rate=24:duration=6,format=yuv420p10le,geq=lum='if(between(Y,60,480),64+floor(X/80)*40+if(between(Y,460,480)*lt(X,N*960/144),4,0),64)':cb=512:cr=512" \
    -an -c:v libx265 -threads:v 1 -preset ultrafast -pix_fmt yuv420p10le -crf 12 -tag:v hvc1 \
    -color_range tv -colorspace bt2020nc -color_trc smpte2084 -color_primaries bt2020 \
    -x265-params 'pools=none:frame-threads=1:log-level=error:keyint=24:repeat-headers=1:hdr10=1:master-display=G(13250,34500)B(7500,3000)R(34000,16000)WP(15635,16450)L(10000000,1)' \
    -movflags +faststart "$out/pq-test.mp4"
