"""Repackage an independently pinned Windows CPlayer with the Chinese UI profile."""
import hashlib
import json
import re
import shutil
import stat
from pathlib import Path, PurePosixPath
import zipfile

from package_mpv_hdr210 import MENU, menu_bindings
from standalone_profile import profile_signature, render_config

HERE = Path(__file__).resolve().parent
PROFILE_LOCKFILE = HERE / 'windows-portable-zh.profile.json'
NEEDED_ASSETS = {
    'scripts/hdr210.lua', 'hdr210/menu.json',
    'hdr210/remote/hdr210_profiles.lua', 'hdr210/remote/hdr210_remote.lua',
}
PRESERVE_BINARIES = ('mpv.exe', 'mpv.com', 'libmadvr.dll', 'libplacebo-420.dll')
ASSET_DROPS = {'portable_config/input.conf', 'portable_config/mpv.conf'}
UNSAFE_MOTION = re.compile(
    r'(?i)(?:^|[\s;])(?:set|add|cycle(?:-values)?|multiply)\s+'
    r'(?:video-sync(?:-[\w-]+)?|interpolation(?:-[\w-]+)?|tscale(?:-[\w-]+)?)\b')
EXTERNAL_ACTION = re.compile(r'(?i)(?:\s|;)(?:run|subprocess)\s|(?:https?|ytdl)://')
MESSAGE_TARGET = re.compile(r'(?i)\bscript-message-to\s+([^;\s]+)')
MESSAGE_GLOBAL = re.compile(r'(?i)\bscript-message\s+[^;\s]+')
SCRIPT_BINDING = re.compile(r'(?i)\bscript-binding\s+([^/;\s]+)/')
SCRIPT_OPTS_FILE = re.compile(r'^script-opts/hdr210(?:-[a-z0-9-]+)?\.json$')
# A passive geometry request on the custom menu's existing IPC bus. The normal
# menu bindings, rendering and actions are untouched; no option writes or UI
# action is done by this diagnostic. The acceptance runner uses the real
# title/row selection state so keyboard navigation never activates a guessed row.
MENU_DIAGNOSTIC = r"""

mp.register_script_message('standalone-menu-selection', function()
    local selected = visible and menu_at(selected_level)[selected_index] or nil
    mp.set_property_native('user-data/menu/standalone-selection', {
        visible = visible, level = selected_level,
        title = selected and selected.title or '',
        item_type = selected and selected.type or '',
    })
end)
"""


def digest_file(path):
    with path.open('rb') as f:
        return hashlib.file_digest(f, 'sha256').hexdigest()


def require(ok, message):
    if not ok:
        raise ValueError(message)


def member_name(name):
    parts = name.split('/')
    require(all(re.fullmatch(r'[A-Za-z0-9_+ .-]+', p) and p not in {'.', '..'}
                and p[-1] not in {'.', ' '} and not p.startswith('.') for p in parts),
            f'Unsafe package member: {name}')
    require(not any(re.fullmatch(r'(?i:con|nul|prn|aux|com[1-9]|lpt[1-9])', p.split('.')[0]) for p in parts),
            f'Unsafe device name: {name}')
    return name


def archived_members(z, stem):
    out = {}
    seen = set()
    for item in z.infolist():
        require(not item.is_dir() and not stat.S_ISLNK(item.external_attr >> 16),
                'Expected regular ZIP members only')
        require(item.filename.startswith(stem + '/'), 'Wrong ZIP root')
        name = member_name(item.filename[len(stem)+1:])
        require(name.casefold() not in seen, 'Duplicate ZIP member')
        seen.add(name.casefold())
        out[name] = item
    return out


