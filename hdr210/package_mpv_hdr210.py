"""Assemble the HDR210 player with the configuration of a reference Windows release."""

import argparse
import json
import os
from pathlib import Path
import re
import shutil
import subprocess

from hdr210_mpc_profile import FIELDS, ICTCP_FIELDS, LUMA_DOWNSCALERS, read_profile


ROOT = Path(__file__).resolve().parent

MENU = '''
# HDR210 controls
_ script-message-to hdr210 mapping-mode #menu: madVR HDR210 > 动态映射模式选择 / Mapping mode
_ script-message-to hdr210 menu compare #menu: madVR HDR210 > 预设配置与播放状态 / Preset configuration and playback status
_ script-message-to hdr210 menu properties #menu: madVR HDR210 > 设备 / Devices > 设备属性 / properties
_ script-message-to hdr210 menu calibration #menu: madVR HDR210 > 设备 / Devices > 色彩校准 / calibration
_ script-message-to hdr210 menu gamma #menu: madVR HDR210 > 设备 / Devices > 颜色与 Gamma / color & gamma
_ script-message-to hdr210 menu hdr #menu: madVR HDR210 > HDR配置 / HDR configuration > 基础 / Basic
_ script-message-to hdr210 menu hdr_brightness #menu: madVR HDR210 > HDR配置 / HDR configuration > 动态亮度 / Dynamic
_ script-message-to hdr210 menu hdr_highlights #menu: madVR HDR210 > HDR配置 / HDR configuration > 高光 / Highlights
_ script-message-to hdr210 menu hdr_temporal #menu: madVR HDR210 > HDR配置 / HDR configuration > 场景 / 时域 / Scene / temporal
_ script-message-to hdr210 menu down #menu: madVR HDR210 > 缩放算法 / Scaling algorithms > 图像下采样 / image downscaling
_ script-message-to hdr210 menu smooth_motion #menu: madVR HDR210 > 渲染 / Rendering > 平滑运动 / smooth motion
_ script-message-to hdr210 menu dither #menu: madVR HDR210 > 渲染 / Rendering > 抖动量化 / dithering
_ script-message-to hdr210 menu advanced #menu: madVR HDR210 > HDR210 扩展与验证 / Extensions and diagnostics
_ script-message-to hdr210 menu remote #menu: madVR HDR210 > 开启远程调试服务 / Remote debugging service
'''

OPTIONS = {'peak': 'peak-nits', 'measure_peak': 'measure-peak-nits',
           'source_peak_limit': 'source-peak-limit-nits', 'controller_base': 'controller-base-nits',
           'controller_minimum': 'controller-minimum-nits', 'native_out_w': 'out-w', 'native_out_h': 'out-h'}
UI_ONLY = {'tone_mapping_mode', 'output_bit_depth', 'output_levels', 'display_saturation_delta', 'finalstep',
           'smooth_motion_enabled', 'smooth_motion_mode'}

TV_HDR = {'hdr.output': True, 'output_bit_depth': 10, 'controller_target_multiplier': 50,
          'native_work_4k': True, 'native_out_w': 3840, 'native_out_h': 2160}
TV_HDR_CALIBRATED = {**TV_HDR, 'calibration_mode': 'calibrated'}

BUILTIN_PROFILES = [
    dict(id='default', name='显示器 SDR', name_en='Monitor SDR', peak=80),
    dict(id='tv-hdr', name='电视 HDR', name_en='TV HDR', peak=600, overrides=TV_HDR),
    dict(id='projector-sdr', name='投影 SDR', name_en='Projector SDR', peak=50,
         overrides={'controller_target_multiplier': 25}),
    dict(id='tv-hdr-p3-d65', name='电视 HDR · P3-D65', name_en='TV HDR · P3-D65', peak=600,
         overrides={**TV_HDR_CALIBRATED, 'calibration.prim': 'P3-D65'}),
    dict(id='tv-hdr-bt2020', name='电视 HDR · BT.2020', name_en='TV HDR · BT.2020', peak=600,
         overrides={**TV_HDR_CALIBRATED, 'calibration.prim': 'BT.2020'}),
]

