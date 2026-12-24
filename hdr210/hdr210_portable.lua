local mp = require 'mp'
local input = require 'mp.input'
local utils = require 'mp.utils'

local function read_json(path)
    if not path then return nil end
    local file = io.open(path, 'rb')
    if not file then return nil end
    local data = file:read('*a')
    file:close()
    return utils.parse_json(data)
end

local schema = read_json(mp.find_config_file('hdr210/menu.json'))
if not schema then
    mp.msg.error('Missing hdr210/menu.json')
    return
end
local profile_script = mp.find_config_file('hdr210/remote/hdr210_profiles.lua')
local remote_script = mp.find_config_file('hdr210/remote/hdr210_remote.lua')
if not profile_script or not remote_script then
    mp.msg.error('Missing HDR210 profile or remote service support')
    return
end
local profiles = assert(loadfile(profile_script))(schema.builtin_profiles, schema.defaults)
local start_remote = dofile(remote_script)
local revision, applied_revision = 0, nil
local instance = tostring(utils.getpid()) .. '-' .. tostring(math.floor(mp.get_time() * 1000000))
local reference_output = mp.get_opt('hdr210-reference-output') == 'yes'
local hdr_shader = 'tone map HDR using pixel shaders'
local hdr_auto = 'let madVR decide'
local hdr_pass = 'passthrough HDR to display'
local hdr_lut = 'tone map HDR using external 3DLUT'
local gamut_option = {['BT.709']='bt709', ['P3-D65']='p3-d65',
                      ['DCI-P3']='dci-p3', ['BT.2020']='bt2020'}

local function valid(field, value)
    if field.kind == 'boolean' then return type(value) == 'boolean' end
    if field.kind == 'choice' or field.kind == 'luma_down' then
        for _, choice in ipairs(field.choices) do
            if choice[1] == value then return true end
        end
        return false
    end
    if type(value) ~= 'number' or value ~= value then return false end
    if field.kind == 'output_depth' then return value == 0 or value == 8 or value == 10 end
    if field.kind == 'output_levels' then return value == -1 or value == 0 or value == 1 end
    if field.kind == 'gamma' then return value == 2.2 or value == 2.4 end
    return value >= field.min and value <= field.max and
        (field.kind == 'number' or value % 1 == 0)
end

local mapping = {
    key='mapping_mode', label='动态映射模式选择', original='Mapping mode', kind='choice', unit='',
    v5_key='hdr210.mapping_mode',
    choices={{'madvr', '开（madVR HDR映射） / madVR HDR mapping'},
             {'mpv', '关（MPV原生映射） / Native mpv mapping'},
             {'split', '分屏对比模式 / Split comparison'}},
}
local fields = {mapping_mode=mapping}
for _, field in ipairs(schema.fields) do fields[field.key] = field end

local function compatible(values)
    local total = values.saturation_delta + values.display_saturation_delta
    return total >= -100 and total <= 200 and
        (values.contrast_recovery == 0 or values.controller_temporal_ms > 0)
end

local function load_profile(saved)
    local preset_peak = profiles.current().default_peak
    local values = {
        mapping_mode = valid(mapping, saved.mapping_mode) and saved.mapping_mode or
            (saved.enabled == false and 'mpv' or 'madvr'),
    }
    for _, field in ipairs(schema.fields) do
        local value = saved[field.key]
        if not valid(field, value) then
            value = field.key == 'peak' and preset_peak or schema.defaults[field.key]
        end
        values[field.key] = value
    end
    if saved['hdr.mode'] == hdr_lut then values['hdr.mode'] = hdr_lut end
    -- Older portable presets always stored PC8, including when the device
    -- followed the display. Retain old overrides for fixed-reference runs.
    if saved.calibration_mode == nil then
        if reference_output then
            if saved.output_bit_depth == nil then values.output_bit_depth = 8 end
            if saved.output_levels == nil then values.output_levels = 0 end
        elseif saved.output_bit_depth == 8 and saved.output_levels == 0 then
            values.output_bit_depth, values.output_levels = 0, -1
        end
        if values.ictcp_degamma ~= 2.2 then values.calibration_mode = 'calibrated' end
        if saved.gamma_target_value == nil then values.gamma_target_value = values.gamma end
    end
    if not compatible(values) then
        for _, key in ipairs({'saturation_delta', 'display_saturation_delta', 'contrast_recovery',
                             'controller_temporal_ms'}) do
            values[key] = schema.defaults[key]
        end
    end
    return values
end

local saved_values = profiles.load()
local state = load_profile(saved_values)
local last_single_mode = state.mapping_mode == 'split' and 'madvr' or state.mapping_mode

local active, restore, applied, filter, rejected = false, {}, {}, nil, nil
local dovi_active = false
local layered_dv_latched, other_dv_latched, native_dv_active = false, false, false
local playback_status = '等待视频'
local hdr_path, hdr_fallback = 'native', nil
local display_capability, swapchain_hdr_rejected
local starting_passthrough = false
local depths = {[0] = 'auto', [8] = 'rgba8', [10] = 'rgb10_a2'}
local levels = {[-1]='auto', [0]='full', [1]='limited'}
local dxgi_levels = {[-1]=0, [0]=2, [1]=1}
local label = '@hdr210-portable'
local function is_demo()
    return state.mapping_mode == 'split'
end

local function publish(message)
    playback_status = message
    local profile = profiles.current()
    mp.set_property_native('user-data/hdr210', {
        mapping_mode = state.mapping_mode, enabled = state.mapping_mode ~= 'mpv',
        active = active, mode = state.tone_mapping_mode,
        effective_mapping_mode = native_dv_active and 'mpv' or state.mapping_mode,
        peak = state.peak, controller_target_multiplier = state.controller_target_multiplier,
        profile = profile, revision = revision, applied_revision = applied_revision,
        smooth_motion_enabled = state.smooth_motion_enabled,
        smooth_motion_mode = state.smooth_motion_mode,
        status = message, demo = is_demo() and not native_dv_active,
        hdr_mode = state['hdr.mode'], hdr_output = state['hdr.output'],
        hdr_path = hdr_path, hdr_fallback = hdr_fallback,
    })
end

local function clear()
    if active then mp.commandv('vf', 'remove', label) end
    for key, value in pairs(restore) do mp.set_property_native(key, value) end
    active, restore, applied, filter, dovi_active, applied_revision = false, {}, {}, nil, false, nil
    hdr_path, hdr_fallback = 'native', nil
end

local function dovi_status(out, video)
    if out and out.mapped then
        local signal = out['processing-path'] == 'mapped-hdr10' and 'HDR10' or 'SDR'
        return (is_demo() and 'Dolby Vision P5 · 分屏 → ' or 'Dolby Vision P5 → HDR210 → ') .. signal
    end
    if video and video.colormatrix == 'dolbyvision' and (not out or out['processing-path'] == 'native') then
        return 'Dolby Vision P5 · 由 mpv 播放 / Native mpv playback'
    end
    return 'Dolby Vision P5 · 等待有效的 RPU 和视频输出'
end

local function supports_finalstep()
    local w, h = state.native_out_w, state.native_out_h
    local size_ok = (w == 1589 and h == 894) or (w == 1920 and h == 1080) or
        (w == 1767 and h == 994) or (w == 2407 and h == 1354) or (w == 3840 and h == 2160) or
        (state.native_work_4k and w >= 16 and w <= 3840 and h >= 16 and h <= 2160)
    return (state.output_bit_depth == 8 or state.output_bit_depth == 10) and
        state.gamma == 2.2 and size_ok
end

local function uses_ssim()
    return state.luma_down >= 64 and state.luma_down <= 71
end

local function calibration_gamma()
    return state.calibration_mode == 'calibrated' and state.ictcp_degamma or 2.2
end

local function mapping_gamut(hdr10)
    if reference_output then return 'BT.709' end
    if state.calibration_mode == 'calibrated' then return state['calibration.prim'] end
    return hdr10 and 'BT.2020' or 'BT.709'
end

local function presented_gamut()
    local output = mp.get_property_native('hdr210-output')
    return output and output.mapped and output['mapping-primaries'] or '—'
end

local function mapped_hdr_rejected(output)
    return output and output.mapped and output['hdr-requested'] and
        output['signal-fallback'] == 'swapchain-hdr10-rejected' or false
end