def validate_artifact_lock(lock):
    def sha(value, size=64):
        return isinstance(value, str) and bool(re.fullmatch('[0-9a-f]{'+str(size)+'}', value))
    require(lock['schema'] == 1 and lock['backend'] == 'd3d11',
            'Unsupported pinned Windows artifact policy')
    require('/' not in member_name(lock['engine_archive']['root'])
            and '/' not in member_name(lock['output_stem'])
            and sha(lock['engine_archive']['sha256']), 'Unsafe or unavailable archive identity')
    require(set(lock['engine']) == {'mpv-src','hdr210-gpu'} and
            all(sha(x,40) for x in lock['engine'].values()) and sha(lock['application_source'],40),
            'Wrong source pin representation')
    require(set(lock['key_binaries']) == set(PRESERVE_BINARIES) and
            all(sha(x) for x in lock['key_binaries'].values()), 'Missing critical executable or DLL digest')
    require(isinstance(lock['clock_and_label_patches'],dict) and lock['clock_and_label_patches']
            and all(member_name(k) and '/' not in k and sha(v) for k,v in lock['clock_and_label_patches'].items()),
            'Missing auditable engine patch digest(s)')
    required = lock['dependencies']
    require(required['libplacebo']['dll'] == 'libplacebo-420.dll' and
            all(sha(required[n]['git_commit'],40) and re.fullmatch(r'[0-9]+(?:\.[0-9]+){2}', required[n]['version'])
                for n in ('libplacebo','ffmpeg')), 'Unexpected runtime dependency contract')
    return lock


def read_profile_lock(path=PROFILE_LOCKFILE):
    lock = json.loads(path.read_text(encoding='utf-8'))
    require(lock['schema'] == 1 and lock['text_normalization'] == 'LF', 'Unknown staged zh profile schema')
    return lock


def filter_legacy_bindings(text):
    """Keep local mpv functionality, not dangling/nonlocal legacy integrations."""
    retained = []
    for row in text.splitlines():
        line = row.lstrip()
        if not line or line.startswith('#'):
            retained.append(row)
            continue
        code, *tail = re.split(r'\s+#', row, maxsplit=1)
        if (UNSAFE_MOTION.search(code) or EXTERNAL_ACTION.search(code)
                or MESSAGE_GLOBAL.search(code)
                or any(n.lower() not in {'hdr210', 'menu', 'dialog'} for n in MESSAGE_TARGET.findall(code))
                or any(n.lower() not in {'console', 'select', 'stats', 'menu', 'modernz'}
                       for n in SCRIPT_BINDING.findall(code))):
            continue
        retained.append(row)
    def menu_path(row):
        if '#menu:' not in row:
            return ()
        text = row.split('#menu:', 1)[1].split('#', 1)[0]
        return tuple(token.strip() for token in text.split('>'))

    # Disabled integrations can leave divider-only submenus. Never advertise
    # an empty mpvnet/danmaku/other category after dropping its actions.
    actions = [menu_path(row) for row in retained]
    keep_prefixes = {p[:n] for p in actions if p and p[-1] != '-'
                     for n in range(1, len(p))}
    retained = [row for row,p in zip(retained, actions)
                if not (len(p) > 1 and p[-1] == '-' and p[:-1] not in keep_prefixes)]
    return menu_bindings('\n'.join(retained) + '\n')


def boolean_option(text, key, value):
    return re.search(r'(?mi)^\s*'+re.escape(key)+r'\s*=\s*'+re.escape(value)+r'\s*(?:#.*)?$', text) is not None


def profile_bytes(reference, pin):
    result = {}
    for name, checksum in pin['files'].items():
        member_name(name)
        file = reference.joinpath(*PurePosixPath(name).parts)
        require(file.is_file() and not file.is_symlink(), f'Missing safe reference asset: {name}')
        content = file.read_bytes()
        if file.suffix != '.ttf':
            content = content.replace(b'\r\n', b'\n')
        require(hashlib.sha256(content).hexdigest() == checksum, f'Unpinned reference asset: {name}')
        result[name] = content
    return result


def compose_profile(assets, platform='windows-d3d11'):
    output = dict(assets)
    output['mpv.conf'] = render_config(platform).encode('utf-8')
    output['input.conf'] = filter_legacy_bindings(output['input.conf'].decode('utf-8-sig')).encode('utf-8')
    # ModernZ's old status action targeted the omitted danmaku extension.
    cfg = output['script-opts/modernz.conf'].decode('utf-8-sig')
    require(boolean_option(cfg, 'language', 'zh'), 'Unpinned zh ModernZ option')
    cfg, n = re.subn(r'(?m)^info_mbtn_right_command=.*$', 'info_mbtn_right_command=script-message-to hdr210 menu compare', cfg)
    require(n == 1, 'Check ModernZ status menu command')
    output['script-opts/modernz.conf'] = cfg.encode('utf-8')
    output['scripts/menu/menu.lua'] += MENU_DIAGNOSTIC.encode('utf-8')
    return output


