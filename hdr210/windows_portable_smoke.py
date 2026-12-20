"""Exercise the exact extracted Windows ZIP, no --script/--config-dir overrides."""
from contextlib import contextmanager
import itertools
import json
import os
from pathlib import Path
import re
import subprocess
import threading
import time
import uuid


def require(condition, message):
    if not condition:
        raise RuntimeError(message)


def wait_for(getter, good, message, timeout=12):
    end = time.monotonic() + timeout
    while time.monotonic() < end:
        x = getter()
        if good(x):
            return x
        time.sleep(0.12)
    raise RuntimeError(message)


@contextmanager
def player(portable, clip, evidence, tag):
    require(os.name == 'nt', 'Standalone native IPC gate requires Windows x64')
    pipe = r'\\.\pipe\hdr210-portable-qa-' + uuid.uuid4().hex
    runtime_log = evidence/f'{tag}.log'
    temp = evidence/f'{tag}-profile'
    temp.mkdir()
    env = {k:v for k,v in os.environ.items() if not k.startswith(('MPV_', 'LIBPLACEBO_'))}
    win = Path(os.environ.get('SystemRoot') or os.environ['SYSTEMROOT'])
    env.update(PATH=os.pathsep.join((str(win/'System32'), str(win))),
               APPDATA=str(temp), LOCALAPPDATA=str(temp), TEMP=str(temp), TMP=str(temp))
    exe = portable/'mpv.exe'
    args = [str(exe), f'--input-ipc-server={pipe}', f'--log-file={runtime_log}',
            '--msg-level=all=v', '--mute=yes', '--focus-on=never',
            '--autocreate-playlist=no', '--no-save-position-on-quit',
            '--no-resume-playback', '--loop-file=inf', '--geometry=900x530', str(clip)]
    assert not any(s.startswith(('--script', '--config-dir')) for s in args)
    console = (evidence/f"{tag}-console.log").open("wb")
    proc = subprocess.Popen(args, cwd=portable, env=env, stdout=console, stderr=subprocess.STDOUT)
    def deadline():
        if proc.poll() is None:
            proc.terminate()
    watchdog = threading.Timer(120, deadline)
    watchdog.start()
    seq=itertools.count(1)
    channel=None

    def connect():
        require(proc.poll() is None, f'{tag}: Windows mpv ended early')
        try:
            return open(pipe, 'r+b', buffering=0)
        except FileNotFoundError:
            return None
    try:
        channel = wait_for(connect, bool, f'{tag}: mpv IPC absent; see console and native logs',timeout=55)
        def send(*values, allow_error=False):
            request_id=next(seq)
            channel.write((json.dumps(dict(command=list(values), request_id=request_id))+'\n').encode())
            while True:
                line=channel.readline()
                require(line, f'{tag}: mpv IPC closed during {values[0]}')
                try:
                    row=json.loads(line)
                except ValueError:
                    continue
                if request_id == row.get('request_id'):
                    if not allow_error:
                        require(row.get('error')=='success', f'{tag}: mpv rejected {values} ({row})')
                    return row.get('data')

        def get(name):
            return send('get_property', name, allow_error=True)

        yield send, get, runtime_log
        send('quit')
        require(proc.wait(timeout=12)==0, f'{tag}: player exited nonzero')
    finally:
        watchdog.cancel()
        if channel:
            channel.close()
        if proc.poll() is None:
            proc.terminate()
            proc.wait(timeout=12)
        console.close()


def seek_and_confirm(send,get):
    send('set_property','pause',True)
    send('seek',2.0,'absolute','exact')
    pts=wait_for(lambda:get('time-pos'),
                 lambda x:isinstance(x,(int,float)) and 1.8 <= x <= 2.3,
                 'Seek readback did not reach expected same-clip time')
    require(get('pause') is True, 'Seek did not preserve pause')
    return pts


def selection(send,get):
    send('script-message-to','menu','standalone-menu-selection')
    time.sleep(0.10)
    return get('user-data/menu/standalone-selection') or {}


def owned_menu_active(get):
    return any(x.get('owner')=='menu' and 'menu-right-click' in x.get('cmd','')
               for x in get('input-bindings') or [])


def tree(items):
    if isinstance(items,list):
        for item in items:
            yield item
            yield from tree(item.get('submenu'))


