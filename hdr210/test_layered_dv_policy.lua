-- SPDX-License-Identifier: MIT
-- Run the full production script with deterministic mpv API mocks. No media,
-- GPU, config writes, remote service, or real playback is involved.
local script_path, menu_path, schema_path, mode, policy = table.unpack(arg)
local schema = assert(loadfile(schema_path))()
local native_loadfile, native_dofile = loadfile, dofile
local observers, events, hooks, messages = {}, {}, {}, {}
local options = {
    platform='windows', vo='gpu-next', ['current-vo']='gpu-next', ['gpu-api']='d3d11',
    ['options/hdr210-signal']='sdr', ['hdr210-signal']='sdr',
    ['hdr210-send-metadata']='no', ['hdr210-output-bits']='auto',
    ['hdr210-output-levels']='auto', ['hdr210-gamma-curve']='off',
    ['hdr210-target-gamma']='2.2', ['hdr210-calibration-gamma']='2.2',
    ['hdr210-output']={['hdr10-capable']=true},
}
local track = 'current-tracks/video/'
local frame = 'video-frame-info/'
local managed = false
local adds, removes, arms = 0, 0, 0
local function noop() end
local function record(container,key,fn)
    container[key] = container[key] or {}
    table.insert(container[key],fn)
end
local function trigger(container,key,value)
    for _,fn in ipairs(container[key] or {}) do fn(key,value) end
end
local mp = {
    msg={error=function(e) error(e) end,warn=noop,info=noop,verbose=noop},
    get_property_native=function(k,d) local v=options[k]; if v==nil then return d end;return v end,
    get_property=function(k,d) local v=options[k]; if v==nil then return d end;return v end,
    get_property_number=function(k,d) return tonumber(options[k]) or d end,
    get_time=function() return 0 end,
    get_opt=function() return nil end,
    find_config_file=function(k)
        if k=='hdr210/menu.json' then return menu_path end
        if k:find('profiles.lua',1,true) then return '__mock_profiles' end
        if k:find('remote.lua',1,true) then return '__mock_remote' end
    end,
    set_property_native=function(k,v) options[k]=v; return true end,
    set_property=function(k,v)
        options[k]=v
        if k=='hdr210-signal' and v=='passthrough' then arms=arms+1 end
        return true
    end,
    commandv=function(kind,action,spec)
        if kind=='vf' then
            if action=='add' then managed=true;adds=adds+1
            elseif action=='remove' then managed=false;removes=removes+1 end
        end
        return true
    end,
    observe_property=function(k,t,fn) record(observers,k,fn) end,
    register_event=function(k,fn) record(events,k,fn) end,
    add_hook=function(k,n,fn) record(hooks,k,fn) end,
    register_script_message=function(k,fn) messages[k]=fn end,
    add_periodic_timer=noop, add_key_binding=noop, set_key_bindings=noop,
    unobserve_property=noop, osd_message=noop
}
package.loaded.mp=mp
package.loaded['mp.input']={}
package.loaded['mp.utils']={parse_json=function() return schema end,getpid=function() return 1 end}
loadfile=function(path,...)
    if path=='__mock_profiles' then
        return function()
            return {current=function()return {default_peak=80}end,
                    load=function()return {mapping_mode=mode,['hdr.mode']=policy}end,
                    remote_options=function()return {}end}
        end
    end
    return native_loadfile(path,...)
end
dofile=function(path)
    if path=='__mock_remote' then
        return function()return {update=noop}end
    end
    return native_dofile(path)
end
native_dofile(script_path)
local function update(k,v) options[k]=v;trigger(observers,k,v)end
local function fresh(layered,profile)
    trigger(events,'end-file')
    for k in pairs(options) do
        if k:sub(1,#track)==track or k:sub(1,#frame)==frame then options[k]=nil end
    end
    options['video-dec-params']=nil
    options[track..'dolby-vision-layered']=layered
    options[track..'dolby-vision-profile']=profile
    trigger(events,'start-file')
    trigger(hooks,'on_preloaded')
end
local function frame_params(p5)
    return {pixelformat='d3d11',['hw-pixelformat']='p010',w=3840,h=2160,
            gamma='pq',primaries='bt.2020',colormatrix=p5 and 'dolbyvision' or 'bt.2020-ncl',
            ['chroma-location']='mpeg2/4/h264'}
end
local function native_state(context)
    local s=assert(options['user-data/hdr210'],context..': no published state')
    assert(s.mapping_mode==mode,context..': preference was changed')
    assert(s.effective_mapping_mode=='mpv',context..': incorrect effective mode')
    assert(s.active==false and s.hdr_path=='native' and s.demo==false,context..': native fallback is falsely active')
    assert(s.hdr_fallback and not managed,context..': missing native fallback')
    assert(options['hdr210-signal']=='sdr',context..': managed passthrough leaked')
end
-- Group-marked BL, no profile/config/RPU/EL: reject before any preloaded arm.
fresh(true,nil)
assert(adds==0 and arms==0,'known layered preload armed managed output')
update('video-dec-params',frame_params(false));native_state('initial plain PQ layer BL')
update(frame..'dolby-vision-el-associated',true)
native_state('associated enhancement arrived')
update(frame..'dolby-vision-el-associated',false)
update('video-dec-params',nil);native_state('seek without decoder/EL')
-- Deliberate temporary missing track properties. File latch must persist.
update(track..'dolby-vision-layered',nil)
update('video-dec-params',frame_params(false));native_state('seek after temporary missing properties')
assert(adds==0 and arms==0,'layered seek entered managed HDR')
-- EOF/start clears only the file policy, keeps saved selection, restores HDR10.
fresh(false,nil)
update('video-dec-params',frame_params(false))
local hdr=assert(options['user-data/hdr210'])
assert(hdr.mapping_mode==mode and hdr.effective_mapping_mode==mode)
if mode=='mpv' then assert(not managed and not hdr.active)
elseif mode=='madvr' and policy~='tone map HDR using pixel shaders' then
    assert(hdr.hdr_path=='passthrough' and not managed and arms>0,'ordinary HDR10 passthrough not restored')
else
    assert(managed and hdr.active,'ordinary HDR10 mapped mode not restored')
end
-- Force transition while ordinary HDR10 managed output is present.
update(track..'dolby-vision-layered',true)
native_state('late group provenance clears active route')
-- Explicit non-layered P5 is not blocked on its own RPU.
fresh(false,5)
options[frame..'dolby-vision-bl-parsed-metadata']=true
update('video-dec-params',frame_params(true))
local p5=assert(options['user-data/hdr210'])
assert(p5.effective_mapping_mode==mode and p5.mapping_mode==mode)
if mode~='mpv' then assert(p5.active and managed,'explicit P5 lost HDR210 route') end
-- Frame-only positive provenance is accepted as a fallback for an older
-- engine with unavailable track marker; once known, missing EL cannot reset.
fresh(nil,nil)
options[frame..'dolby-vision-layered-source']=true
update('video-dec-params',frame_params(false));native_state('frame layered provenance')
update(frame..'dolby-vision-layered-source',false)
update('video-dec-params',frame_params(false));native_state('frame layered seek')
-- Existing non-P5 profiles remain on the native path even without RPU.
fresh(false,8)
update('video-dec-params',frame_params(false));native_state('explicit non-P5 DV')
-- A real enhancement declaration takes precedence over a contradictory P5.
fresh(false,5)
update(track..'dolby-vision-el-declared',true)
update('video-dec-params',frame_params(true));native_state('declared enhancement forbids nominal P5')
print('PASS', mode, policy)
