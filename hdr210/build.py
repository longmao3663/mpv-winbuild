"""Build and verify one Windows x64 HDR210 portable package."""
import argparse
from datetime import datetime, timezone
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys

from package_mpv_hdr210 import package
from restore_dependencies import RELEASE, prepare_civetweb, restore
from prepare import HERE, LOCK, dependencies, digest, git, sdk_root, sources

ROOT = HERE.parent


def regression_tests(analysis, run, execute):
    # MotionResources loads these two test-only DLLs using MADVR_HDR_BUILD_DIR.
    tests = run / 'motion-tests'
    tests.mkdir()
    graph = analysis / 'windows/hdr210_motion_graph'
    for name in ('hdr210_texture_pool', 'hdr210_feedback_state'):
        execute(['gcc', '-std=c99', '-O2', '-Wall', '-Wextra', '-Werror', '-shared',
                 graph / f'{name}.c', '-o', tests / f'{name}.dll'])
    env = dict(os.environ, MADVR_HDR_BUILD_DIR=str(tests))
    unittest = [sys.executable, '-B', '-m', 'unittest', 'discover', '-s']
    execute([*unittest, 'windows/hdr210_output_tests'], env=env, cwd=analysis)
    execute([*unittest, 'windows', '-p', 'test_hdr210_motion_resources.py'],
            env=env, cwd=analysis)


def compile_player(repos, run, cache, vulkan, execute):
    deps = dependencies(cache, run, vulkan, execute)
    build = run / 'gpu-build'
    sdk = run / 'sdk'
    mpv = repos['mpv-src']
    switches = ['-DHDR210_ENABLE_D3D11=ON', f'-DHDR210_ENABLE_VULKAN={"ON" if vulkan else "OFF"}']
    if vulkan:
        switches.extend([f'-DHDR210_DXC_EXECUTABLE={run / "dxc/bin/x64/dxc.exe"}',
                         f'-DHDR210_VULKAN_INCLUDE_DIR={run / "ucrt64/include"}'])
    execute(['cmake', '-S', repos['hdr210-gpu'], '-B', build, '-G', 'Ninja',
             '-DCMAKE_BUILD_TYPE=Release', f'-DLIBPLACEBO_SDK={deps}',
             f'-DCMAKE_INSTALL_PREFIX={sdk}', *switches])
    # Keep DXC probe and shader intermediates on the same volume as the build.
    shader_temp = run / 'shader-temp'
    shader_temp.mkdir()
    shader_env = dict(os.environ, TMP=str(shader_temp), TEMP=str(shader_temp), TMPDIR=str(shader_temp),
                      PYTHONDONTWRITEBYTECODE='1')
    execute(['cmake', '--build', build], env=shader_env)
    execute(['cmake', '--install', build])
    test_env = shader_env.copy()
    test_env['PATH'] = str(deps / 'bin') + os.pathsep + test_env['PATH']
    execute(['ctest', '--test-dir', build, '--no-tests=error', '--output-on-failure'], env=test_env)

    env = dict(os.environ, PKG_CONFIG=str(deps / 'bin/pkgconf.exe'),
               PKG_CONFIG_LIBDIR=str(deps / 'lib/pkgconfig'), PKG_CONFIG_PATH=str(run / 'lua'))
    civet = mpv / 'subprojects/cinema-civetweb'
    if f"revision = {LOCK['civetweb']}" not in civet.with_suffix('.wrap').read_text(encoding='utf-8'):
        raise RuntimeError('Unexpected CivetWeb revision in mpv wrap')
    prepare_civetweb(cache, mpv)
    if not (civet / 'meson.build').exists():
        execute(['meson', 'subprojects', 'download', '--sourcedir', mpv, 'cinema-civetweb'], env=env)
    if (civet / '.git').exists() and git(civet, 'rev-parse', 'HEAD') != LOCK['civetweb']:
        raise RuntimeError('Unexpected local CivetWeb revision')
    execute(['meson', 'setup', run / 'mpv-build', mpv, '--native-file', run / 'native.ini',
             '--wrap-mode=nodownload', '-Dbuildtype=release', '-Dlibmpv=false',
             '-Dvulkan=' + ('enabled' if vulkan else 'disabled'), '-Dlua=lua52',
             '-Dhdr210=enabled', f'-Dhdr210-sdk={sdk}'], env=env)
    execute(['ninja', '-C', run / 'mpv-build', 'mpv.exe', 'mpv.com'], env=env)
    return deps, env


