// SPDX-License-Identifier: GPL-2.0-or-later
#include "controller.h"
#include "movie-bridge.h"
#include "exact.inc"
#if KODI_EXACT_SAMPLE_LIVE
#error Physical backend prohibited
#endif
namespace {
// In-memory device model only. No SetWindow, Enable, PrepareColour or Present.
struct Model {
    CompleteState origin{},current{};
    DrsProbe drs{};
    bool claimed{},temporary{};
};
static_assert(sizeof(Model)<=sizeof(Snapshot) && std::is_trivially_copyable_v<Model>);
void wcg_only(CompleteState& state,bool value){
    state.wcgUser=value;
    if(!state.hdrUser)
        state.acMode=value?DISPLAYCONFIG_ADVANCED_COLOR_MODE_WCG:DISPLAYCONFIG_ADVANCED_COLOR_MODE_SDR;
}
Model load_model(const Snapshot& s){
    Model m{};
    memcpy(&m,s.data,sizeof m);
    return m;
}
DX::CDolbyVisionOutput output;
CompleteState desktop(bool hdr,bool wcg){
    CompleteState s{};
    auto& t=s.nv.timing;
    t.HVisible=3840;t.VVisible=2160;t.HTotal=5500;t.VTotal=2250;
    t.HFrontPorch=1276;t.HSyncWidth=88;t.VFrontPorch=8;t.VSyncWidth=10;
    t.pclk=29670;t.etc.rrx1k=23976;t.etc.status=0x17401b03;
    s.nv.id=17;s.hdrUser=hdr;s.wcgUser=wcg;s.wcgSupported=1;
    s.acMode=hdr?DISPLAYCONFIG_ADVANCED_COLOR_MODE_HDR:
        wcg?DISPLAYCONFIG_ADVANCED_COLOR_MODE_WCG:DISPLAYCONFIG_ADVANCED_COLOR_MODE_SDR;
    s.osEncoding=hdr?DISPLAYCONFIG_COLOR_ENCODING_YCBCR422:DISPLAYCONFIG_COLOR_ENCODING_RGB;
    s.osBpc=hdr?12:8;
    s.outputMode=hdr?NV_DISPLAY_OUTPUT_MODE_HDR10:NV_DISPLAY_OUTPUT_MODE_SDR;
    auto& h=s.nv.hdr;auto& c=s.nv.color.data;
    h.hdrMode=hdr?NV_HDR_MODE_UHDA:NV_HDR_MODE_OFF;
    c.colorFormat=h.hdrColorFormat=hdr?NV_COLOR_FORMAT_YUV422:NV_COLOR_FORMAT_RGB;
    c.dynamicRange=h.hdrDynamicRange=hdr?NV_DYNAMIC_RANGE_CEA:NV_DYNAMIC_RANGE_VESA;
    h.hdrBpc=c.bpc=hdr?NV_BPC_12:NV_BPC_8;
    if(hdr)c.colorimetry=NV_COLOR_COLORIMETRY_BT2020YCC;
    c.colorSelectionPolicy=NV_COLOR_SELECTION_POLICY_USER;
    return s;
}
}
bool begin_exact(Snapshot& s,bool hdr,bool wcg,Fault f){
    if(output.IsCandidate()||fixedhost::offlineMode)return false;
    auto rate=FormatFor(3840,2160,30000./1001);
    if(!rate||rate->pclk!=29670||rate->hTotal!=4400||FormatFor(3840,2160,30.0))return false;
    Model m{};
    m.drs={f!=Fault::unknown,false,f!=Fault::app,f!=Fault::profile,false};
    if(!eligibleDrs(m.drs,true))return false;
    m.origin=desktop(hdr,wcg);
    if(f==Fault::timing)++m.origin.nv.timing.HFrontPorch;
    fixedhost::offlineMode=true;fixedhost::hz=fixedhost::fps;
    fixedhost::dv_setting=fixedhost::adjust_refresh=true;
    auto mode=output.SelectedMode(3840,2160,fixedhost::fps);
    auto fmt=FormatFor(mode.width,mode.height,mode.refresh);
    m.current=desktop(false,wcg);
    bool claimed=false;
    auto action=decideWcg(true,true,m.origin.wcgSupported,m.origin.policyLimited,wcg,false);
    if(!fmt||!IsMovieTiming(m.origin.nv.timing,*fmt)||!output.IsAllowedBySettings()||
       !(hdr?hdr42212Exact(m.origin):normalSDR(m.origin))||
       !applyWcgDecision(action,[&]{return !std::exchange(claimed,true);},
         [&](bool v){wcg_only(m.current,v);return true;},[&]{return !m.current.wcgUser;})||
       !readyCarrier(m.current,m.origin)){
        fixedhost::offlineMode=fixedhost::dv_setting=fixedhost::adjust_refresh=false;
        return false;
    }
    m.temporary=true;m.drs={true,false,false,false,true};
    memcpy(s.data,&m,sizeof m);
    output.SetCandidate(true,fixedhost::fps,3840,2160);
    return output.IsCandidate()&&!output.IsActive();
}
// Compile the real hand-off against the pinned reference types without exposing
// an executable entry. /OPT:REF strips this unreferenced instantiation.
template struct v9movie::OriginalOwnerMovie<DX::CDolbyVisionOutput,DX::DeviceResources,bool(*)()>;
bool submit_exact(ID3D11Device* device,ID3D11Texture2D* frame,void* ctx,int(*alive)(void*)){
    if(output.IsActive()||output.UsesCarrierSwapChain())return false;
    return v9movie::deliver(output,device,frame,[&]{return alive(ctx)!=0;},
        [](auto& c){return c.IsCandidate()&&!c.IsActive()&&!c.UsesCarrierSwapChain();});
}
bool stop_exact(Snapshot& s,Fault f){
    if(!output.IsCandidate())return false;
    output.Reset();
    Model m=load_model(s);
    // Emulate a driver changing WCG on Reset. Restore mode/colour before WCG.
    auto& cur=m.current;
    cur=desktop(m.origin.hdrUser,m.origin.hdrUser?!m.origin.wcgUser:false);
    if(f==Fault::drift)cur.nv.timing.etc.status++;
    if(f==Fault::stale)cur.nv.hdr.hdrMode=NV_HDR_MODE_DOLBY_VISION;
    if(f==Fault::foreign)m.drs.ourExact=false;
    if(f==Fault::policy)cur.policyLimited=true;
    if(f==Fault::color)cur.nv.color.data.colorimetry=0;
    auto expected=cur;
    wcg_only(expected,m.origin.wcgUser);
    bool stable=m.temporary&&m.drs.valid&&m.drs.ourExact&&sameComplete(expected,m.origin);
    auto action=decideWcg(stable&&sameTargetTiming(cur,m.origin),normalSDR(cur)||normalHDR(cur),
                         cur.wcgSupported,cur.policyLimited,cur.wcgUser,m.origin.wcgUser);
    bool ok=applyWcgDecision(action,[&]{return !std::exchange(m.claimed,true);},
        [&](bool v){if(f!=Fault::readback)wcg_only(cur,v);return true;},
        [&]{return sameComplete(cur,m.origin);});
    ok=ok&&sameComplete(cur,m.origin)&&m.temporary&&m.drs.ourExact&&!output.IsCandidate();
    if(ok){m.drs={true,false,true,true,false};m.temporary=false;}
    memcpy(s.data,&m,sizeof m);
    fixedhost::offlineMode=fixedhost::dv_setting=fixedhost::adjust_refresh=false;
    return ok;
}
bool wcg_claimed(const Snapshot& s){return load_model(s).claimed;}
bool observed_exact(const Snapshot& first,const Snapshot& s){
    auto m=load_model(s);
    return sameComplete(load_model(first).origin,m.origin)&&!m.temporary&&eligibleDrs(m.drs,true)&&sameComplete(m.origin,m.current)&&
           (normalHDR(m.origin)||normalSDR(m.origin));
}
