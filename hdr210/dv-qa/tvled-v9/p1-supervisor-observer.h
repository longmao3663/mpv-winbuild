// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
// Include only *after* pinned generated Kodi owner TU, with v9 fixed-DRS
// adapter. Re-use original *read-only* types/functions. No display setters.
#include "p1-supervisor-lease.h"
#include <cwctype>
#include <type_traits>
namespace tvled_p1::supervision::observer {
enum class Mode:uint8_t {unknown,ordinary,carrier,stale};
struct Snapshot {
    Digest target{},state{};
    Mode mode{Mode::unknown};
    uint64_t begin_ms{},end_ms{};
    bool physical_picture_confirmed{false};
    bool ready_sdr{};
    bool ordinary_exact(const Digest& expected_target,const Digest& original)const noexcept {
        return mode==Mode::ordinary&&target==expected_target&&state==original;
    }
    bool ready_sdr_valid(const Digest& expected_target)const noexcept {
        return mode==Mode::ordinary&&ready_sdr&&target==expected_target&&nonzero(state);
    }
    bool carrier_valid(const Digest& expected_target)const noexcept {
        return mode==Mode::carrier&&target==expected_target&&nonzero(state);
    }
    bool fresh(uint64_t now)const noexcept {
        return mode!=Mode::unknown&&mode!=Mode::stale&&begin_ms&&
           begin_ms<=end_ms&&end_ms<=now&&now-begin_ms<=max_sample_age_ms;
    }
};
struct Canonical {
    std::vector<uint8_t> bytes;
    void n(uint64_t x){for(unsigned i=0;i<8;++i){bytes.push_back(uint8_t(x));x>>=8;}}
    void raw(const void* p,size_t count){auto src=static_cast<const uint8_t*>(p);bytes.insert(bytes.end(),src,src+count);}
    void text(std::wstring_view s){n(s.size());for(auto c:s)n(static_cast<uint32_t>(std::towlower(c)));}
    Digest hash()const{
        Digest d{};if(!ow::sha256(bytes.data(),bytes.size(),d))return {};return d;
    }
};
// Equivalent to frozen host sameComplete/matchBaseline/equalTimingStrict;
// intentionally ignore driver structs' padding except mastering_display_data
// where original uses exact memcmp of the same zero-initialized field.
inline Digest canonical_state(const CompleteState& s) {
    Canonical c;c.n(0x50314f42535631ULL);
    auto& b=s.nv;auto& t=b.timing;auto& h=b.hdr;auto& g=b.color.data;
    c.n(b.id);
    c.n(t.HVisible);c.n(t.HBorder);c.n(t.HFrontPorch);c.n(t.HSyncWidth);c.n(t.HTotal);c.n(t.HSyncPol);
    c.n(t.VVisible);c.n(t.VBorder);c.n(t.VFrontPorch);c.n(t.VSyncWidth);c.n(t.VTotal);c.n(t.VSyncPol);
    c.n(t.interlaced);c.n(t.pclk);c.n(t.etc.status);c.n(t.etc.rrx1k);c.n(t.etc.flag);
    c.n(h.hdrMode);c.n(h.hdrColorFormat);c.n(h.hdrDynamicRange);c.n(h.hdrBpc);c.n(h.static_metadata_descriptor_id);
    c.raw(&h.mastering_display_data,sizeof h.mastering_display_data);
    c.n(g.colorFormat);c.n(g.dynamicRange);c.n(g.bpc);c.n(g.colorimetry);c.n(g.depth);c.n(g.colorSelectionPolicy);
    c.n(s.acMode);c.n(s.hdrUser);c.n(s.wcgUser);c.n(s.osEncoding);c.n(s.osBpc);c.n(s.outputMode);
    c.n(s.vrrPossible);c.n(s.vrrActive);c.n(s.wcgSupported);c.n(s.policyLimited);c.n(s.vrrEnabled);c.n(s.vrrRequested);
    return c.hash();
}
inline Digest canonical_target(LUID luid,UINT windows_id,NvU32 driver_id,std::wstring_view gdi,std::wstring_view monitor_path){
    if(!driver_id||gdi.empty()||monitor_path.empty())return {};
    Canonical c;c.n(0x50315441524731ULL);c.n(luid.LowPart);c.n(uint32_t(luid.HighPart));c.n(windows_id);c.n(driver_id);
    c.text(gdi);c.text(monitor_path);return c.hash();
}
inline bool same_geometry(const NV_TIMING& candidate,const NV_TIMING& origin)noexcept {
    auto compare=candidate;
    // Kodi may alter top bits and low status tag; no other timing fields
    // (pixel clock/front porch/polarity/Hz/flags) are permitted to drift.
    compare.etc.status=origin.etc.status;
    return equalTimingStrict(compare,origin);
}
inline bool ready_sdr_state(const CompleteState& s,const CompleteState& original)noexcept {
    return fixedLink(s).fixed()&&s.nv.id==original.nv.id&&same_geometry(s.nv.timing,original.nv.timing)&&
        (s.nv.timing.etc.status&0xffff)!=DOLBY_VISION_TIMING_STATUS&&normalSDR(s)&&
        !s.hdrUser&&!s.wcgUser&&s.acMode==DISPLAYCONFIG_ADVANCED_COLOR_MODE_SDR&&
        rgb8(s)&&s.osEncoding==DISPLAYCONFIG_COLOR_ENCODING_RGB&&s.osBpc==8;
}
inline bool admissible_origin(const CompleteState& s)noexcept {
    if((s.nv.timing.etc.status&0xffff)==DOLBY_VISION_TIMING_STATUS)return false;
    return testOrigin(s)||ready_sdr_state(s,s);
}
// Timing alone permits waiting or rollback only.
inline bool tagged_sdr_only(const CompleteState& s,const CompleteState& original)noexcept {
    if((s.nv.timing.etc.status&0xffff)!=DOLBY_VISION_TIMING_STATUS)return false;
    auto untagged=s;
    untagged.nv.timing.etc.status=original.nv.timing.etc.status;
    return ready_sdr_state(untagged,original);
}
inline Mode classify(const CompleteState& s,const CompleteState& original)noexcept {
    if(!fixedLink(s).fixed()||s.nv.id!=original.nv.id||!same_geometry(s.nv.timing,original.nv.timing))return Mode::unknown;
    const bool tag=(s.nv.timing.etc.status&0xffff)==DOLBY_VISION_TIMING_STATUS;
    if(!tag&&s.nv.hdr.hdrMode!=NV_HDR_MODE_DOLBY_VISION){
        return (normalHDR(s)||normalSDR(s))?Mode::ordinary:Mode::unknown;
    }
    // Explicit conjunction: mode7 and a tagged, exact fixed timing; SDR
    // alone, or stale mode7 on an ordinary timing, never imply TV-led.
    const auto& h=s.nv.hdr;
    if(tag&&h.hdrMode==NV_HDR_MODE_DOLBY_VISION&&h.hdrColorFormat==NV_COLOR_FORMAT_RGB&&
       h.hdrDynamicRange==NV_DYNAMIC_RANGE_VESA&&h.hdrBpc==NV_BPC_8&&
       !s.hdrUser&&!s.wcgUser&&s.acMode==DISPLAYCONFIG_ADVANCED_COLOR_MODE_SDR&&
       s.outputMode==NV_DISPLAY_OUTPUT_MODE_SDR&&rgb8(s)&&s.osEncoding==DISPLAYCONFIG_COLOR_ENCODING_RGB&&
       s.osBpc==8)return Mode::carrier;
    return Mode::unknown;
}
struct Captured {CompleteState state{};Digest target{};uint64_t begin_ms{},end_ms{};};
inline Digest get_target(NvU32 id){
    DISPLAYCONFIG_PATH_INFO p{};DISPLAYCONFIG_MODE_INFO m{};
    if(!fixedhost::ownedPath(p,m)||!fixedhost::currentFixedMode())return {};
    DISPLAYCONFIG_TARGET_DEVICE_NAME t{};
    t.header={DISPLAYCONFIG_DEVICE_INFO_GET_TARGET_NAME,sizeof t,p.targetInfo.adapterId,p.targetInfo.id};
    if(DisplayConfigGetDeviceInfo(&t.header)!=ERROR_SUCCESS)return {};
    const auto len=wcsnlen_s(t.monitorDevicePath,std::size(t.monitorDevicePath));
    if(!len||len>=std::size(t.monitorDevicePath))return {};
    return canonical_target(p.targetInfo.adapterId,p.targetInfo.id,id,fixedhost::gdi,{t.monitorDevicePath,len});
}
inline std::optional<Captured> raw_read_only(){
    if(!fixedhost::bound&&!fixedhost::bind())return {};
    if(!fixedhost::currentFixedMode())return {};
    const auto id=OpenDisplay(fixedhost::gdi,false);if(!id)return {};
    struct Unload {~Unload(){NvAPI_Unload();}} unload;
    const auto target=get_target(*id);
    if(!nonzero(target))return {};
    auto hdr=GetHdr(*id);auto col=GetColour(*id);auto timing=GetTiming(*id,NV_TIMING_OVERRIDE_CURRENT);
    if(!hdr||!col||!timing)return {};
    auto mode=GetActiveDisplay(fixedhost::gdi);
    if(!mode.hdmi||!mode.format||!IsMovieTiming(*timing,*mode.format))return {};
    DISPLAYCONFIG_PATH_INFO p{};DISPLAYCONFIG_MODE_INFO m{};
    if(!fixedhost::ownedPath(p,m))return {};
    DISPLAYCONFIG_GET_ADVANCED_COLOR_INFO_2 ac{};
    ac.header={DISPLAYCONFIG_DEVICE_INFO_GET_ADVANCED_COLOR_INFO_2,sizeof ac,p.targetInfo.adapterId,p.targetInfo.id};
    if(DisplayConfigGetDeviceInfo(&ac.header)!=ERROR_SUCCESS||!ac.highDynamicRangeSupported)return {};
    NV_DISPLAY_OUTPUT_MODE out{};NV_GET_VRR_INFO vr{};vr.version=NV_GET_VRR_INFO_VER;
    if(NvAPI_Disp_GetOutputMode(*id,&out)!=NVAPI_OK||NvAPI_Disp_GetVRRInfo(*id,&vr)!=NVAPI_OK)return {};
    if(get_target(*id)!=target)return {};
    CompleteState s{Baseline{*id,*hdr,*col,*timing},uint32_t(ac.activeColorMode),
        uint32_t(ac.highDynamicRangeUserEnabled),uint32_t(ac.wideColorUserEnabled),uint32_t(ac.colorEncoding),ac.bitsPerColorChannel,
        uint32_t(out),uint32_t(vr.bIsVRRPossible),uint32_t(vr.bIsDisplayInVRRMode),uint32_t(ac.wideColorSupported),
        uint32_t(ac.advancedColorLimitedByPolicy),uint32_t(vr.bIsVRREnabled),uint32_t(vr.bIsVRRRequested)};
    return Captured{s,target};
}
// Validate the actual owner's pinned absolute image, NOT the observer's
// own process name. Does not write profiles or interpret -160/zero as global off.
inline bool profile_gate(std::wstring_view pinned_owner){
    NvAPI_UnicodeString exe{},name{},self{};
    if(pinned_owner.empty()||pinned_owner.size()>=std::size(self)||
       !std::filesystem::path(pinned_owner).is_absolute())return false;
    std::wstring path(pinned_owner);
    CopyDrsString(exe,L"kodi.exe");CopyDrsString(name,FIXED_REFRESH_PROFILE);CopyDrsString(self,path.c_str());
    if(NvAPI_Initialize()!=NVAPI_OK)return false;
    NvDRSSessionHandle session{};
    bool good=false;
    if(NvAPI_DRS_CreateSession(&session)==NVAPI_OK){
        if(NvAPI_DRS_LoadSettings(session)==NVAPI_OK){
            NvDRSProfileHandle profile{},named{},base{},own{};NVDRS_APPLICATION a{};a.version=NVDRS_APPLICATION_VER;
            const auto kodi_rc=NvAPI_DRS_FindApplicationByName(session,exe,&profile,&a);
            const auto name_rc=NvAPI_DRS_FindProfileByName(session,name,&named);
            a={};a.version=NVDRS_APPLICATION_VER;
            const auto owner_rc=NvAPI_DRS_FindApplicationByName(session,self,&own,&a);
            if(kodi_rc==NVAPI_EXECUTABLE_NOT_FOUND&&name_rc==NVAPI_PROFILE_NOT_FOUND&&
               owner_rc==NVAPI_EXECUTABLE_NOT_FOUND&&NvAPI_DRS_GetBaseProfile(session,&base)==NVAPI_OK){
                NVDRS_SETTING setting{};setting.version=NVDRS_SETTING_VER;
                const auto rc=NvAPI_DRS_GetSetting(session,base,VRR_MODE_ID,&setting);
                good=rc==NVAPI_SETTING_NOT_FOUND||(rc==NVAPI_OK&&setting.settingType==NVDRS_DWORD_TYPE&&
                   (setting.u32CurrentValue==VRR_MODE_FULLSCREEN_ONLY||setting.u32CurrentValue==VRR_MODE_FULLSCREEN_AND_WINDOWED));
            }
        }
        if(NvAPI_DRS_DestroySession(session)!=NVAPI_OK)good=false;
    }
    if(NvAPI_Unload()!=NVAPI_OK)good=false;
    return good;
}
// No GET polls on the media thread. Dedicated verified process invokes
// capture via its own finite observer challenge; hung GET produces no ACK.
// There are no state resets or automatic retries here.
template<class Read,class Now>
Snapshot collect(const CompleteState& original,const Digest& target,const Read& read,const Now& clock){
    Snapshot out;out.begin_ms=clock();
    auto a=read();if(!a)return out;
    auto b=read();out.end_ms=clock();
    if(out.end_ms<out.begin_ms||out.end_ms-out.begin_ms>max_sample_age_ms){out.mode=Mode::stale;return out;}
    if(!b||!nonzero(target)||a->target!=target||b->target!=target||
       !sameComplete(a->state,b->state))return out;
    auto mode=classify(b->state,original);if(mode==Mode::unknown)return out;
    out.state=canonical_state(b->state);
    if(!nonzero(out.state))return Snapshot{};
    out.target=target;out.mode=mode;out.ready_sdr=mode==Mode::ordinary&&ready_sdr_state(b->state,original);return out;
}
// Original readComplete explicitly refuses tagged mode7. Use it for the
// baseline only; ensure complete raw-read agrees before trusting its digest.
inline std::optional<Captured> capture_original(std::wstring_view pinned_owner){
    const uint64_t begin=GetTickCount64();
    if(!profile_gate(pinned_owner))return {};
    auto ordinary=readComplete();if(!ordinary||!admissible_origin(*ordinary))return {};
    auto raw=raw_read_only();
    if(!raw||!sameComplete(*ordinary,raw->state)||!nonzero(raw->target)||!profile_gate(pinned_owner))return {};
    const uint64_t end=GetTickCount64();
    if(end<begin||end-begin>max_sample_age_ms)return {};
    raw->begin_ms=begin;raw->end_ms=end;
    return raw;
}
inline Snapshot sample(const CompleteState& original,const Digest& expected_target,std::wstring_view pinned_owner){
    auto read=[&]()->std::optional<Captured>{if(!profile_gate(pinned_owner))return {};return raw_read_only();};
    auto now=[](){return GetTickCount64();};
    return collect(original,expected_target,read,now);
}
} // namespace tvled_p1::supervision::observer
