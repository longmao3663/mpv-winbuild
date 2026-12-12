"""HDR210 preset schema and validation shared by the menu and built-in profiles."""

import json
import math
from pathlib import Path

REFERENCE = Path(__file__).with_name('hdr210_mpc_profile.json')
SDR_OUTPUT_FORMATS = {0: 'auto', 8: 'rgba8', 10: 'rgb10_a2'}
SDR_OUTPUT_LEVELS = {0: 'full', 1: 'limited'}
SMOOTH_MOTION = ('avoidJudder', 'almostAlways', 'always')
LUMA_ANTIRING = {0: 'off', 1: 'strict', 2: 'soft'}
LUMA_DOWNSCALERS = {
    12: 'Mitchell-Netravali', 3: 'Catmull-Rom',
    6: 'Bicubic50', 7: 'Bicubic60', 8: 'Bicubic75', 9: 'Bicubic100',
    10: 'Bicubic125', 11: 'Bicubic150',
    17: 'SoftCubic50', 16: 'SoftCubic60', 15: 'SoftCubic70',
    14: 'SoftCubic80', 13: 'SoftCubic100',
    18: 'Lanczos3', 19: 'Lanczos4', 20: 'Spline36', 21: 'Spline64', 22: 'Jinc3',
    64: 'SSIM1D25', 65: 'SSIM1D50', 66: 'SSIM1D75', 67: 'SSIM1D100',
    68: 'SSIM2D25', 69: 'SSIM2D50', 70: 'SSIM2D75', 71: 'SSIM2D100',
}
SSIM_LUMA_KERNELS = range(64, 72)
ICTCP_FIELDS = ('hdr_highlight_recovery', 'hdr_highlight_recovery_strength',
                'baked_in_desat', 'highlight_sat')

# Bounds reflect the options accepted by the native mpv filter.
FIELDS = {
    'tone_mapping_mode': ('HDR 色调映射模式', '', 0, 1, 'tone_mapping_mode'),
    'measure_peak': ('TV2 测量峰值', 'nit', 50, 500, 'number'),
    'source_peak_limit': ('源峰值裁剪', 'nit', 1, 10000, 'integer'),
    'controller_base': ('动态目标基准', 'nit', 50, 500, 'integer'),
    'controller_minimum': ('动态目标下限', 'nit', 1, 10000, 'integer'),
    'controller_target_multiplier': ('动态目标倍率', '', 0, 1000, 'integer'),
    'contrast_recovery': ('对比度恢复', '', 0, 16, 'contrast'),
    'contrast_limit_enabled': ('限制对比度恢复', '', None, None, 'boolean'),
    'contrast_limit_min': ('对比度恢复下限', '%', 0, 10000, 'integer'),
    'contrast_limit_max': ('对比度恢复上限', '%', 0, 10000, 'integer'),
    'controller_temporal_ms': ('曲线历史窗口（开启时）', 'ms', 0, 1000, 'integer'),
    'shadow_recovery': ('暗部恢复', '', 0, 6, 'shadow'),
    'shadow_adaptive': ('自适应暗部恢复', '', None, None, 'boolean'),
    'shadow_adaptive_percent': ('暗区占比基准', '%', 0, 10000, 'integer'),
    'shadow_adaptive_nits': ('暗区亮度门限', 'nit', 0, 10000, 'integer'),
    'hdr_highlight_recovery': ('高光恢复滤镜', '', 0, 5, 'highlight_recovery'),
    'hdr_highlight_recovery_strength': ('高光恢复强度', '%', 0, 100000, 'integer'),
    'baked_in_desat': ('全局去饱和', '', 0, 200, 'integer'),
    'highlight_sat': ('高光饱和度档位', '', 0, 200, 'integer'),
    'ictcp_degamma': ('显示校准 Gamma', '', 2.2, 2.4, 'gamma'),
    'peak': ('目标显示峰值', 'nit', 50, 1000, 'integer'),
    'gamma': ('输出 Gamma', '', 2.2, 2.4, 'gamma'),
    'output_bit_depth': ('SDR 输出位深', '', None, None, 'output_depth'),
    'output_levels': ('RGB 输出范围', '', 0, 1, 'output_levels'),
    'luma_down': ('图像降采样（4K HDR10 亮度）', '', None, None, 'luma_down'),
    'luma_down_linear': ('亮度降采样使用线性光', '', None, None, 'boolean'),
    'luma_down_antiring': ('亮度降采样抗振铃', '', 0, 2, 'luma_antiring'),
    'ssim_antibloat': ('SSIM 抗膨胀强度（0 为关闭）', '%', 0, 150, 'integer'),
    'saturation_delta': ('片源饱和度偏移', '', -100, 200, 'integer'),
    'display_saturation_delta': ('显示饱和度偏移', '', -100, 200, 'integer'),
    'hue_degrees': ('色相旋转', '°', -180, 180, 'integer'),
    'finalstep': ('FinalStep 有序抖动', '', None, None, 'boolean'),
    'smooth_motion_enabled': ('启用平滑运动帧率转换', '', None, None, 'boolean'),
    'smooth_motion_mode': ('启用条件', '', None, None, 'smooth_motion_mode'),
    'native_work_4k': ('使用原生 4K 工作图', '', None, None, 'boolean'),
    'follow_window': ('工作图跟随窗口有效画面', '', None, None, 'boolean'),
    'native_out_w': ('输出宽度', 'px', 16, 8192, 'integer'),
    'native_out_h': ('输出高度', 'px', 16, 8192, 'integer'),
}