LABELS = {
    'tone_mapping_mode': '渲染路径',
    'peak': '显示峰值亮度',
    'controller_target_multiplier': '动态目标亮度',
    'source_peak_limit': '片源峰值裁剪',
    'hdr_highlight_recovery': '高光细节恢复',
    'highlight_sat': '高光饱和度',
    'display_saturation_delta': '饱和度',
    'hue_degrees': '色相偏移',
    'native_out_w': '滤镜输出宽度',
    'native_out_h': '滤镜输出高度',
    'controller_temporal_ms': '曲线历史窗口',
}
NATIVE_LABELS = {
    'tone_mapping_mode': 'HDR210 mapping algorithm',
    'measure_peak': 'Measurement peak',
    'controller_base': 'Controller base brightness',
    'controller_minimum': 'Controller minimum',
    'source_peak_limit': 'Source peak limit',
    'controller_temporal_ms': 'Curve history',
    'contrast_limit_enabled': 'Limit contrast recovery slope',
    'contrast_limit_min': 'Minimum contrast recovery slope',
    'contrast_limit_max': 'Maximum contrast recovery slope',
    'saturation_delta': 'Source saturation offset',
    'native_work_4k': 'Native 4K processing',
    'follow_window': 'Follow the video area',
    'native_out_w': 'Filter output width',
    'native_out_h': 'Filter output height',
    'gamma': 'Fixed-reference SDR Gamma',
}
# Shared menu labels from Cinema Config at dc3d8d13e6. V5 keys retain the
# boundary between source labels and HDR210-specific supported values.
V5_FIELDS = {
    'peak': ('hdr.dpl', '显示峰值亮度（nits）', 'display peak luminance (nits)'),
    'baked_in_desat': ('hdr.desat', '全局去饱和', 'global desaturation'),
    'highlight_sat': ('hdr.hsat', '高光饱和度', 'highlight saturation'),
    'hdr_highlight_recovery': ('hdr.hr', '高光细节恢复', 'highlight recovery'),
    'hdr_highlight_recovery_strength': ('hdr.hrstrength', '高光恢复强度', 'highlight recovery strength'),
    'controller_target_multiplier': ('hdradv.dtn', 'DTN 数值', 'dynamic target nits value'),
    'contrast_recovery': ('hdradv.cr', '对比度恢复', 'contrast recovery'),
    'shadow_recovery': ('hdradv.sr', '暗部恢复', 'shadow recovery'),
    'shadow_adaptive': ('hdradv.srlimit', '暗部恢复触发限制', 'do shadow recovery only if at least'),
    'shadow_adaptive_percent': ('hdradv.srpct', '暗像素比例（%）', 'dark pixels percentage'),
    'shadow_adaptive_nits': ('hdradv.srnits', '暗像素亮度阈值（nits）', 'pixels are below nits'),
    'ictcp_degamma': ('calibration.gamma', 'Gamma 数值', 'display gamma value'),
    'output_levels': ('properties.levels', 'RGB 输出电平', 'the display expects the following RGB output levels'),
    'output_bit_depth': ('properties.bits', '显示器位深', 'native display bitdepth'),
    'luma_down': ('down.algorithm', '图像下采样算法', 'image downscaling algorithm'),
    'luma_down_linear': ('down.linear', '线性光缩放', 'scale in linear light'),
    'luma_down_antiring': ('down.aringMode', '抗振铃模式', 'anti-ringing filter mode'),
    'ssim_antibloat': ('down.bloatStrength', '抗膨胀强度', 'anti-bloating strength'),
    'finalstep': ('dither.algorithm', '抖动算法', 'dithering algorithm'),
    'smooth_motion_enabled': ('motion.enable', '启用平滑运动帧率转换', 'enable smooth motion frame rate conversion'),
    'smooth_motion_mode': ('motion.mode', '启用条件', 'smooth motion mode'),
    'display_saturation_delta': ('gamma.sat', '饱和度', 'saturation'),
    'hue_degrees': ('gamma.hue', '色相', 'hue'),
}
CHOICES = {
    'tone_mapping_mode': [(1, 'Mode 1'), (0, 'ICtCp')],
    'output_bit_depth': [(0, '自动 / auto'), (8, '8 位 / 8 bit'), (10, '10 位 / 10 bit')],
    'output_levels': [(-1, '自动 / auto'), (0, 'PC 全范围 / PC levels (0-255)'),
                      (1, 'TV 有限范围 / TV levels (16-235)')],
    'luma_down': list(LUMA_DOWNSCALERS.items()),
    'luma_down_antiring': [(0, '关闭 / off'), (1, '严格 / strict'), (2, '柔和 / soft')],
    'smooth_motion_mode': [('avoidJudder', '仅在会出现运动顿挫时 / Only if there would be motion judder'),
                           ('almostAlways', '刷新率为帧率整数倍时也启用 / Also at integer refresh multiples'),
                           ('always', '总是 / Always')],
    'finalstep': [(True, '有序抖动 / Ordered Dithering (FinalStep)'),
                  (False, '使用输出端抖动设置 / Use VO dithering settings')],
    'shadow_recovery': list(enumerate(['关闭 / Off', '低 / Low', '中 / Medium', '高 / High',
                                       '很高 / Very high', '极高 / Ultra high', '最强 / Maximum'])),
    'contrast_recovery': list(enumerate([
        '关闭 / disabled', "Manni's L80", "Soulnight's Mirror", "Neo-XP's Equalizer",
        "Fer15's old Medium", "Neo-XP's 1.0 High", 'Log Very Low', 'Log Very Low - Low',
        'Log Low', 'Log Low - Medium', 'Log Medium', 'Log Medium - High', 'Log High',
        'Log High - Very High', 'Log Very High', 'Log Very Very Low', 'Log Very Very Very Low',
    ])),
    'hdr_highlight_recovery': [(0, '关闭 / Off'), *((n, f'{n} 档 / Level {n}') for n in range(1, 6))],
    'gamma': [(2.2, '2.20'), (2.4, '2.40')],
}