local function filter_spec(follow, gamut, linear, source_1080, generic_native)
    local ictcp = state.tone_mapping_mode == 0
    local work_4k = state.native_work_4k and not source_1080 and not generic_native
    local native_size_fallback = source_1080 and state.native_work_4k and
        state.native_out_w == 3840 and state.native_out_h == 2160
    local parts = {'native-gpu=yes', 'recovered-controller=yes', 'recovered-picture=yes',
                   ictcp and 'recovered-ictcp=yes' or 'recovered-mode1=yes'}
    if is_demo() then table.insert(parts, 'compare=yes') end
    if state.smooth_motion_enabled and not is_demo() then
        table.insert(parts, 'smooth-motion=' .. state.smooth_motion_mode)
    end
    table.insert(parts, reference_output and 'presentation=sdr-reference' or 'presentation=display')
    table.insert(parts, 'target-gamut=' .. gamut_option[gamut])
    if linear then table.insert(parts, 'linear-output=yes') end
    if reference_output and state.output_levels == 1 then
        table.insert(parts, 'presentation-limited=yes')
    end
    local finalstep = reference_output and state.finalstep and not generic_native and supports_finalstep()
    if finalstep then
        table.insert(parts, 'recovered-finalstep=yes')
        table.insert(parts, 'finalstep-depth=' .. state.output_bit_depth)
        table.insert(parts, 'finalstep-limited=' .. (state.output_levels == 1 and 'yes' or 'no'))
    end
    for _, field in ipairs(schema.fields) do
        local skip_generic = generic_native and (
            field.key == 'native_out_w' or field.key == 'native_out_h' or
            field.key == 'native_work_4k' or field.key == 'follow_window' or
            field.key == 'luma_down' or field.key == 'luma_down_linear' or
            field.key == 'luma_down_antiring' or field.key == 'ssim_antibloat')
        if field.option and not skip_generic and (ictcp or not field.ictcp) and
            (field.key ~= 'follow_window' or follow) and
            (field.key ~= 'luma_down_linear' or state.luma_down_linear) and
            (field.key ~= 'luma_down_antiring' or state.luma_down_antiring ~= 0) and
            (field.key ~= 'ssim_antibloat' or (state.ssim_antibloat ~= 0 and uses_ssim())) and
            (field.key ~= 'luma_down' or state.luma_down ~= 11) then
            local value = state[field.key]
            if field.kind == 'boolean' then value = value and 1 or 0 end
            if field.key == 'native_work_4k' then value = work_4k and 'yes' or 'no' end
            if native_size_fallback and field.key == 'native_out_w' then value = 1920 end
            if native_size_fallback and field.key == 'native_out_h' then value = 1080 end
            if field.key == 'follow_window' then value = 'yes' end
            if field.key == 'luma_down_linear' then value = 'yes' end
            if field.key == 'luma_down_antiring' then value = value == 1 and 'strict' or 'soft' end
            if field.key == 'saturation_delta' then value = value + state.display_saturation_delta end
            if field.key == 'ictcp_degamma' then value = calibration_gamma() end
            if field.key == 'gamma' and not reference_output then value = 2.2 end
            table.insert(parts, field.option .. '=' .. tostring(value))
        end
    end
    return label .. ':madvr-hdr210=' .. table.concat(parts, ':')
end

local function apply_options(options)
    for key in pairs(applied) do
        if options[key] == nil then
            mp.set_property_native(key, restore[key])
            applied[key], restore[key] = nil, nil
        end
    end
    for key, value in pairs(options) do
        if applied[key] ~= value then
            if restore[key] == nil then restore[key] = mp.get_property_native(key) end
            local ok, err = mp.set_property(key, value)
            if ok then
                applied[key] = value
            else
                mp.msg.warn(key .. ' · ' .. tostring(err))
            end
        end
    end
end

-- Treat a declared layer group as Dolby Vision even when no DOVI config,
-- RPU, or matching enhancement frame is available yet. Keep the positive
-- evidence for the file across seeks; do not invent a Dolby profile.
local function native_dv_required(p)
    local profile = mp.get_property_number('current-tracks/video/dolby-vision-profile', 0)
    local layered = mp.get_property_native('current-tracks/video/dolby-vision-layered')
    local function present(key)
        return mp.get_property_native(key) == true
    end
    if layered == true or present('current-tracks/video/dolby-vision-el-declared') or
        (p and layered ~= false and present('video-frame-info/dolby-vision-layered-source')) or
        (p and present('video-frame-info/dolby-vision-el-associated')) then
        layered_dv_latched = true
    end
    if layered_dv_latched then return true end
    -- Explicit, non-layered P5 remains eligible for its dedicated HDR210 path.
    if profile == 5 then return false end
    if profile ~= 0 or present('current-tracks/video/dolby-vision-rpu-declared') or
        (p and (present('video-frame-info/dolby-vision-bl-parsed-metadata') or
                present('video-frame-info/dolby-vision-bl-rpu-buffer') or
                present('video-frame-info/dolby-vision-el-parsed-metadata') or
                present('video-frame-info/dolby-vision-el-rpu-buffer'))) then
        other_dv_latched = true
    end
    return other_dv_latched
end

local function native_dv_fallback()
    starting_passthrough = false
    clear()
    native_dv_active = true
    hdr_fallback = 'Layered or non-P5 Dolby Vision requires native mpv playback'
    publish('Dolby Vision / Native mpv playback')
end

