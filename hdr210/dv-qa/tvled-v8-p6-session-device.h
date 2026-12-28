// SPDX-License-Identifier: GPL-2.0-or-later
// P6 timing experiment, including baseline HDR off/on only. No WCG, NV color, rendering,
// swapchain, FSE, custom mode persistence or registry operations.
#pragma once
#include <windows.h>
#include <nvapi.h>
#include <vector>
#include "tvled-v8-p6-native-timing.h"
#ifdef TVLED_P63_FAKE
#include "tvled-v8-p6-fake.h"
#else
#include "tvled-link-observer.inc"
#endif
namespace tvled_v8::p6_session_device {
using namespace tvled_v8;
inline bool full_read_ok(const obs::Result&r){
    auto calls=[](const obs::Calls&c){return c.active_paths==1&&c.sizes==0&&c.paths==0&&
        c.source_name==0&&c.target_name==0&&c.display_id==0;};
    return r.init==NVAPI_OK&&(!r.unload||r.unload==NVAPI_OK)&&r.reason.empty()&&
           calls(r.first)&&calls(r.last)&&p6::complete(r.link);
}
inline bool sony_target(const HdmiLinkState&s){
    if(!p6::complete(s))return false;
    std::string path=s.identity.value->path;
    for(auto&c:path)if(c>='a'&&c<='z')c=char(c-'a'+'A');
    return s.identity.value->hdmi&&path.find("SNYB905")!=std::string::npos;
}
#if !defined(TVLED_P63_FAKE)
struct NvSession {
    NvAPI_Status rc=NvAPI_Initialize();
    NvSession()=default;NvSession(const NvSession&)=delete;NvSession&operator=(const NvSession&)=delete;
    ~NvSession(){if(rc==NVAPI_OK)NvAPI_Unload();}
    bool ok()const{return rc==NVAPI_OK;}
};
class TimingOnlyDevice {
    NvSession nv;
    HdmiLinkState baseline_;
    NV_CUSTOM_DISPLAY recipe_{};
    bool prepared_{},trial_attempted_{},success_known_{},revert_attempted_{};
    uint64_t owner_thread_{};
    bool owned()const{return nv.ok()&&owner_thread_&&GetCurrentThreadId()==owner_thread_;}
    bool current_target(const HdmiLinkState&exact)const{
        auto read=obs::capture(true);
        return sony_target(read.link)&&full_read_ok(read)&&p6::exact_snapshot(read.link,exact);
    }
    bool build_recipe(){
        const auto display=baseline_.identity.value->nv_id;
        NV_TIMING_INPUT query{};query.version=NV_TIMING_INPUT_VER;query.type=NV_TIMING_OVERRIDE_CURRENT;
        NV_TIMING t{};
        if(NvAPI_DISP_GetTiming(display,&query,&t)!=NVAPI_OK||t.HVisible!=3840||t.VVisible!=2160||
           t.HTotal!=5500||t.VTotal!=2250||t.HFrontPorch!=1276||t.VFrontPorch!=8||
           t.HSyncWidth!=88||t.VSyncWidth!=10||t.HBorder||t.VBorder||t.HSyncPol||t.VSyncPol||
           t.interlaced||t.pclk!=29670||t.etc.rrx1k!=23976||t.etc.rr!=24||
           t.etc.aspect!=0x100009||t.etc.rep!=1||t.etc.flag)return false;
        recipe_={};recipe_.version=NV_CUSTOM_DISPLAY_VER;
        recipe_.width=t.HVisible;recipe_.height=t.VVisible;recipe_.depth=32;
        recipe_.colorFormat=NV_FORMAT_A8R8G8B8;recipe_.srcPartition={0,0,1,1};
        recipe_.xRatio=1;recipe_.yRatio=1;
        // Only documented public fields from actual CURRENT GET; never
        // replay empirical timing.status/name or private HDMI signal bits.
        auto &x=recipe_.timing;
        x.HVisible=t.HVisible;x.HBorder=t.HBorder;x.HFrontPorch=t.HFrontPorch;
        x.HSyncWidth=t.HSyncWidth;x.HTotal=t.HTotal;x.HSyncPol=t.HSyncPol;
        x.VVisible=t.VVisible;x.VBorder=t.VBorder;x.VFrontPorch=t.VFrontPorch;
        x.VSyncWidth=t.VSyncWidth;x.VTotal=t.VTotal;x.VSyncPol=t.VSyncPol;
        x.interlaced=t.interlaced;x.pclk=t.pclk;x.etc.rr=t.etc.rr;
        x.etc.rrx1k=t.etc.rrx1k;x.etc.aspect=t.etc.aspect;x.etc.rep=t.etc.rep;
        return true;
    }
public:
    TimingOnlyDevice():owner_thread_(GetCurrentThreadId()){}
    bool read_obs(obs::Result&out)const{
        if(!owned())return false;
        out=obs::capture(true);return full_read_ok(out)&&sony_target(out.link);
    }
    bool prepare(const HdmiLinkState&baseline){
        if(!owned()||prepared_||!sony_target(baseline)||
           !p6_native_timing::profile(baseline,p6_native_timing::Profile::ordinary)||
           !current_target(baseline))return false;
        baseline_=baseline;
        prepared_=build_recipe()&&current_target(baseline);
        return prepared_;
    }
    template<class Guard>std::optional<int> dispatch(p6_native_timing::Action action,
                                                        const HdmiLinkState&pre,const Guard&commit){
#if TVLED_P6_MANUAL_QUALIFIED
        using p6_native_timing::Action;
        if(!owned()||!current_target(pre))return std::nullopt;
        const auto&endpoint=*pre.identity.value;
        NvU32 id=endpoint.nv_id;
        if(action==Action::try_timing){
            if(!prepared_||trial_attempted_||!p6::exact_snapshot(baseline_,pre))return std::nullopt;
            auto value=recipe_;
            if(!commit())return std::nullopt;
            trial_attempted_=true;
            int rc=NvAPI_DISP_TryCustomDisplay(&id,1,&value);
            success_known_=rc==NVAPI_OK;return rc;
        }
        if(action==Action::revert_timing){
            if(!trial_attempted_||!success_known_||revert_attempted_||
               !p6_native_timing::trial_delta_only(baseline_,pre)||!commit())return std::nullopt;
            revert_attempted_=true;
            return NvAPI_DISP_RevertCustomDisplayTrial(&id,1);
        }
        DISPLAYCONFIG_SET_HDR_STATE r{};
        r.header.type=DISPLAYCONFIG_DEVICE_INFO_SET_HDR_STATE;r.header.size=sizeof(r);
        r.header.adapterId.HighPart=LONG(endpoint.adapter_hi);r.header.adapterId.LowPart=endpoint.adapter_lo;
        r.header.id=endpoint.target_id;r.enableHdr=action==Action::restore_hdr?1:0;
        if((action!=Action::restore_hdr&&action!=Action::hdr_off)||!commit())return std::nullopt;
        return static_cast<int>(DisplayConfigSetDeviceInfo(&r.header));
#else
        (void)action;(void)pre;(void)commit;return std::nullopt;
#endif
    }
};
#endif
}