# The historic profile CLI and the fixed SDR verifier still use their
# original `gamma` option. The display-following UI has separate controls.
DEVICE_FIELDS = [
    dict(key='calibration_mode', v5_key='calibration.mode', kind='choice', unit='',
         label='校准模式', original='calibration mode', default='disabled',
         choices=[('disabled', '禁用此显示器的校准 / disable calibration controls'),
                  ('calibrated', '此显示器已经过校准 / this display is already calibrated')],
         unavailable=['使用 yCMS 校准 / calibrate by using yCMS',
                      '使用外部 3DLUT 文件校准 / calibrate by using external 3DLUT files']),
    dict(key='calibration.prim', v5_key='calibration.prim', kind='choice', unit='',
         label='已校准显示色域', original='display primaries / gamut', default='BT.709',
         choices=[('BT.709', 'BT.709'), ('P3-D65', 'P3-D65'),
                  ('DCI-P3', 'DCI-P3'), ('BT.2020', 'BT.2020')],
         unavailable=['SMPTE-C', 'EBU/PAL', 'sRGB']),
    dict(key='calibration_curve', v5_key='calibration.curve', kind='choice', unit='',
         label='已校准 Gamma 曲线', original='display gamma curve', default='power',
         choices=[('power', '纯幂函数 / pure power curve')],
         unavailable=['BT.1886', 'BT.709', 'sRGB']),
    dict(key='gamma_enable', v5_key='gamma.enable', kind='boolean', unit='',
         label='启用 Gamma 处理', original='enable gamma processing', default=False),
    dict(key='gamma_transfer', v5_key='gamma.transfer', kind='choice', unit='',
         label='目标显示 Gamma / 传递函数', original='desired display gamma / transfer function',
         default='power', choices=[('power', '纯幂函数 / pure power curve'),
                                  ('bt709', 'BT.709/601 曲线 / BT.709/601 curve')],
         unavailable=['BT.1886', 'sRGB']),
    dict(key='gamma_target_value', v5_key='gamma.value', kind='number', unit='',
         label='目标 Gamma', original='desired gamma', default=2.2, min=1, max=4, step=0.01),
]

HDR_FIELDS = [
    dict(key='hdr.mode', v5_key='hdr.mode', kind='choice', unit='',
         label='HDR 处理模式', original='HDR processing mode',
         default='tone map HDR using pixel shaders',
         choices=[('tone map HDR using pixel shaders',
                   '使用像素着色器动态映射 / tone map HDR using pixel shaders'),
                  ('let madVR decide', '自动决定 / let madVR decide'),
                  ('passthrough HDR to display', 'HDR 透传 / passthrough HDR to display')],
         unavailable=['使用外部 3DLUT 的色调映射 HDR / tone map HDR using external 3DLUT']),
    dict(key='hdr.output', v5_key='hdr.output', kind='boolean', unit='',
         label='以 HDR 格式输出', original='output video in HDR format', default=False),
    dict(key='hdr.metadata', v5_key='hdr.metadata', kind='boolean', unit='',
         label='发送 HDR 元数据', original='send HDR metadata to the display', default=True),
]