def install_profile_assets(reference, out, platform, profile):
    config = out/'portable_config'
    for name, content in compose_profile(profile_bytes(reference/'portable_config', profile),
                                         platform).items():
        p = config.joinpath(*PurePosixPath(name).parts)
        p.parent.mkdir(parents=True, exist_ok=True)
        with p.open('xb') as f:
            f.write(content)


def extract_pinned_r2(archive, root, lock):
    require(digest_file(archive) == lock['engine_archive']['sha256'], 'Windows R2 engine archive SHA mismatch')
    with zipfile.ZipFile(archive) as z:
        items = archived_members(z, lock['engine_archive']['root'])
        prior = json.loads(z.read(items['BUILD-INFO.json']))
        require(prior['engine'] == lock['engine']
                and prior['package_revision'] == lock['application_source']
                and prior['source_patches'] == lock['clock_and_label_patches']
                and prior['dependency_pins'] == lock['dependencies'],
                'Windows R2 contained provenance mismatch')
        require(set(prior['files']) == items.keys() - {'BUILD-INFO.json'}, 'Source archive inventory mismatch')
        for name in sorted(items):
            if name in ASSET_DROPS:
                continue
            if name.startswith('portable_config/'):
                leaf = name.removeprefix('portable_config/')
                if leaf not in NEEDED_ASSETS and not SCRIPT_OPTS_FILE.fullmatch(leaf):
                    continue
            out = root.joinpath(*PurePosixPath(name).parts)
            out.parent.mkdir(parents=True, exist_ok=True)
            with z.open(items[name]) as src, out.open('xb') as dst:
                shutil.copyfileobj(src, dst)
            if name in prior['files']:
                require(digest_file(out) == prior['files'][name], f'Locked runtime mismatch: {name}')
        for name in PRESERVE_BINARIES:
            require(digest_file(root / name) == lock['key_binaries'][name], f'Wrong retained binary: {name}')
    return prior


def inventory(root):
    return {p.relative_to(root).as_posix(): digest_file(p)
            for p in sorted(root.rglob('*')) if p.is_file()}


def check_contract(root, pin, platform='windows-d3d11'):
    config = root / 'portable_config'
    expected = (NEEDED_ASSETS | set(pin['files']) | {'mpv.conf'} |
                {'script-opts/hdr210.json', 'script-opts/hdr210-projector-sdr.json',
                 'script-opts/hdr210-tv-hdr.json', 'script-opts/hdr210-tv-hdr-p3-d65.json',
                 'script-opts/hdr210-tv-hdr-bt2020.json'})
    actual = set(inventory(config))
    require(actual == expected, f'Invalid profile inventory; missing={sorted(expected-actual)}, extra={sorted(actual-expected)}')
    require((config/'mpv.conf').read_bytes() == render_config(platform).encode('utf-8'),
            'Final Windows mpv.conf does not match the canonical profile')
    modernz = (config/'script-opts/modernz.conf').read_text(encoding='utf-8')
    locale = json.loads((config/'script-opts/modernz-locale.json').read_text(encoding='utf-8'))
    require(boolean_option(modernz, 'language', 'zh') and locale.get('zh'), 'Missing ModernZ Chinese profile')
    bindings = (config/'input.conf').read_text(encoding='utf-8')
    expected_hdr = [ln.strip() for ln in MENU.splitlines() if '#menu:' in ln]
    actual_hdr = [ln.strip() for ln in bindings.splitlines() if '#menu: madVR HDR210 >' in ln]
    require(len(expected_hdr) == 14 and expected_hdr == actual_hdr and len(set(actual_hdr)) == 14,
            'Missing, duplicate or reordered madVR HDR210 menu')
    require(bindings.split() == filter_legacy_bindings(bindings).split(), 'Unshipped or unsafe legacy input action')
    require('user-data/menu/standalone-selection' in
            (config/'scripts/menu/menu.lua').read_text(encoding='utf-8'), 'Menu diagnostics unavailable')
    for n in NEEDED_ASSETS:
        require((config / n).stat().st_size > 0, f'Missing HDR210 asset: {n}')


