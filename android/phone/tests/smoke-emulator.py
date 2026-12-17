#!/usr/bin/env python3
"""Exercise the real launcher on a dedicated, already provisioned test AVD. No signing or installs."""
import re
import subprocess
import sys
import time
import xml.etree.ElementTree as ET

package = 'dev.hdr210.phone.preview.dual.g11m2ts'
component = package + '/dev.hdr210.phone.CinemaActivity'
if len(sys.argv) != 2 or not re.fullmatch(r'emulator-\d+', sys.argv[1]):
    sys.exit('Usage: smoke-emulator.py emulator-SERIAL  (empty test AVD, app installed)')
def adb(*args):
    return subprocess.check_output(['adb', '-s', sys.argv[1], *args], timeout=18).decode().strip()
def command(*args):
    return adb('shell', *args)
def require(flag, message):
    if not flag:
        raise RuntimeError(message)
require(command('getprop', 'ro.kernel.qemu') == '1', 'not an emulator')
require(command('getprop', 'sys.boot_completed') == '1', 'AVD not ready')
require('android.software.leanback' not in command('pm','list','features'), 'not a phone')
launcher = command('cmd','package','resolve-activity','--brief','-a','android.intent.action.MAIN',
                   '-c','android.intent.category.LAUNCHER','-p',package).splitlines()[-1]
require(launcher in (component, package+'/'+package+'.CinemaActivity'), 'install approved app first')
command('am','force-stop',package)
require('Status: ok' in command('am','start','-W','-a','android.intent.action.MAIN','-c',
    'android.intent.category.LAUNCHER','-n',launcher), 'launcher failed')

def tree():
    raw = adb('exec-out','uiautomator','dump','/dev/tty')
    require('<hierarchy' in raw, 'missing UI snapshot')
    data = ET.fromstring(raw[raw.index('<hierarchy'):raw.index('</hierarchy>')+12])
    return [node for node in data.iter('node') if node.get('package') == package]
def locate(label, timeout=12, contains=False):
    stop = time.monotonic()+timeout
    while True:
        rows = tree()
        for n in rows:
            if any(label in v if contains else label == v for v in (n.get('text',''),n.get('content-desc',''))):
                return n
        require(not any(n.get('text') == '无法播放' for n in rows), 'player reported an error')
        require(time.monotonic() < stop, f'UI control not found: {label}')
        time.sleep(.1)
def tap(label, contains=False):
    node = locate(label, contains=contains)
    x, y, x1, y1 = map(int, re.findall(r'-?\d+', node.get('bounds')))
    command('input','tap',str((x+x1)//2),str((y+y1)//2))

locate('打开影片，选择文件')
tap('播放实验室')
tap('双音轨与字幕', contains=True)
# Keep controls visible even on slow API 35 emulators.
locate('输入 SDR', contains=True)
command('input','keyevent','KEYCODE_MEDIA_PLAY_PAUSE')
locate('播放')
tap('音轨')
locate('声道', contains=True)
tap('中文', contains=True)
tap('字幕')
locate('加载外挂字幕')
tap('关闭字幕')
tap('+10 秒')
tap('更多')
tap('本次播放报告')
locate('首帧 有', contains=True)
locate('音轨 2', contains=True)
locate('字幕轨 1', contains=True)
locate('保存 JSON 报告')
tap('关闭')
tap('返回')
locate('打开影片，选择文件')
print('PASS launcher → lab → SDR first frame → pause → audio/subtitle controls → seek command → report → home')
print('Not checked: actual sound, HDR output, SAF persistence, physical devices, or external tools.')