# Only values with a known V5-to-HDR210 mapping appear in the V5 pages.
# The full native values remain accessible in HDR210 diagnostics.
V5_CHOICES = {
    'baked_in_desat': [('50%（推荐） / 50% (recommended)', 5), ('禁用 / disabled', 0)],
    'highlight_sat': [('均衡 / balanced', 4)],
    'hdr_highlight_recovery': [('禁用 / disabled', 0)],
    'shadow_recovery': [('低 / low', 1), ('禁用 / disabled', 0)],
}

def menu_schema():
    fields = []
    defaults = read_profile()
    for key, (label, unit, minimum, maximum, kind) in FIELDS.items():
        field = dict(key=key, label=LABELS.get(key, label), unit=unit, min=minimum, max=maximum,
                     kind=kind, ictcp=key in ICTCP_FIELDS)
        if key in V5_FIELDS:
            field['v5_key'], field['label'], field['original'] = V5_FIELDS[key]
        else:
            field['original'] = NATIVE_LABELS[key]
        if key in CHOICES:
            field['choices'] = CHOICES[key]
        if key == 'smooth_motion_mode':
            field['kind'] = 'choice'
        if key == 'ictcp_degamma':
            field.update(kind='number', min=1, max=4, step=0.01)
        if key == 'output_levels':
            field['min'] = -1
        if key in V5_CHOICES:
            field['v5_choices'] = V5_CHOICES[key]
        if key not in UI_ONLY:
            field['option'] = OPTIONS.get(key, key.replace('_', '-'))
        fields.append(field)
    defaults.update(output_bit_depth=0, output_levels=-1, controller_target_multiplier=50)
    for field in DEVICE_FIELDS + HDR_FIELDS:
        defaults[field['key']] = field['default']
        fields.append(field)
    return dict(defaults=defaults, fields=fields, builtin_profiles=BUILTIN_PROFILES)


def seed_profiles(script_opts, schema):
    for preset in schema['builtin_profiles']:
        profile_id = preset['id']
        file = script_opts / ('hdr210.json' if profile_id == 'default' else f'hdr210-{profile_id}.json')
        if not file.exists() and not file.with_suffix('.json.bak').exists():
            values = dict(schema['defaults'], mapping_mode='madvr', peak=preset['peak'])
            values.update(preset.get('overrides', {}))
            file.write_text(json.dumps(values, ensure_ascii=False, indent=2) + '\n', encoding='utf-8')


def menu_bindings(bindings):
    previous = re.compile(r'(?m)^# HDR210 controls\r?\n|^_ [^\r\n]*#menu: (?:视频增强 > )?madVR HDR210 > [^\r\n]*\r?\n?')
    cleaned = previous.sub('', bindings).rstrip() + '\n'
    audio = re.search(r'(?m)^[^\r\n]*#menu: 音频 >', cleaned)
    if audio:
        return cleaned[:audio.start()] + MENU.lstrip('\n') + '\n' + cleaned[audio.start():]
    return cleaned + MENU


def import_libraries(binary):
    headers = subprocess.check_output(['objdump', '-p', str(binary)], text=True, errors='replace')
    return set(re.findall(r'DLL Name: ([^\s]+)', headers))


def copy_dependencies(binary, sdk, out, hdr210_sdk):
    pending = [binary, out / 'mpv.com']
    seen = set()
    system = Path(os.environ['SystemRoot']) / 'System32'
    while pending:
        current = pending.pop()
        for name in sorted(import_libraries(current)):
            key = name.lower()
            if key in seen or key.startswith(('api-ms-', 'ext-ms-')):
                continue
            seen.add(key)
            if key == 'libmadvr.dll':
                dependency = hdr210_sdk / 'bin' / name
            else:
                dependency = sdk / name
            if dependency.is_file():
                installed = out / name
                shutil.copy2(dependency, installed)
                pending.append(installed)
            elif not (system / name).is_file():
                raise FileNotFoundError(f'Missing DLL {name}, required by {current.name}')