def reference(repos, run):
    if 'mpv.config' not in repos:
        return HERE / 'reference'
    # Reproduce the locked build.js modernz_zh overlay without building the other eight ZIPs.
    repo = repos['mpv.config']
    src = repo / 'src'
    dest = run / 'reference/portable_config'
    shutil.copytree(src / 'common', dest)
    shutil.copytree(src / 'modernz', dest, dirs_exist_ok=True)
    shutil.copy2(src / 'input.conf', dest / 'input.conf')
    recipe = (repo / 'build.js').read_text(encoding='utf-8')
    language = re.search(r'suffix:\s*"zh",\s*file:\s*"input.conf",\s*mpvConf:\s*\x60([^\x60]+)\x60', recipe)
    if not language:
        raise RuntimeError('Check the modernz_zh configuration recipe')
    (dest / 'mpv.conf').write_text(language[1] + '\n' + (src / 'mpv.conf').read_text(encoding='utf-8'),
                                   encoding='utf-8')
    return dest.parent


def verify_portable(run, backend, clips, execute):
    portable = run / 'portable'
    config = portable / 'portable_config'
    menu = json.loads((config / 'hdr210/menu.json').read_text(encoding='utf-8'))
    bindings = (config / 'input.conf').read_text(encoding='utf-8')
    if bindings.count('script-message-to hdr210 menu smooth_motion #menu:') != 1:
        raise RuntimeError('Missing or duplicate HDR210 menu')
    for profile in menu['builtin_profiles']:
        suffix = '' if profile['id'] == 'default' else '-' + profile['id']
        json.loads((config / f'script-opts/hdr210{suffix}.json').read_text(encoding='utf-8'))
    env = {k: v for k, v in os.environ.items() if not k.startswith(('MPV_HDR210_', 'MPV_D3D11_'))}
    env['PATH'] = os.environ['SystemRoot'] + r'\System32;' + os.environ['SystemRoot']
    execute([portable / 'mpv.com', '--no-config', '--version'], env=env, cwd=run, timeout=30)
    for label, clip in clips.items():
        if not clip:
            continue
        isolated = run / f'{label}-config'
        shutil.copytree(config, isolated)
        log = run / f'{label}.log'
        args = [portable / 'mpv.com', f'--config-dir={isolated}', '--autocreate-playlist=no',
                '--idle=no', '--keep-open=no', '--no-resume-playback', '--no-save-position-on-quit',
                '--no-audio', '--frames=120', f'--log-file={log}']
        if label == 'hdr-copy':
            args.append('--d3d11va-zero-copy=no')
        execute([*args, clip], env=env, cwd=run, timeout=120)
        content = log.read_text(encoding='utf-8', errors='replace')
        decoder = 'd3d11va' if backend == 'd3d11' else 'vulkan'
        if (f'Using hardware decoding ({decoder})' not in content
                or not re.search(r'VO: \[gpu-next\] \d+x\d+ ' + backend + r'\[', content)
                or ('[madvr-hdr210] native-gpu frame=' in content) != label.startswith('hdr')
                or 'Exiting... (End of file)' not in content):
            raise RuntimeError(f'Unexpected playback path in {log}')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--backend', choices=['d3d11', 'vulkan'], default='d3d11')
    parser.add_argument('--config', choices=['staged', 'modernz-zh'], default='staged')
    parser.add_argument('--fetch', action='store_true')
    parser.add_argument('--restoredeps', action='store_true')
    parser.add_argument('--restoreonly', action='store_true')
    parser.add_argument('--dependencyarchive', type=Path)
    parser.add_argument('--r2standalonearchive', type=Path,
                        help='verified Windows R2 CPlayer ZIP, repack as ModernZ zh only')
    parser.add_argument('--r2standalonelock', type=Path,
                        help='externally supplied audited Windows artifact identity lock')
    parser.add_argument('--withsdk', action='store_true',
                        help='build private portable player and app SDK from engine-master.lock.json')
    parser.add_argument('--flylabelpatch', type=Path,
                        help='optional pinned FlyNarwhal D3D11 consumer patch for the app SDK only')
    for opt in ('sourceroot', 'buildroot', 'cache', 'hdrclip', 'sdrclip', 'repackagefrom'):
        parser.add_argument('--' + opt, type=Path)
    args = parser.parse_args()
    if sys.version_info < (3, 14):
        parser.error('Python 3.14 or newer is required for .tar.zst archives')
    if args.r2standalonelock and not args.r2standalonearchive:
        parser.error('--r2standalonelock requires --r2standalonearchive')
    if args.r2standalonearchive:
        if args.backend != 'd3d11' or args.config != 'staged' or any((
            args.fetch, args.sourceroot, args.cache, args.restoreonly, args.restoredeps,
            args.dependencyarchive, args.withsdk, args.flylabelpatch, args.repackagefrom,
        )):
            parser.error('--r2standalonearchive is a locked offline D3D11 workflow with the staged zh profile')
        if not (args.r2standalonelock and args.buildroot and args.hdrclip and args.sdrclip):
            parser.error('--r2standalonearchive requires --r2standalonelock, --buildroot, --hdrclip and --sdrclip')
        from windows_portable_profile import build_candidate
        from windows_portable_smoke import runtime_report
        try:
            ready = build_candidate(args.r2standalonearchive, args.buildroot.resolve(),
                        {'hdr': args.hdrclip.resolve(strict=True), 'sdr': args.sdrclip.resolve(strict=True)},
                        smoke=runtime_report, lockfile=args.r2standalonelock.resolve(strict=True))
        except (ValueError, RuntimeError, OSError) as e:
            parser.error(str(e))
        print('Verified extracted Windows R2 standalone:', ready)
        return
    if args.flylabelpatch and (not args.withsdk or args.backend != 'd3d11'):
        parser.error('--flylabelpatch requires --withsdk --backend d3d11')
    if args.withsdk and (args.repackagefrom or args.restoreonly):
        parser.error('--withsdk requires a fresh build, not --repackagefrom/--restoreonly')
    fly_patch = args.flylabelpatch.resolve(strict=True) if args.flylabelpatch else None
    if args.withsdk:
        from dual_artifacts import MASTER
        from windows_app_sdk import build_app_sdk
        LOCK['repositories'].update(MASTER['repositories'])
    cache = (args.cache or ROOT / '.cache/hdr210').resolve()
    if args.restoredeps or args.restoreonly or args.dependencyarchive:
        restore(cache, args.dependencyarchive)
        if args.restoreonly:
            return
    stamp = datetime.now(timezone.utc).strftime('%Y%m%d-%H%M%S-%f')
    run = (args.buildroot or ROOT / 'out' / f'{args.backend}-{stamp}').resolve()
    source_root = (args.sourceroot or (cache / 'sources' if args.fetch else ROOT.parent)).resolve()
    clips = {name: clip.resolve(strict=True) if clip else None
             for name, clip in [('hdr', args.hdrclip), ('sdr', args.sdrclip)]}
    if args.backend == 'd3d11' and args.hdrclip:
        clips['hdr-copy'] = clips['hdr']
    run.mkdir(parents=True)
    print('Output:', run, flush=True)
    log = run / 'build.log'

    def execute(command, **kwargs):
        line = subprocess.list2cmdline(command)
        print(line[:140], flush=True)
        with log.open('ab') as stream:
            stream.write(('\n> ' + line + '\n').encode('utf-8'))
            stream.flush()
            result = subprocess.run(command, stdout=stream, stderr=subprocess.STDOUT, **kwargs)
        if result.returncode:
            tail = log.read_text(encoding='utf-8', errors='replace').splitlines()[-20:]
            print('\n'.join(row[:400] for row in tail))
            result.check_returncode()

    repos = sources(source_root, args.fetch, args.config == 'modernz-zh', cache / 'mpv.config')
    analysis = repos['madvr-analysis']
    regression_tests(analysis, run, execute)
    inputs = {name: LOCK['repositories'][name] for name in repos}
    binaries = run
    app_sdk = None
    if args.repackagefrom:
        binaries = args.repackagefrom.resolve(strict=True)
        previous = json.loads((binaries / 'manifest.json').read_text(encoding='utf-8'))
        if (previous['packages'] != digest(HERE / 'packages.json')
                or previous['backend'] != args.backend
                or any(previous['sources'][name] != inputs[name] for name in ('mpv-src', 'hdr210-gpu'))):
            raise RuntimeError('Selected binaries do not match target backend or sources')
        for path, sha in previous['build_inputs'].items():
            if digest(binaries / path) != sha:
                raise RuntimeError(f'Changed build input: {path}')
    else:
        deps, env = compile_player(repos, run, cache, args.backend == 'vulkan', execute)
        if args.withsdk:
            app_sdk = build_app_sdk(repos['mpv-src'], run, run / 'sdk', deps, env,
                                    args.backend, fly_patch, execute)

    print('Packaging', args.backend, args.config, flush=True)
    package(reference(repos, run), binaries / 'mpv-build', sdk_root(cache) / 'bin',
            run / 'portable', repos['mpv-src'], binaries / 'sdk', args.backend)
    verify_portable(run, args.backend, clips, execute)
    portable = run / 'portable'
    hashes = {p.relative_to(portable).as_posix(): digest(p)
              for p in sorted(portable.rglob('*')) if p.is_file()}
    tools = {'python': sys.version.split()[0]}
    for tool in ['gcc', 'cmake', 'ninja', 'meson', 'objdump']:
        tools[tool] = subprocess.check_output([tool, '--version'], text=True).splitlines()[0]
    if args.repackagefrom:
        tools = previous['tools']
    builder_files = {p.relative_to(HERE).as_posix(): digest(p) for p in sorted(HERE.rglob('*'))
                     if p.is_file() and '__pycache__' not in p.parts}
    manifest = dict(builder_files=builder_files, backend=args.backend, config=args.config, sources=inputs, tools=tools,
                    builder=git(ROOT, 'rev-parse', 'HEAD'), lock=digest(HERE / 'sources.lock.json'),
                    packages=digest(HERE / 'packages.json'), files=hashes,
                    playback=[label for label, clip in clips.items() if clip],
                    build_inputs={name: digest(binaries / name) for name in
                                  ('mpv-build/mpv.exe', 'mpv-build/mpv.com', 'sdk/bin/libmadvr.dll')})
    if app_sdk is not None:
        from dual_artifacts import LOCKFILE
        manifest['app_sdk'] = app_sdk
        manifest['engine_master_lock'] = digest(LOCKFILE)
    if args.restoredeps or args.dependencyarchive:
        manifest['dependency_archive'] = RELEASE
    if args.repackagefrom:
        manifest['repackaged_from'] = digest(binaries / 'manifest.json')
    archive = Path(shutil.make_archive(str(run / f'hdr210-{args.backend}'), 'zip', portable))
    manifest['archive'] = {archive.name: digest(archive)}
    (run / 'manifest.json').write_text(json.dumps(manifest, ensure_ascii=False, indent=2) + '\n',
                                       encoding='utf-8')
    print('Verified:', archive)


if __name__ == '__main__':
    main()