def write_archive(stage, target, stem):
    with zipfile.ZipFile(target, 'x', zipfile.ZIP_DEFLATED, compresslevel=6) as z:
        for file in sorted(stage.rglob('*')):
            if file.is_file():
                n = member_name(file.relative_to(stage).as_posix())
                # Stable metadata, independent of checkout timestamps.
                member = zipfile.ZipInfo(f'{stem}/{n}')
                member.create_system = 0
                member.compress_type = zipfile.ZIP_DEFLATED
                with file.open('rb') as f, z.open(member, 'w') as out:
                    shutil.copyfileobj(f, out)


def verify_archive(archive, dest, lock, profile):
    dest.mkdir()
    with zipfile.ZipFile(archive) as z:
        members = archived_members(z, lock['output_stem'])
        meta = json.loads(z.read(members['PACKAGE-MANIFEST.json']))
        require(meta['profile_source'] == profile['source'] and
                meta['engine_archive_sha256'] == lock['engine_archive']['sha256'] and
                meta['engine'] == lock['engine'] and meta['deps'] == lock['dependencies'] and
                meta['standalone_profile'] == profile_signature('windows-d3d11'),
                'Wrong candidate provenance')
        require(set(meta['files']) == members.keys() - {'PACKAGE-MANIFEST.json'}, 'Candidate inventory mismatch')
        for n,item in members.items():
            out=dest.joinpath(*PurePosixPath(n).parts)
            out.parent.mkdir(parents=True, exist_ok=True)
            with z.open(item) as f, out.open('xb') as target:
                shutil.copyfileobj(f,target)
            if n in meta['files']:
                require(digest_file(out) == meta['files'][n], f'Candidate unpack digest mismatch: {n}')
    check_contract(dest, profile)
    for n in PRESERVE_BINARIES:
        require(digest_file(dest/n) == lock['key_binaries'][n], f'Changed candidate binary: {n}')


def build_candidate(input_archive, run, clips, *, smoke, lockfile):
    """Publish only to this new local output directory after ZIP acceptance."""
    lock = validate_artifact_lock(json.loads(lockfile.read_text(encoding='utf-8')))
    profile = read_profile_lock()
    run.mkdir(parents=True)
    stage = run/'portable-staging'
    qa = run/'_final_zip_qa'
    stage.mkdir()
    extract_pinned_r2(input_archive.resolve(strict=True), stage, lock)
    install_profile_assets(HERE/'reference', stage, 'windows-d3d11', profile)
    check_contract(stage, profile)
    meta = {'schema':1, 'product':'Windows R2 mpv HDR210 zh standalone',
            'engine_archive_sha256':lock['engine_archive']['sha256'], 'engine':lock['engine'],
            'application_source':lock['application_source'], 'engine_patches':lock['clock_and_label_patches'],
            'deps':lock['dependencies'], 'profile_source':profile['source'],
            'standalone_profile':profile_signature('windows-d3d11'),
            'artifact_policy_sha256':digest_file(lockfile), 'profile_policy_sha256':digest_file(PROFILE_LOCKFILE), 'files':inventory(stage)}
    (stage/'PACKAGE-MANIFEST.json').write_text(json.dumps(meta, ensure_ascii=False,sort_keys=True,indent=2)+'\n',
                                                encoding='utf-8')
    pending=run/(lock['output_stem']+'.unchecked')
    final=run/(lock['output_stem']+'.zip')
    write_archive(stage,pending,lock['output_stem'])
    verify_archive(pending,qa,lock,profile)
    smoke(qa,clips,run)
    require(not final.exists(), 'Refusing to replace a candidate ZIP')
    final.hardlink_to(pending)
    (run/(final.name+'.sha256')).write_text(f'{digest_file(final)}  {final.name}\n', encoding='ascii')
    pending.unlink()
    return final