def finite_number(value):
    return type(value) is int or (type(value) is float and math.isfinite(value))


def validate_profile(values):
    if not isinstance(values, dict):
        raise ValueError('配置字段与 HDR210 参数表不一致。')
    # Preserve the effects of profiles saved before these settings had controls.
    values = {'tone_mapping_mode': 1, 'hdr_highlight_recovery': 0,
              'hdr_highlight_recovery_strength': 100, 'baked_in_desat': 5, 'highlight_sat': 4,
              'ictcp_degamma': 2.2,
              'source_peak_limit': 4000, 'shadow_recovery': 1,
              'shadow_adaptive': False, 'shadow_adaptive_percent': 10, 'shadow_adaptive_nits': 1,
              'contrast_recovery': 0 if values.get('controller_temporal_ms') == 0 else 14,
              'contrast_limit_enabled': True, 'contrast_limit_min': 0, 'contrast_limit_max': 100,
              'display_saturation_delta': 0, 'output_bit_depth': 8, 'output_levels': 0,
              'luma_down': 11, 'luma_down_linear': False, 'luma_down_antiring': 0, 'ssim_antibloat': 0,
              'native_work_4k': False, 'follow_window': False,
              'smooth_motion_enabled': False, 'smooth_motion_mode': 'avoidJudder', **values}
    if values.keys() != FIELDS.keys():
        raise ValueError('配置字段与 HDR210 参数表不一致。')
    for key, (label, unit, minimum, maximum, kind) in FIELDS.items():
        value = values[key]
        if kind == 'boolean':
            if type(value) is not bool:
                raise ValueError(f'{label}需要开关值。')
        elif kind == 'gamma':
            if not finite_number(value) or value not in (2.2, 2.4):
                raise ValueError(f'{label}仅支持 2.2 或 2.4。')
        elif kind == 'output_depth':
            if type(value) is not int or value not in SDR_OUTPUT_FORMATS:
                raise ValueError(f'{label}仅支持自动、8 位或 10 位。')
        elif kind == 'output_levels':
            if type(value) is not int or value not in SDR_OUTPUT_LEVELS:
                raise ValueError(f'{label}仅支持 PC 全范围或 TV 有限范围。')
        elif kind == 'luma_down':
            if type(value) is not int or value not in LUMA_DOWNSCALERS:
                raise ValueError(f'{label}请选择支持的算法。')
        elif kind == 'luma_antiring':
            if type(value) is not int or value not in LUMA_ANTIRING:
                raise ValueError(f'{label}仅支持关闭、严格或柔和。')
        elif kind == 'smooth_motion_mode':
            if value not in SMOOTH_MOTION:
                raise ValueError(f'{label}请选择原版的三档启用条件。')
        elif kind in ('shadow', 'contrast', 'tone_mapping_mode', 'highlight_recovery'):
            if type(value) is not int or not minimum <= value <= maximum:
                raise ValueError(f'{label}需要 {minimum}–{maximum} 的整数档位。')
        elif ((kind == 'integer' and type(value) is not int) or
              not finite_number(value) or not minimum <= value <= maximum):
            raise ValueError(f'{label}需要 {minimum}–{maximum} {unit}范围内的值。')
    if not -100 <= values['saturation_delta'] + values['display_saturation_delta'] <= 200:
        raise ValueError('片源和显示饱和度偏移之和需要在 -100 至 200 之间。')
    if values['contrast_recovery'] and not values['controller_temporal_ms']:
        raise ValueError('开启对比度恢复时，曲线历史窗口至少为 1 ms。')
    return values


def read_profile(path=REFERENCE):
    return validate_profile(json.loads(path.read_text(encoding='utf-8-sig')))