local function apply()
    local p = mp.get_property_native('video-dec-params')
    -- Rebuilding the filter or the VO temporarily clears the decoder property.
    local requested = state.mapping_mode ~= 'mpv'
    local demo = is_demo()
    -- This guard must run before the transient-decoder and HDR passthrough paths.
    if native_dv_required(p) then
        native_dv_fallback()
        return
    end
    native_dv_active = false
    if requested and not p and (active or hdr_path == 'passthrough' or starting_passthrough) then
        return
    end
    starting_passthrough = false
    local profile = mp.get_property_number('current-tracks/video/dolby-vision-profile', 0)
    local dovi = profile == 5
    local hdr10 = p and p.gamma == 'pq' and p.primaries == 'bt.2020' and
        p.colormatrix == 'bt.2020-ncl' and not dovi
    if not requested or not p or not (hdr10 or dovi) then
        clear()
        publish(requested and '等待兼容的 HDR10 或 Dolby Vision P5 · 由 mpv 播放' or 'MPV 原生映射')
        return
    end
    local gpu_api = mp.get_property('gpu-api')
    local vulkan = gpu_api == 'vulkan' and not reference_output
    if mp.get_property('current-vo') ~= 'gpu-next' or (gpu_api ~= 'd3d11' and not vulkan) then
        clear()
        hdr_fallback = '需要 gpu-next 和 D3D11 或 Vulkan / Requires gpu-next with D3D11 or Vulkan'
        publish('由 mpv 播放 / Native mpv playback')
        return
    end
    local policy = state['hdr.mode']
    local h3 = not reference_output and mp.get_property_native('options/hdr210-signal') ~= nil
    local dxgi = mp.get_property_native('hdr210-output') or {}
    local can_hdr = dxgi['hdr10-capable'] == true
    display_capability, swapchain_hdr_rejected = can_hdr, mapped_hdr_rejected(dxgi)
    local signal, fallback = 'sdr', nil
    if h3 and policy == hdr_lut then
        clear()
        hdr_fallback = '外部 3DLUT 尚未接入 / External 3DLUT is unavailable'
        apply_options({['hdr210-signal']='sdr'})
        publish('由 mpv 输出 SDR / Native mpv SDR output')
        return
    end
    if h3 and (policy == hdr_auto or policy == hdr_pass) then
        if dovi then
            if can_hdr then
                signal = 'hdr10'
            else
                fallback = '当前显示链路无法输出 HDR10 / HDR10 unavailable on this display path'
            end
            if policy == hdr_pass and can_hdr then
                fallback = 'Dolby Vision P5 使用 HDR10 映射 / Dolby Vision P5 uses HDR10 mapping'
            end
        elseif profile ~= 0 then
            fallback = 'Dolby Vision 使用映射回退 / Dolby Vision uses mapped fallback'
        elseif can_hdr then
            signal = demo and 'hdr10' or 'passthrough'
        elseif policy == hdr_pass then
            fallback = '当前显示链路无法透传 HDR10 / HDR10 passthrough unavailable on this display path'
        end
        if demo and policy == hdr_pass and profile == 0 then
            fallback = '分屏共用输出信号，使用映射 / Split uses one signal and requires mapping'
            if not can_hdr then
                fallback = fallback .. ' · HDR10 当前不可用 / HDR10 unavailable'
            end
        end
    elseif h3 and state['hdr.output'] then
        if can_hdr then
            signal = 'hdr10'
        else
            fallback = '当前显示链路无法输出 HDR10 / HDR10 unavailable on this display path'
        end
    elseif not h3 and not reference_output then
        fallback = '当前播放器缺少 H3 输出支持 / H3 output is unavailable in this player'
    end
    local options = {}
    if h3 then
        options['hdr210-signal'] = signal
        options['hdr210-send-metadata'] = state['hdr.metadata'] and 'yes' or 'no'
    end
    if reference_output then
        options['d3d11-output-format'] = depths[state.output_bit_depth]
        options['d3d11-output-csp'] = 'srgb'
    else
        options['hdr210-output-bits'] = state.output_bit_depth == 0 and 'auto' or tostring(state.output_bit_depth)
        options['hdr210-output-levels'] = levels[state.output_levels]
        options['hdr210-gamma-curve'] = state.gamma_enable and state.gamma_transfer or 'off'
        options['hdr210-target-gamma'] = tostring(state.gamma_target_value)
        options['hdr210-calibration-gamma'] = tostring(calibration_gamma())
    end
    if signal == 'passthrough' then
        if active then clear() end
        apply_options(options)
        hdr_path, hdr_fallback, applied_revision = signal, fallback, revision
        publish('HDR10 透传 / HDR10 passthrough')
        return
    end
    local is_4k = p.w == 3840 and p.h == 2160
    local is_1080_mode1 = not dovi and state.tone_mapping_mode == 1 and p.w == 1920 and p.h == 1080
    local generic_native = hdr10 and p.w and p.h and (p.w % 2 == 0) and (p.h % 2 == 0) and
        p.w >= 1920 and p.w <= 4096 and p.h >= 614 and p.h <= 2160 and
        not is_4k and not is_1080_mode1
    local size_ok = is_4k or is_1080_mode1 or generic_native
    local hybrid = p['hw-pixelformat']
    local chroma = p['chroma-location']
    local chroma_ok = chroma == 'mpeg2/4/h264' or chroma == 'mpeg1/jpeg' or chroma == 'uhd'
    local native = size_ok and chroma_ok and p.pixelformat == gpu_api and
        (hybrid == 'p010' or hybrid == 'p010le')
    if not native and not dovi then
        clear()
        hdr_fallback = '尺寸、色度位置或解码格式不符合 HDR210 条件 / Source is incompatible with HDR210'
        if h3 then apply_options({['hdr210-signal']='sdr'}) end
        publish('当前视频的尺寸、色度位置或解码格式不符合 HDR210 条件')
        return
    end
    local follow = state.follow_window and hdr10 and is_4k and
        state.luma_down == 11 and not state.native_work_4k
    -- Keep requesting PQ so the VO can recover when the swap chain accepts it.
    -- Keep the HDR request's texture linear so the current frame remains
    -- usable if the swap chain switches between PQ and SDR.
    local mapped_hdr = signal == 'hdr10' and not swapchain_hdr_rejected
    if signal == 'hdr10' and swapchain_hdr_rejected then
        fallback = '交换链未接受 HDR10 / The swap chain rejected HDR10'
    end
    local spec = filter_spec(follow, mapping_gamut(mapped_hdr), signal == 'hdr10',
                             is_1080_mode1, generic_native)
    local signature = spec .. ':' .. state.output_bit_depth .. ':' .. state.output_levels .. ':' .. tostring(dovi)
    if rejected == signature then return end
    if follow then options['auto-window-resize'] = 'no' end
    apply_options(options)
    if filter ~= spec then
        local ok, err = mp.commandv('vf', 'add', spec)
        if not ok then
            rejected = signature
            clear()
            hdr_fallback = 'HDR210 初始化失败 / HDR210 failed to initialize'
            if h3 then apply_options({['hdr210-signal']='sdr'}) end
            publish('HDR210 初始化失败，已恢复 mpv 输出')
            mp.msg.error(tostring(err))
            return
        end
    end
    active, filter, dovi_active, applied_revision = true, spec, dovi, revision
    hdr_path, hdr_fallback = mapped_hdr and 'mapped-hdr10' or 'mapped-sdr', fallback
    if reference_output then hdr_path = 'sdr-reference' end
    if dovi then
        publish(dovi_status(mp.get_property_native('hdr210-output'), mp.get_property_native('video-out-params')))
    else
        local signal_label = mapped_hdr and 'HDR10' or 'SDR'
        publish((demo and '分屏 / Split · ' or 'HDR210 · ') .. signal_label)
    end
end

local function save_changes(changes)
    local candidate, patch = {}, {}
    for key, value in pairs(state) do candidate[key] = value end
    for key, value in pairs(changes) do
        if candidate[key] ~= value or saved_values[key] ~= value then patch[key] = value end
        candidate[key] = value
    end
    if not next(patch) then return true end
    if not compatible(candidate) then
        mp.osd_message('请检查饱和度偏移总和及曲线历史窗口', 4)
        return nil, 'invalid_combination'
    end
    -- Materialize the related H1/H2 defaults only when the user edits a
    -- field that would otherwise change how their legacy values are read.
    if saved_values.calibration_mode == nil then
        if patch.calibration_mode ~= nil and saved_values.gamma_target_value == nil and
            patch.gamma_target_value == nil then
            patch.gamma_target_value = state.gamma_target_value
        end
        if not reference_output and saved_values.output_bit_depth == 8 and saved_values.output_levels == 0 and
            (patch.calibration_mode ~= nil or patch.output_bit_depth ~= nil or patch.output_levels ~= nil) then
            if patch.output_bit_depth == nil then patch.output_bit_depth = state.output_bit_depth end
            if patch.output_levels == nil then patch.output_levels = state.output_levels end
        end
    end
    local written, err = profiles.save(patch)
    if not written then
        mp.osd_message('保存 HDR210 参数失败', 4)
        mp.msg.error(tostring(err))
        return nil, 'save_failed'
    end
    saved_values, revision = written, revision + 1
    state = load_profile(written)
    if not is_demo() then last_single_mode = state.mapping_mode end
    rejected = nil
    local previous_filter = filter
    apply()
    if active and previous_filter and filter ~= previous_filter then
        mp.osd_message('HDR210 已保存设置，动态曲线历史重新累积', 3)
    end
    return true
end

local function edit(key, value)
    local field = fields[key]
    if not field then
        mp.osd_message('不支持的 HDR210 参数 / Unsupported HDR210 setting', 3)
        return
    end
    if valid(field, value) then
        save_changes({[key]=value})
    else
        mp.osd_message('HDR210 参数超出范围')
    end
end

local function field_title(field)
    return field.original and field.label .. ' / ' .. field.original or field.label
end

local function display(field, v5)
    local value = state[field.key]
    if v5 and field.v5_choices then
        for _, choice in ipairs(field.v5_choices) do
            if choice[2] == value then return choice[1] end
        end
        return 'HDR210 ' .. tostring(value) .. '（V5 档位待核实 / Unmapped V5 value）'
    end
    for _, choice in ipairs(field.choices or {}) do
        if choice[1] == value then return choice[2] end
    end
    if field.kind == 'boolean' then return value and '开 / On' or '关 / Off' end
    return tostring(value) .. (field.unit ~= '' and ' ' .. field.unit or '')
end

local function toggle_demo()
    local previous = state.mapping_mode
    edit('mapping_mode', is_demo() and last_single_mode or 'split')
    if state.mapping_mode ~= previous then mp.osd_message(display(mapping), 3) end
end

local function request_input(open, options, submit, back)
    local submitted = false
    options.submit = function(value)
        submitted = true
        submit(value)
    end
    options.closed = function()
        if not submitted and back and not mp.get_property_bool('user-data/mpv/console/open') then
            back()
        end
    end
    open(options)
end