def runtime_report(root, clips, run):
    report={}
    for tag in ('sdr','hdr'):
        with player(root, clips[tag],run,tag) as (send,get,log):
            assert wait_for(lambda:get('vo-configured'), bool, f'{tag}: no real video output') is True
            initial=wait_for(lambda:get('time-pos'),
                             lambda x:isinstance(x,(int,float)) and x>.30, f'{tag}: PTS not advancing')
            mode=wait_for(lambda:get('hdr210-output/view-mode'),
                          lambda v: v==('native' if tag=='sdr' else 'hdr210'), f'{tag}: wrong renderer')
            require(get('current-vo')=='gpu-next' and get('hwdec-current')=='d3d11va',
                    f'{tag}: not the packaged D3D11VA path')
            require(get('options/osc') is False and get('options/load-context-menu') is True,
                    f'{tag}: final ZIP did not load the Chinese standalone startup config')
            effective = {key:get('options/'+key) for key in (
                'd3d11va-zero-copy', 'target-colorspace-hint', 'tone-mapping',
                'audio-file-auto', 'sub-auto', 'blend-subtitles', 'volume', 'volume-max')}
            expected = {'d3d11va-zero-copy':True, 'target-colorspace-hint':True,
                        'tone-mapping':'spline', 'audio-file-auto':'fuzzy', 'sub-auto':'fuzzy',
                        'blend-subtitles':True, 'volume':70, 'volume-max':120}
            require(effective == expected, f'{tag}: wrong packaged Windows playback defaults: {effective}')
            report[tag]={'initial_pts':initial, 'initial_mode':mode, 'seek_pts':seek_and_confirm(send,get),
                         'effective_defaults':effective}
            if tag!='hdr':
                continue
            items = wait_for(lambda:get('user-data/menu/items'), bool, 'Final ZIP generated no custom menu tree')
            hdr = next((x for x in items if x.get('title')=='madVR HDR210'), {})
            leaves = [x for x in tree(hdr.get('submenu')) if x.get('cmd')]
            require(len(leaves)==14 and len({x['title'] for x in leaves})==14,
                    'Runtime right-click tree omits 14 distinct madVR HDR210 entries')
            report['hdr']['runtime_menu_items']=len(list(tree(items)))
            report['hdr']['runtime_hdr210_items']=len(leaves)
            # Move the pointer to a clean anchor, then use mpv's ordinary right-click
            # handler followed by the same keyboard events a person can use.
            send('mouse',40,35)
            send('keypress','MBTN_RIGHT')
            wait_for(lambda:owned_menu_active(get),bool,'Actual right-click overlay was not opened')
            send('mouse',870,495)
            checked=selection(send,get)
            path=[checked]
            for _ in range(len(items)+4):
                if checked.get('title')=='madVR HDR210' and checked.get('level')==1:
                    break
                send('keypress','DOWN')
                checked=selection(send,get)
                path.append(checked)
            require(checked.get('visible') and checked.get('title')=='madVR HDR210'
                    and checked.get('level')==1,
                    f'Cannot arrive at genuine HDR210 top-level item: {path}')
            send('keypress','RIGHT')
            leaf=selection(send,get)
            require(leaf.get('visible') and leaf.get('level')==2
                    and str(leaf.get('title','')).startswith('动态映射模式选择'),
                    f'Actual map mode menu row not selected: {leaf}')
            tag_before=get('user-data/hdr210/mapping_mode')
            require(tag_before=='madvr', 'Expected factory madVR single mode')
            send('keypress','ENTER')
            # Wait for the real submenu command to arrive, not a direct setter.
            wait_for(lambda:log.read_text(encoding='utf-8',errors='replace'),
                     lambda s: re.search(r'Run command: script-message-to,.*target="hdr210".*args="mapping-mode"',s),
                     'Chinese right-click action did not invoke hdr210 mapping-mode')
            time.sleep(.25)
            # The locked R2 modal choices order is madvr, mpv, split. Move from
            # the confirmed factory madvr selected index to split and accept.
            send('keypress','DOWN');time.sleep(.16)
            send('keypress','DOWN');time.sleep(.16)
            send('keypress','ENTER')
            require(wait_for(lambda:get('user-data/hdr210/mapping_mode'), lambda v:v=='split',
                             'Selecting Split through the actual menu did not persist its mapping option') == 'split',
                    'Split option missing')
            send('set_property','pause',False)
            mode=wait_for(lambda:get('hdr210-output/view-mode'), lambda v:v=='split',
                         'Actual menu option did not transition renderer to split')
            report['hdr'].update(selected_menu=leaf['title'], mapping_before=tag_before,
                                 mapping_after=get('user-data/hdr210/mapping_mode'), split_readback=mode)
        content=log.read_text(encoding='utf-8',errors='replace')
        require('portable_config/mpv.conf' in content.replace('\\','/'),
                f'{tag}: packaged portable_config location not observed')
        require('Menu plugin loaded' in content and '[modernz]' in content and 'modernz-locale.json' in content,
                f'{tag}: menu and ModernZ zh assets were not loaded')
        if tag=='hdr':
            require('[madvr-hdr210] native-gpu frame=' in content, 'HDR210 path had no native graph work')
        report[tag]['exit']=0
    (run/'windows-portable-runtime.json').write_text(json.dumps(report,ensure_ascii=False,indent=2)+'\n',
                                                    encoding='utf-8')
    print('Final extracted ZIP Windows runtime gate passed.',flush=True)