def package(reference, build, sdk, out, mpv_source=ROOT.parents[1] / 'mpv-src', hdr210_sdk=None,
            gpu_api='d3d11'):
    if not any(name.lower() == 'libmadvr.dll' for name in import_libraries(build / 'mpv.exe')):
        raise ValueError('The player must be built with the HDR210 libmadvr SDK')
    if hdr210_sdk is None or not (hdr210_sdk / 'bin' / 'libmadvr.dll').is_file():
        raise FileNotFoundError('Pass --hdr210-sdk with the matching libmadvr SDK install directory')
    out.mkdir(parents=True)
    for name in ('mpv.exe', 'mpv.com'):
        shutil.copy2(build / name, out / name)
    for name in ('LICENSE.GPL', 'LICENSE.LGPL'):
        shutil.copy2(mpv_source / name, out / name)
    shutil.copy2(mpv_source / 'subprojects/cinema-civetweb/LICENSE.md', out / 'LICENSE.CivetWeb.md')
    shutil.copy2(hdr210_sdk / 'share/doc/libmadvr/LICENSE.LGPL', out / 'LICENSE.libmadvr.LGPL')
    shutil.copy2(ROOT / 'hdr210-portable-readme.md', out / 'README-HDR210.md')
    config = out / 'portable_config'
    original = reference / 'portable_config'
    config.mkdir()
    for name in ('scripts', 'script-opts', 'fonts', 'shaders', 'switch-opts'):
        if (original / name).is_dir():
            shutil.copytree(original / name, config / name)
    (config / 'script-opts').mkdir(exist_ok=True)
    (config / 'scripts').mkdir(exist_ok=True)
    if (reference / 'mpv').is_dir():
        shutil.copytree(reference / 'mpv', out / 'mpv')

    defaults = (original / 'mpv.conf').read_text(encoding='utf-8-sig')
    # Reuse previously packaged configuration without adding a second managed block.
    defaults = re.sub(r'\A# HDR210 Windows video output\nvo=gpu-next\n'
                      r'(?:gpu-api=d3d11\nhwdec=d3d11va\nd3d11va-zero-copy=yes\n|'
                      r'gpu-api=vulkan\nhwdec=vulkan\n)\n?', '', defaults)
    defaults = re.sub(r'(?ms)^\[(?:win|linux|macos-arm)\]\s*\n.*?(?=^\[|\Z)', '', defaults)
    defaults = re.sub(r'^hwdec\s*=.*\n?', '', defaults, flags=re.M)
    if not re.search(r'^load-context-menu\s*=', defaults, re.M):
        defaults = 'load-context-menu=yes\n' + defaults
    video_output = ('gpu-api=vulkan\nhwdec=vulkan\n' if gpu_api == 'vulkan' else
                    'gpu-api=d3d11\nhwdec=d3d11va\nd3d11va-zero-copy=yes\n')
    defaults = '# HDR210 Windows video output\nvo=gpu-next\n' + video_output + '\n' + defaults
    (config / 'mpv.conf').write_text(defaults, encoding='utf-8')
    bindings = (original / 'input.conf').read_text(encoding='utf-8-sig')
    (config / 'input.conf').write_text(menu_bindings(bindings), encoding='utf-8')
    shutil.copy2(ROOT / 'hdr210_portable.lua', config / 'scripts/hdr210.lua')

    bundle = config / 'hdr210'
    bundle.mkdir()
    schema = menu_schema()
    (bundle / 'menu.json').write_text(json.dumps(schema, ensure_ascii=False, indent=2) + '\n',
                                      encoding='utf-8')
    seed_profiles(config / 'script-opts', schema)
    remote = bundle / 'remote'
    remote.mkdir()
    for asset in ('hdr210_profiles.lua', 'hdr210_remote.lua'):
        shutil.copy2(ROOT / asset, remote / asset)
    copy_dependencies(out / 'mpv.exe', sdk, out, hdr210_sdk)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('reference', 'build', 'sdk'):
        parser.add_argument(f'--{name}', required=True, type=Path)
    parser.add_argument('--mpv-source', type=Path, default=ROOT.parents[1] / 'mpv-src')
    parser.add_argument('--hdr210-sdk', type=Path, help='libmadvr SDK install directory')
    parser.add_argument('--gpu-api', choices=('d3d11', 'vulkan'), default='d3d11',
                        help='video output and hardware decoding used by the portable configuration')
    parser.add_argument('--output', type=Path, default=ROOT.parents[1] / 'mpv-HDR210',
                        help='new portable directory (default: mpv-HDR210 beside the repository)')
    args = parser.parse_args()
    if args.output.exists():
        parser.error(f'output already exists: {args.output.resolve()}; use a new --output directory')
    package(*(getattr(args, name).resolve() for name in ('reference', 'build', 'sdk', 'output', 'mpv_source')),
            hdr210_sdk=args.hdr210_sdk.resolve() if args.hdr210_sdk else None,
            gpu_api=args.gpu_api)


if __name__ == '__main__':
    main()