local function edit_fields(keys, back, v5)
    local changes = {}
    local opened_revision = revision
    local function still_current()
        if revision == opened_revision then return true end
        mp.osd_message('当前配置已更新，请重新选择 / Profile changed; reopen this setting', 4)
        if back then back() end
        return false
    end
    local function step(i)
        if not still_current() then return end
        local key = keys[i]
        if not key then
            save_changes(changes)
            if back then return back() end
            return
        end
        local field = fields[key]
        local prompt = field_title(field)
        local function accept(value)
            if not still_current() then return end
            if not valid(field, value) then
                mp.osd_message(field.label .. '：请输入范围内的数值', 3)
                return step(i)
            end
            changes[key] = value
            step(i + 1)
        end
        if field.kind == 'boolean' and not field.choices then
            accept(not state[key])
        elseif v5 and field.v5_choices then
            local items, values, selected = {}, {}, nil
            for _, choice in ipairs(field.v5_choices) do
                if choice[2] ~= nil then
                    items[#items + 1] = choice[1]
                    values[#items] = choice[2]
                    if choice[2] == state[key] then selected = #items end
                end
            end
            request_input(input.select, {prompt=prompt, items=items, default_item=selected},
                function(n) accept(values[n]) end, back)
        elseif field.choices then
            local items, dimmed, selected = {}, {}, nil
            for n, choice in ipairs(field.choices) do
                local numbered = field.kind == 'contrast' or field.kind == 'shadow'
                items[n] = choice[2] .. (numbered and '（' .. choice[1] .. '）' or '')
                dimmed[n] = false
                if choice[1] == state[key] then selected = n end
            end
            for _, option in ipairs(field.unavailable or {}) do
                items[#items + 1] = option .. '（不可用 / Unavailable）'
                dimmed[#items] = true
            end
            request_input(input.select, {prompt=prompt, items=items, dimmed_items=dimmed, default_item=selected},
                function(n)
                    if field.choices[n] then return accept(field.choices[n][1]) end
                    mp.osd_message('当前播放器未接入此选项 / Unavailable in this player', 3)
                    step(i)
                end, back)
        else
            local unit = field.unit == '' and '' or ' ' .. field.unit
            prompt = prompt .. '（' .. field.min .. '–' .. field.max .. unit .. '）'
            request_input(input.get, {prompt=prompt, default_text=tostring(state[key])},
                function(value) accept(tonumber(value)) end, back)
        end
    end
    step(1)
end

local function dimensions()
    return state.native_out_w .. ' × ' .. state.native_out_h
end

local function condition(key)
    if key == 'gamma' and not reference_output then
        return '仅固定 SDR 参考输出可用 / Fixed SDR reference only'
    end
    if key == 'contrast_limit_enabled' or key == 'contrast_limit_min' or key == 'contrast_limit_max' then
        if state.contrast_recovery == 0 then return '对比度恢复关闭 / Contrast recovery is off' end
        if key ~= 'contrast_limit_enabled' and not state.contrast_limit_enabled then
            return '斜率限制关闭 / Slope limits are off'
        end
    end
    if key == 'hdr.mode' or key == 'hdr.output' or key == 'hdr.metadata' then
        if reference_output then return '固定 SDR 参考输出 / Fixed SDR reference output' end
        local policy = state['hdr.mode']
        if key == 'hdr.output' and policy ~= hdr_shader then
            return '仅像素着色器映射可选 / Available for shader mapping'
        end
        if key == 'hdr.metadata' and (is_demo() or (policy ~= hdr_auto and policy ~= hdr_pass)) then
            return '仅 HDR10 透传可选 / Available for HDR10 passthrough'
        end
    end
    if key == 'smooth_motion_enabled' or key == 'smooth_motion_mode' then
        if is_demo() then return '分屏对比时停用' end
        if key == 'smooth_motion_mode' and not state.smooth_motion_enabled then return '平滑运动关闭' end
    end
    if not reference_output and key == 'finalstep' then
        return '仅固定 SDR 参考输出可用'
    end
    if key == 'calibration.prim' and reference_output then
        return '固定 SDR 参考色域 / Fixed SDR reference gamut'
    end
    if (key == 'calibration_curve' or key == 'ictcp_degamma' or key == 'calibration.prim') and
        state.calibration_mode ~= 'calibrated' then
        return '校准已禁用 / Calibration disabled'
    end
    if key == 'gamma_enable' or key == 'gamma_transfer' or key == 'gamma_target_value' then
        if reference_output then return '固定 SDR 参考输出沿用参考 Gamma / Fixed SDR reference Gamma' end
        if hdr_path == 'passthrough' or hdr_path == 'mapped-hdr10' then
            return 'HDR10 旁路额外 Gamma / Extra Gamma is bypassed for HDR10'
        end
        if key ~= 'gamma_enable' and not state.gamma_enable then
            return 'Gamma 处理关闭 / Gamma processing is off'
        end
        if key == 'gamma_target_value' and state.gamma_transfer ~= 'power' then
            return 'BT.709/601 的传递函数固定 / BT.709/601 uses a fixed curve'
        end
    end
    if key == 'hdr_highlight_recovery_strength' and state.hdr_highlight_recovery == 0 then
        return '高光恢复关闭'
    end
    if fields[key].ictcp and state.tone_mapping_mode ~= 0 then return '当前 Mode 1 不执行此处理' end
    local luma_effect = key == 'luma_down_linear' or key == 'luma_down_antiring'
    if (key == 'luma_down' or luma_effect or key == 'ssim_antibloat') and (state.native_work_4k or
        (state.native_out_w == 3840 and state.native_out_h == 2160)) then
        return '原生 4K 时无需降采样'
    end
    if key == 'follow_window' and (state.native_work_4k or state.luma_down ~= 11) then
        return '工作图跟随需要 Bicubic150 且关闭原生 4K 工作图'
    end
    if key == 'ssim_antibloat' and not uses_ssim() then return '适用 SSIM' end
    local shadow_threshold = key == 'shadow_adaptive_percent' or key == 'shadow_adaptive_nits'
    if (key == 'shadow_adaptive' or shadow_threshold) and state.shadow_recovery == 0 then
        return '暗部恢复关闭'
    end
    if shadow_threshold and not state.shadow_adaptive then
        return '暗部恢复触发限制关闭'
    end
    if key == 'finalstep' and state.smooth_motion_enabled and not is_demo() then
        return '平滑运动开启时由呈现端量化'
    end
    if key == 'finalstep' and not supports_finalstep() then
        return '仅适用 8 或 10 位 / Gamma 2.2 / 支持尺寸'
    end
end

local dxgi_spaces = {
    [0]='BT.709 RGB / G22 / Full', [1]='BT.709 RGB / scRGB / Full',
    [2]='BT.709 RGB / G22 / Studio', [3]='BT.2020 RGB / G22 / Studio',
    [5]='BT.709 YCbCr (601 matrix) / G22 / Full', [6]='BT.601 YCbCr / G22 / Studio',
    [7]='BT.601 YCbCr / G22 / Full', [8]='BT.709 YCbCr / G22 / Studio',
    [9]='BT.709 YCbCr / G22 / Full', [10]='BT.2020 YCbCr / G22 / Studio',
    [11]='BT.2020 YCbCr / G22 / Full', [12]='BT.2020 RGB / PQ / Full',
    [13]='BT.2020 YCbCr / PQ / Studio', [14]='BT.2020 RGB / PQ / Studio',
    [15]='BT.2020 YCbCr / G22 / Studio', [16]='BT.2020 YCbCr / PQ / Studio',
    [17]='BT.2020 RGB / G22 / Full', [18]='BT.2020 YCbCr / HLG / Studio',
    [19]='BT.2020 YCbCr / HLG / Full', [20]='BT.709 RGB / G24 / Studio',
    [21]='BT.2020 RGB / G24 / Studio', [22]='BT.709 YCbCr / G24 / Studio',
    [23]='BT.2020 YCbCr / G24 / Studio', [24]='BT.2020 YCbCr / G24 / Studio',
}
local dxgi_formats = {[24]='RGB10A2', [28]='RGBA8', [87]='BGRA8', [10]='RGBA16F'}

local function dxgi_label(names, id, missing)
    return names[id] or (id and id >= 0 and ('DXGI #' .. id) or missing)
end

local primaries = {['BT.709']='bt.709', ['P3-D65']='display-p3', ['DCI-P3']='dci-p3', ['BT.2020']='bt.2020'}

local function application(field, out, live, source, reason)
    local key = field.key
    if reason or not source then return 'inactive' end
    if rejected then return 'failed' end
    local path = out['processing-path']
    local presented = (out['swapchain-bpc'] or 0) > 0
    if key == 'mapping_mode' then
        local actual = not presented and nil or
            (out.mapped and out['native-primaries'] and 'split' or
            (out.mapped or path == 'passthrough') and 'madvr' or path == 'native' and 'mpv' or nil)
        if not presented then return 'pending' end
        if hdr_fallback and actual ~= state.mapping_mode then return 'unavailable', actual end
        if actual == 'mpv' and state.mapping_mode ~= 'mpv' and not active and hdr_path == 'native' then
            return 'inactive', actual
        end
        return actual == state.mapping_mode and 'applied' or 'pending', actual
    end
    if state.mapping_mode == 'mpv' then return 'inactive' end
    if key == 'hdr.mode' or key == 'hdr.output' then
        if out['signal-fallback'] == 'waiting-for-linear-frame' then return 'pending', path end
        if hdr_fallback or (out['signal-fallback'] or '') ~= '' then return 'unavailable', path end
        return presented and path == hdr_path and path ~= 'native' and 'applied' or 'inactive', path
    end
    if key == 'hdr.metadata' then
        if path ~= 'passthrough' then return 'inactive', out['metadata-state'] end
        local actual = out['metadata-state']
        if actual == 'dxgi-rejected' then return 'unavailable', actual end
        if actual == 'source-unavailable' and state[key] then return 'inactive', actual end
        return actual == (state[key] and 'source' or 'disabled') and 'applied' or 'pending', actual
    end
    if key == 'output_bit_depth' or key == 'output_levels' then
        if not out.mapped and path ~= 'passthrough' then return 'inactive' end
        local depth = key == 'output_bit_depth'
        local wanted = depth and state[key] or dxgi_levels[state[key]]
        local configured = out[depth and 'requested-bits' or 'requested-levels']
        local actual = out[depth and 'effective-bits' or 'effective-levels']
        if reference_output and depth then actual = out['swapchain-bpc'] end
        if reference_output and not depth then
            return live and 'configured' or 'inactive',
                live and (live['presentation-limited'] == 'yes' and 'limited' or 'full'), 'presentation-limited'
        end
        if not reference_output and configured ~= wanted then return 'pending', actual end
        return (wanted == 0 or actual == wanted) and 'applied' or 'unavailable', actual
    end
    if key == 'gamma_enable' or key == 'gamma_transfer' or key == 'gamma_target_value' then
        if not out.mapped or path ~= 'mapped-sdr' then return 'inactive' end
        if out['gamma-failed'] then return 'unavailable', out['gamma-curve'] end
        local curve = state.gamma_enable and state.gamma_transfer or 'off'
        if out['gamma-curve'] ~= curve then return 'pending', out['gamma-curve'] end
        if key == 'gamma_target_value' then
            local actual = out['gamma-target']
            return actual and math.abs(actual - state[key]) < 0.00001 and 'applied' or 'pending', actual
        end
        return 'applied', key == 'gamma_enable' and out['gamma-applied'] == true or
            key == 'gamma_transfer' and curve or false
    end
    if not active or not live then return 'inactive' end
    if key == 'calibration.prim' then
        local actual = out['mapping-primaries']
        return out.mapped and actual == primaries[state[key]] and 'applied' or 'pending', actual
    end
    if key == 'calibration_mode' or key == 'calibration_curve' then
        return 'configured', live['ictcp-degamma'], 'ictcp-degamma'
    end
    local option = field.option
    if key == 'display_saturation_delta' then option = 'saturation-delta' end
    if key == 'tone_mapping_mode' then option = state[key] == 0 and 'recovered-ictcp' or 'recovered-mode1' end
    if key == 'smooth_motion_enabled' or key == 'smooth_motion_mode' then
        local mode = live['smooth-motion'] or 'off'
        return out['smooth-motion-applied'] and 'applied' or 'configured', mode, 'smooth-motion'
    end
    if key == 'finalstep' then return 'configured', live['recovered-finalstep'] == 'yes', 'recovered-finalstep' end
    if live[option] ~= nil then return 'configured', live[option], option end
    if key == 'follow_window' and state[key] then return 'inactive' end
    return 'configured', state[key], option
end

local function select_profile(id)
    if id == profiles.current().id then return true end
    local values, err = profiles.select(id)
    if not values then return nil, err end
    saved_values, revision = values, revision + 1
    state = load_profile(values)
    last_single_mode = is_demo() and 'madvr' or state.mapping_mode
    rejected = nil
    apply()
    return true
end

local function create_profile(id, name)
    local ok, err = profiles.create(id, name, saved_values)
    if not ok then return nil, err end
    if applied_revision == revision then applied_revision = revision + 1 end
    revision = revision + 1
    publish(playback_status)
    return true
end

local function remote_display_info()
    local properties, options = {}, {}
    for _, key in ipairs({
        'display-names', 'display-width', 'display-height', 'display-fps',
        'estimated-display-fps', 'display-hidpi-scale', 'display-sync-active',
        'display-swapchain', 'current-vo', 'current-gpu-context', 'vo-configured',
        'video-target-params', 'current-window-scale', 'osd-dimensions', 'fullscreen',
    }) do
        properties[key] = mp.get_property_native(key)
    end
    for _, key in ipairs({
        'target-peak', 'target-contrast', 'target-prim', 'target-trc', 'target-gamut',
        'target-colorspace-hint', 'target-colorspace-hint-mode', 'hdr-reference-white',
        'video-output-levels', 'fbo-format', 'dither', 'dither-depth', 'icc-profile-auto',
        'tone-mapping', 'gamut-mapping-mode', 'vo', 'gpu-api', 'gpu-context',
    }) do
        options[key] = mp.get_property_native('options/' .. key)
    end
    local dxgi = mp.get_property_native('hdr210-output')
    if dxgi then
        dxgi['swapchain-format'] = dxgi_label(dxgi_formats, dxgi['dxgi-format'])
        dxgi['swapchain-signal'] = dxgi_label(dxgi_spaces, dxgi['swapchain-color-space'])
        dxgi['monitor-signal'] = dxgi_label(dxgi_spaces, dxgi['monitor-color-space'])
    end
    return {properties=properties, options=options, dxgi=dxgi}
end

local function live_filter()
    for _, item in ipairs(mp.get_property_native('vf') or {}) do
        if item.enabled ~= false and item.name == 'madvr-hdr210' and
            (item.label == label or item.label == label:sub(2)) then
            return item.params or {}
        end
    end
end

local function remote_snapshot()
    local profile = profiles.current()
    local display_info = remote_display_info()
    local source = mp.get_property_native('video-dec-params')
    local active_filter = live_filter()
    local function field_info(field)
        local reason = condition(field.key)
        local default = schema.defaults[field.key]
        if field.key == 'mapping_mode' then default = 'madvr' end
        if field.key == 'peak' and profile.default_peak then default = profile.default_peak end
        if profile.default_overrides and profile.default_overrides[field.key] ~= nil then
            default = profile.default_overrides[field.key]
        end
        local effect, value, option = application(field, display_info.dxgi or {}, active_filter, source, reason)
        return {key=field.key, v5_key=field.v5_key, label=field.label, original=field.original, kind=field.kind,
                title=field_title(field), ictcp=field.ictcp,
                min=field.min, max=field.max, default=default,
                unit=field.unit, writable=true, step=field.step, choices=field.choices,
                unavailable=field.unavailable,
                v5_label=field.v5_choices and display(field, true) or nil,
                current_label=display(field), inactive_reason=reason, saved_value=saved_values[field.key],
                effect=effect, actual=value, actual_option=option}
    end
    local catalog = {field_info(mapping)}
    for _, field in ipairs(schema.fields) do catalog[#catalog + 1] = field_info(field) end
    return {
        instance=instance, profile=profile, profiles=profiles.list(), reference_output=reference_output,
        revision=revision, applied_revision=applied_revision,
        values=state, saved_values=saved_values, fields=catalog, status=playback_status,
        hdr_path=hdr_path, hdr_fallback=hdr_fallback,
        active_filter=active_filter,
        display=display_info, source=source ~= nil,
        output=mp.get_property_native('video-out-params'),
        target=mp.get_property_native('video-target-params'),
    }
end

local function handle_remote(request)
    if request.action == 'snapshot' then return 200, remote_snapshot() end
    if request.instance ~= instance or request.revision ~= revision or
       request.profile_id ~= profiles.current().id then
        return 409, {error='config_conflict', current=remote_snapshot()}
    end
    local changes
    if request.action == 'set' or request.action == 'batch' then
        if request.action == 'set' then
            if type(request.key) ~= 'string' then return 400, {error='invalid_request'} end
            changes = {[request.key]=request.value}
        else
            changes = request.changes
            if type(changes) ~= 'table' or not next(changes) then
                return 400, {error='invalid_request'}
            end
        end
        for key, value in pairs(changes) do
            if type(key) ~= 'string' then return 400, {error='invalid_request'} end
            local field = fields[key]
            if not field then return 422, {error='unsupported_parameter', key=key} end
            if key == 'hdr.mode' and value == hdr_lut then
                return 422, {error='unsupported_hdr_lut', key=key}
            end
            if not valid(field, value) then
                return 422, {error='out_of_range', key=key, min=field.min, max=field.max}
            end
        end
        local ok, err = save_changes(changes)
        if not ok then return err == 'save_failed' and 500 or 422, {error=err} end
    elseif request.action == 'select' then
        local ok, err = select_profile(request.target)
        if not ok then return err == 'save_failed' and 500 or 422, {error=err} end
    elseif request.action == 'create' then
        local ok, err = create_profile(request.new_id, request.name)
        if not ok then return err == 'save_failed' and 500 or 422, {error=err} end
    else
        return 422, {error='unsupported_action'}
    end
    local response = remote_snapshot()
    response.saved = true
    response.effect = applied_revision == revision and 'configured' or
        (rejected ~= nil and 'failed' or 'inactive')
    if changes then
        response.effects = {}
        for _, field in ipairs(response.fields) do
            if changes[field.key] ~= nil then
                response.effects[field.key] = field.effect
                if request.action == 'set' then response.effect = field.effect end
            end
        end
    end
    return 200, response
end

local remote = start_remote(handle_remote)

local function set_remote(enabled, port)
    local ok, err = profiles.set_remote(enabled, port)
    if not ok then
        mp.msg.error(tostring(err))
        mp.osd_message('调试服务设置保存失败 / Service settings could not be saved', 4)
        return
    end
    remote.update(enabled, port)
end

local function edit_remote_port(back)
    local enabled, port = profiles.remote_options()
    request_input(input.get, {
        prompt='服务端口 / Port (1024–65535)', default_text=tostring(port),
    }, function(value)
        local new_port = tonumber(value)
        if profiles.valid_port(new_port) then
            set_remote(enabled, new_port)
        else
            mp.osd_message('端口必须是 1024–65535 的整数 / Invalid port', 4)
        end
        back()
    end, back)
end

local function toggle_remote()
    local enabled, port = profiles.remote_options()
    set_remote(not enabled, port)
end

local function profile_title(profile)
    return profile.name_en and (profile.name .. ' / ' .. profile.name_en) or profile.name
end

local function device_rows()
    local out = mp.get_property_native('hdr210-output') or {}
    local missing = '未报告 / Unavailable'
    local surface = dxgi_label(dxgi_formats, out['dxgi-format'], missing)
    local bpc = out['monitor-bpc']
    local bits = out['effective-bits']
    local rows = {
        '请求 HDR 处理 / Requested HDR processing    ' .. display(fields['hdr.mode']),
        '请求映射信号 / Requested mapped signal    ' .. (state['hdr.output'] and 'HDR10' or 'SDR'),
        '当前处理 / Current processing    ' .. (out['processing-path'] or hdr_path),
        'HDR210 映射色域 / HDR210 mapping gamut    ' .. (out['mapping-primaries'] or '—'),
        '分屏 mpv 处理目标 / Native split target    ' ..
            (out['native-primaries'] or '—') .. ' · ' .. (out['native-transfer'] or '—'),
        '请求输出精度 / Requested precision    ' .. display(fields.output_bit_depth),
        '请求 RGB 电平 / Requested RGB levels    ' .. display(fields.output_levels),
        'D3D11 交换链 / Swap chain    ' .. surface .. ' · ' ..
            dxgi_label(dxgi_spaces, out['swapchain-color-space'], missing),
        '呈现量化精度 / Quantization    ' .. (bits and bits > 0 and (bits .. ' bit') or '—'),
        'Windows 桌面链路 / Windows desktop display path    ' ..
            (bpc and bpc > 0 and (bpc .. ' bpc · ') or '') ..
            dxgi_label(dxgi_spaces, out['monitor-color-space'], missing),
        '交换链元数据 / Swap chain metadata    ' .. (out['metadata-state'] or missing),
    }
    if hdr_fallback then rows[#rows+1] = hdr_fallback end
    if out['signal-fallback'] and out['signal-fallback'] ~= '' then
        rows[#rows+1] = out['signal-fallback']
    end
    if not reference_output then
        local source = mp.get_property_native('video-dec-params')
        if application(fields.output_bit_depth, out, nil, source) == 'unavailable' then
            rows[#rows + 1] = '交换链不支持请求的量化精度 / Requested precision unavailable'
        end
        if application(fields.output_levels, out, nil, source) == 'unavailable' then
            rows[#rows + 1] = '交换链未接受请求的 RGB 电平 / Requested RGB levels unavailable'
        end
        if not out.mapped and hdr_path ~= 'passthrough' then
            rows[#rows + 1] = '等待 HDR210 呈现 / Waiting for HDR210 presentation'
        elseif out['hdr-requested'] and out['swapchain-color-space'] ~= 12 and out['swapchain-color-space'] ~= 14 then
            rows[#rows + 1] = '交换链未协商到 HDR10 PQ / HDR10 PQ unavailable on this swap chain'
        end
    end
    return rows
end

local function gamma_status()
    if not state.gamma_enable then return '关闭 / Off' end
    if reference_output then return '固定 SDR 参考输出 / Fixed SDR reference output' end
    local out = mp.get_property_native('hdr210-output') or {}
    if out['gamma-applied'] then return '已应用至 HDR210 SDR 画面 / Applied to HDR210 SDR image' end
    local space = out['swapchain-color-space']
    if space == 12 or space == 14 or space == 1 then
        return 'HDR 保持原信号编码 / HDR signal encoding retained'
    end
    return '等待 HDR210 SDR 呈现 / Waiting for HDR210 SDR presentation'
end

local function choose_profile(back)
    local opened_revision = revision
    local current, options = profiles.current(), profiles.list()
    local items, selected = {}, nil
    for index, profile in ipairs(options) do
        items[index] = profile_title(profile) .. '    ' .. profile.filename
        if profile.id == current.id then selected = index end
    end
    request_input(input.select, {
        prompt='画质配置 / Picture profile', items=items, default_item=selected,
    }, function(index)
        if opened_revision ~= revision then
            mp.osd_message('当前配置已更新，请重新选择 / Profile changed; reopen the list', 4)
            return back()
        end
        local ok, err = select_profile(options[index].id)
        if not ok then
            mp.msg.error(tostring(err))
            mp.osd_message('画质配置切换失败 / Could not switch profile', 4)
        end
        back()
    end, back)
end

local function save_profile_as(back)
    local opened_revision = revision
    request_input(input.get, {prompt='另存为画质配置 / Save as picture profile',
                              default_text=profiles.current().name .. ' 副本'}, function(name)
        if opened_revision ~= revision then
            mp.osd_message('当前配置已更新，请重新打开另存 / Profile changed; reopen Save as', 4)
            return back()
        end
        local id = string.format('p-%08x%08x%08x', utils.getpid(),
                                 math.floor(mp.get_time() * 1000) % 2^32, revision)
        local ok, err = create_profile(id, name)
        if not ok then
            mp.osd_message('无法另存画质配置 / Could not save as · ' .. tostring(err), 4)
        end
        back()
    end, back)
end

local function status_rows()
    local info = mp.get_property_native('user-data/hdr210') or {}
    local p = mp.get_property_native('video-dec-params') or {}
    local out = mp.get_property_native('video-out-params') or {}
    local target = mp.get_property_native('video-target-params') or {}
    local signal = target.primaries and target.gamma and (target.primaries .. ' / ' .. target.gamma) or '未报告'
    local r = mp.get_property_number('display-fps')
    local w, h = mp.get_property_number('display-width'), mp.get_property_number('display-height')
    local monitor = w and h and (w .. ' × ' .. h .. (r and string.format(' @ %.3g Hz', r) or '')) or '未报告'
    local profile = profiles.current()
    return {
        '播放状态    ' .. (info.status or '等待视频'),
        '画质配置 / Picture profile    ' .. profile_title(profile) .. '    ' .. profile.filename,
        mapping.label .. '    ' .. display(mapping),
        '渲染路径（配置）    ' .. display(fields.tone_mapping_mode),
        '显示峰值亮度（配置）    ' .. display(fields.peak),
        '输入尺寸    ' .. (p.w and p.h and p.w .. ' × ' .. p.h or '等待视频'),
        '滤镜输出尺寸（配置）    ' .. dimensions(),
        '视频输出尺寸（播放器报告）    ' .. (out.w and out.h and out.w .. ' × ' .. out.h or '未报告'),
        'SDR 信号 Gamma / SDR signal Gamma    ' .. (reference_output and state.gamma or 2.2),
        '显示校准 Gamma / Calibration Gamma    ' .. calibration_gamma(),
        '额外 Gamma 处理 / Gamma processing    ' .. gamma_status(),
        '当前显示器    ' .. monitor,
        '呈现色彩空间    ' .. signal,
        '呈现格式    ' .. (target.pixelformat or '未报告'),
    }
end

local output_bit_depths = {
    rgba8 = '8 位', bgra8 = '8 位', rgb10_a2 = '10 位', rgb10a2 = '10 位',
    rgba16f = '16 位浮点',
}

local function native_mpv_value(key, missing)
    -- Fixed SDR reference output saves player options before changing the shared output.
    local value = restore[key]
    if value == nil then value = mp.get_property_native(key) end
    if value == nil or value == '' then return missing or '未报告' end
    if type(value) == 'boolean' then return value and 'yes' or 'no' end
    return tostring(value)
end

local function native_mpv_output_rows()
    local peak = native_mpv_value('target-peak')
    if tonumber(peak) then peak = peak .. ' nit' end
    local format = native_mpv_value('d3d11-output-format')
    local depth = output_bit_depths[format] or (format == 'auto' and 'Auto' or '未报告')
    local rows = {
        '目标峰值    ' .. peak,
        '目标色域（容器原色）    ' .. native_mpv_value('target-prim'),
        '色域限制    ' .. native_mpv_value('target-gamut', '未设置'),
        '传输曲线    ' .. native_mpv_value('target-trc'),
        '色彩空间提示    ' .. native_mpv_value('target-colorspace-hint') ..
            ' / ' .. native_mpv_value('target-colorspace-hint-mode'),
        'D3D11 输出色彩空间    ' .. native_mpv_value('d3d11-output-csp'),
        'D3D11 输出格式    ' .. format,
        '输出位深（按配置格式）    ' .. depth,
        'RGB 范围    ' .. native_mpv_value('video-output-levels'),
    }

    local target = mp.get_property_native('video-target-params')
    local video = mp.get_property_native('video-dec-params')
    if video and target and target.pixelformat and (target.w or 0) > 0 and (not active or is_demo()) then
        local actual_format = target.pixelformat
        local actual_depth = output_bit_depths[actual_format]
        local actual_peak = target['max-luma']
        rows[#rows + 1] = '当前交换链    ' .. actual_format .. (actual_depth and ' / ' .. actual_depth or '')
        rows[#rows + 1] = '当前呈现    ' .. (target.primaries or '未报告') .. ' / ' ..
            (target.gamma or '未报告') .. ' / ' .. (target.colorlevels or '未报告') ..
            (actual_peak and actual_peak > 0 and string.format(' / %.3g nit', actual_peak) or '')
    end
    return rows
end

local function copy_config()
    local ok, err = mp.set_property('clipboard/text', utils.format_json(saved_values))
    if ok then
        mp.osd_message('已复制当前 HDR210 配置 / HDR210 configuration copied', 3)
    else
        mp.msg.error(tostring(err))
        mp.osd_message('复制失败：剪贴板不可用 / Clipboard unavailable', 3)
    end
end

local function section(page)
    return {page=page}
end

local contrast_limits = {
    label='斜率范围 / Slope limits', keys={'contrast_limit_min', 'contrast_limit_max'},
    value=function() return state.contrast_limit_min .. '–' .. state.contrast_limit_max .. '%' end,
}

local pages = {
    main = {'设置 / Settings', {
        'mapping_mode', section('compare'), section('devices'), section('hdr_pages'),
        section('scaling'), section('rendering'), section('advanced'), section('remote'),
    }},
    devices = {'设备 / Devices', {
        section('properties'), section('calibration'), section('gamma'),
    }},
    properties = {'设备属性 / properties', {
        'output_levels', 'output_bit_depth',
        {label='当前交换链与显示器 / Current swap chain and monitor ›', rows=device_rows},
    }},
    calibration = {'色彩校准 / calibration', {
        'calibration_mode', 'calibration.prim', 'calibration_curve', 'ictcp_degamma',
        {label='映射实际使用色域 / Mapping gamut', value=presented_gamut},
        {label='映射实际使用 Gamma / Mapping Gamma', value=calibration_gamma},
    }},
    gamma = {'颜色与 Gamma / color & gamma', {
        'display_saturation_delta', 'hue_degrees', 'gamma_enable', 'gamma_transfer', 'gamma_target_value',
        {label='当前处理 / Current processing', value=gamma_status},
    }},
    hdr_pages = {'HDR配置 / HDR configuration', {
        section('hdr'), section('hdr_brightness'), section('hdr_highlights'), section('hdr_temporal'),
    }},
    hdr = {'基础 / Basic', {
        'hdr.mode', 'hdr.output', 'hdr.metadata',
        {label='输出状态 / Output status ›', rows=device_rows},
        'peak', {key='baked_in_desat', v5=true}, {key='highlight_sat', v5=true},
        {key='hdr_highlight_recovery', v5=true}, 'hdr_highlight_recovery_strength',
    }},
    hdr_brightness = {'动态亮度 / Dynamic', {'controller_target_multiplier'}},
    hdr_highlights = {'高光 / Highlights', {
        section('contrast'), {key='shadow_recovery', v5=true},
    }},
    contrast = {'对比度恢复 / contrast recovery', {
        'contrast_recovery', 'contrast_limit_enabled', contrast_limits,
    }},
    hdr_temporal = {'场景 / 时域 / Scene / temporal', {
        'shadow_adaptive', 'shadow_adaptive_percent', 'shadow_adaptive_nits',
    }},
    scaling = {'缩放算法 / Scaling algorithms', {section('down')}},
    down = {'图像下采样 / image downscaling', {
        'luma_down', 'luma_down_linear', 'luma_down_antiring', 'ssim_antibloat',
    }},
    rendering = {'渲染 / Rendering', {section('smooth_motion'), section('dither')}},
    smooth_motion = {'平滑运动 / smooth motion', {'smooth_motion_enabled', 'smooth_motion_mode'}},
    dither = {'抖动量化 / dithering', {'finalstep'}},
    advanced = {'HDR210 扩展与验证 / Extensions and diagnostics', {
        'tone_mapping_mode', 'measure_peak', 'controller_base', 'controller_minimum',
        'source_peak_limit', 'controller_temporal_ms', 'saturation_delta', 'contrast_limit_enabled',
        contrast_limits,
        'native_work_4k', 'follow_window',
        'gamma',
        {label='滤镜输出尺寸 / Filter output size', value=dimensions, keys={'native_out_w', 'native_out_h'}},
        section('native_hdr'),
    }},
    native_hdr = {'HDR210 数值档位 / Native value diagnostics', {
        'baked_in_desat', 'highlight_sat', 'hdr_highlight_recovery', 'contrast_recovery', 'shadow_recovery',
    }},
    remote = {'开启远程调试服务 / Remote debugging service', {
        {label='服务端口 / Port', edit=edit_remote_port, value=function()
            local _, port = profiles.remote_options()
            return tostring(port)
        end},
        {label='服务开关 / Service switch', value=remote.status, action=toggle_remote},
    }},
    compare = {'预设配置与播放状态 / Preset configuration and playback status', {
        {label='画质配置 / Picture profile', edit=choose_profile,
         value=function() return profile_title(profiles.current()) end},
        {label='另存当前画质配置 / Save picture profile as', edit=save_profile_as},
        {label='当前播放状态 / Playback status ›', rows=status_rows},
        {label='原生 mpv 输出配置 / Native mpv output configuration ›', rows=native_mpv_output_rows},
        {label='复制当前 HDR210 配置 / Copy current HDR210 configuration', action=copy_config},
    }},
}

local function readonly(title, rows, back, selected)
    table.insert(rows, '‹ 返回')
    request_input(input.select, {prompt=title, items=rows, default_item=selected}, function(i)
        if i == #rows then return back() end
        table.remove(rows)
        readonly(title, rows, back, i)
    end, back)
end

local function menu(id, back, selected)
    local page = pages[id]
    if not page then
        mp.osd_message('不支持的 HDR210 菜单 / Unsupported HDR210 menu', 3)
        return
    end
    local items, dimmed = {}, {}
    local opened_revision = revision
    local out = mp.get_property_native('hdr210-output') or {}
    local source = mp.get_property_native('video-dec-params')
    local live = live_filter()
    for i, row in ipairs(page[2]) do
        dimmed[i] = false
        if type(row) == 'string' then row = {key=row} end
        local field = fields[row.key]
        if field then
            local reason = condition(row.key)
            local result, actual = application(field, out, live, source, reason)
            dimmed[i] = reason ~= nil
            items[i] = field_title(field) .. '    ' .. display(field, row.v5) ..
                (reason and '（' .. reason .. '）' or
                 result == 'inactive' and '（当前未生效 / Inactive）' or
                 result == 'unavailable' and '（当前不可用 / Unavailable）' or
                 result == 'applied' and actual ~= nil and '（实际 / Actual ' .. tostring(actual) .. '）' or '')
            if result == 'configured' and actual ~= nil then
                items[i] = items[i] .. '（滤镜 / Filter ' .. tostring(actual) .. '）'
            end
        elseif row.page then
            items[i] = pages[row.page][1] .. ' ›'
        else
            items[i] = row.label .. (row.value and '    ' .. row.value() or '')
        end
    end
    if back then table.insert(items, '‹ 返回') end
    request_input(input.select, {prompt='madVR HDR210 · ' .. page[1], items=items,
        dimmed_items=dimmed, default_item=selected},
        function(i)
            if opened_revision ~= revision then
                mp.osd_message('当前配置已更新 / Profile changed', 3)
                return menu(id, back, i)
            end
            local row = page[2][i]
            if not row then return back() end
            if type(row) == 'string' then row = {key=row} end
            local function reopen() menu(id, back, i) end
            local key = row.key or row.keys and row.keys[1]
            local reason = key and condition(key)
            if reason then
                mp.osd_message('不生效 / Inactive · ' .. reason, 3)
            elseif row.page then
                return menu(row.page, reopen)
            elseif row.rows then
                return readonly(row.label, row.rows(), reopen)
            elseif row.keys or row.key then
                return edit_fields(row.keys or {row.key}, reopen, row.v5)
            elseif row.edit then
                return row.edit(reopen)
            elseif row.action then
                row.action()
            end
            reopen()
        end, back)
end

local menu_aliases = {all='main', mapping='hdr', display='properties', highlights='hdr_highlights',
                      color='gamma', output='properties', recovery='hdr_highlights', highlight='hdr',
                      hdradv='hdr_pages', shadow='hdr_highlights'}
mp.add_hook('on_preloaded', 10, function()
    if native_dv_required(nil) then
        native_dv_fallback()
        return
    end
    local policy = state['hdr.mode']
    if reference_output or state.mapping_mode ~= 'madvr' or
        (policy ~= hdr_auto and policy ~= hdr_pass) or
        mp.get_property('vo') ~= 'gpu-next' or mp.get_property('gpu-api') ~= 'd3d11' or
        mp.get_property_native('options/hdr210-signal') == nil then return end
    -- The VO checks the actual source and display before the first draw.
    -- Decoder observation then selects the SDR fallback filter if required.
    starting_passthrough = true
    apply_options({
        ['hdr210-signal']='passthrough',
        ['hdr210-send-metadata']=state['hdr.metadata'] and 'yes' or 'no',
        ['hdr210-output-bits']=state.output_bit_depth == 0 and 'auto' or tostring(state.output_bit_depth),
        ['hdr210-output-levels']=levels[state.output_levels],
    })
end)
mp.observe_property('video-dec-params', 'native', apply)
mp.observe_property('current-tracks/video/dolby-vision-profile', 'number', apply)
mp.observe_property('current-tracks/video/dolby-vision-layered', 'bool', apply)
mp.observe_property('current-tracks/video/dolby-vision-el-declared', 'bool', apply)
mp.observe_property('current-tracks/video/dolby-vision-rpu-declared', 'bool', apply)
for _, key in ipairs({'dolby-vision-layered-source', 'dolby-vision-el-associated',
                     'dolby-vision-bl-parsed-metadata', 'dolby-vision-bl-rpu-buffer',
                     'dolby-vision-el-parsed-metadata', 'dolby-vision-el-rpu-buffer'}) do
    mp.observe_property('video-frame-info/' .. key, 'bool', function(_, value)
        -- Only newly observed positive evidence needs to trigger a decision.
        if value == true and not native_dv_active then apply() end
    end)
end
mp.register_event('start-file', function()
    clear()
    layered_dv_latched, other_dv_latched, native_dv_active = false, false, false
    starting_passthrough, rejected = false, nil
end)
mp.observe_property('current-vo', 'string', apply)
mp.add_periodic_timer(0.5, function()
    local out = mp.get_property_native('hdr210-output')
    if dovi_active then
        local status = dovi_status(out, mp.get_property_native('video-out-params'))
        if status ~= playback_status then publish(status) end
    end
    if reference_output or state.mapping_mode == 'mpv' or
        (state['hdr.mode'] == hdr_shader and not state['hdr.output']) then return end
    local capable = out and out['hdr10-capable'] == true or false
    if capable ~= display_capability or mapped_hdr_rejected(out) ~= swapchain_hdr_rejected then
        apply()
    end
end)
mp.register_event('end-file', function()
    clear()
    layered_dv_latched, other_dv_latched, native_dv_active = false, false, false
    starting_passthrough, rejected = false, nil
    publish('等待视频')
end)
mp.register_script_message('menu', function(group) menu(menu_aliases[group] or group or 'main') end)
mp.register_script_message('mapping-mode', function() edit_fields({'mapping_mode'}) end)
mp.register_script_message('toggle', function()
    edit('mapping_mode', state.mapping_mode == 'mpv' and 'madvr' or 'mpv')
end)
mp.register_script_message('demo', toggle_demo)
mp.register_script_message('status', function()
    local info = mp.get_property_native('user-data/hdr210') or {}
    mp.osd_message((info.status or '等待视频') .. '  ·  ' .. state.peak .. ' nit', 4)
end)
mp.register_script_message('set', function(key, value)
    local field = fields[key]
    if key == 'enabled' then
        if value == 'true' or value == 'false' then
            edit('mapping_mode', value == 'true' and 'madvr' or 'mpv')
        end
    elseif field and field.kind == 'choice' then
        edit(key, value)
    elseif field and field.kind == 'boolean' then
        if value == 'true' or value == 'false' then edit(key, value == 'true') end
    else
        edit(key, tonumber(value))
    end
end)
mp.add_key_binding('Ctrl+Alt+h', 'hdr210-menu', function() menu('main') end)
mp.add_key_binding('Ctrl+Alt+d', 'hdr210-demo', toggle_demo)
remote.update(profiles.remote_options())

local divider_property = 'hdr210-demo-divider-x'
local drag_offset, last_drag_x
local function move_divider(_, mouse)
    if not drag_offset or not mouse or not mouse.x then return end
    local x = mouse.x + drag_offset
    if x == last_drag_x then return end
    last_drag_x = x
    mp.set_property_number(divider_property, x)
end

local function stop_drag()
    if drag_offset then mp.unobserve_property(move_divider) end
    drag_offset, last_drag_x = nil, nil
end

mp.add_key_binding(nil, 'hdr210-divider-drag', function(key)
    if key.canceled or key.event == 'up' then
        stop_drag()
    elseif key.event == 'down' then
        stop_drag()
        local x = mp.get_property_number(divider_property)
        local mouse = mp.get_property_native('mouse-pos')
        if x and mouse and mouse.x then
            drag_offset, last_drag_x = x - mouse.x, x
            mp.observe_property('mouse-pos', 'native', move_divider)
        end
    end
end, {complex=true})

mp.set_key_bindings({
    {'MBTN_LEFT', 'script-binding hdr210/hdr210-divider-drag'},
    {'MBTN_LEFT_DBL', 'ignore'},
    {'MOUSE_MOVE', 'ignore'},
}, 'hdr210_demo_divider', 'force')
mp.register_event('end-file', stop_drag)
mp.observe_property('focused', 'bool', function(_, focused)
    if focused == false then stop_drag() end
end)
