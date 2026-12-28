// SPDX-License-Identifier: GPL-2.0-or-later
#if !defined(KODI_EXACT_SAMPLE_LIVE) || KODI_EXACT_SAMPLE_LIVE
#error hardware dispatch prohibited in integrated shadow
#endif
#include "../tvled-v8-p6-owner-session.h"
#include "controller.h"
namespace ow=tvled_v8::p6_owner_session;
#include "prepared-stream.h"
#include "candidate-pin.h"
#define wmain frozen_realowner_not_public
#include "realowner-stream-fixed-drs.inc"
#undef wmain
#include "p1-joint-realhost.h"
#include "p1-supervisor-observer.h"
#include "p1-native-observer-bridge.h"
#include "p1-entry-gate.h"
#include "p1-entry-kodi.inc"
#include "p1-trial-optical-owner.inc"
#include "p1-trial-optical-runtime.inc"
bool submit_exact(ID3D11Device*,ID3D11Texture2D*,void*,int(*)(void*)){return false;}
template class p1film::KodiOwnerHost<DX::CDolbyVisionOutput,DX::DeviceResources>;
namespace p1kodi_get{
namespace og=tvled_p1::supervision::observer;
static std::optional<og::Captured> original;static std::wstring owner_image;
bool start(Reading& r)noexcept{try{
 if(original)return false;
 owner_image.resize(32768);DWORD n=GetModuleFileNameW(nullptr,owner_image.data(),DWORD(owner_image.size()));if(!n||n>=owner_image.size())return false;owner_image.resize(n);
 auto got=og::capture_original(owner_image);if(!got)return false;original=*got;
 r={got->target,og::canonical_state(got->state),got->begin_ms,got->end_ms};return true;
 }catch(...){return false;}}
static bool read(Reading&r,bool live)noexcept{try{
 if(!original)return false;auto s=og::sample(original->state,original->target,owner_image);
 bool ok=live?s.carrier_valid(original->target):s.ordinary_exact(original->target,og::canonical_state(original->state));
 if(!ok||!s.fresh(GetTickCount64()))return false;r={s.target,s.state,s.begin_ms,s.end_ms};return true;
 }catch(...){return false;}}
bool fresh_ordinary(Reading&r)noexcept{return read(r,false);}
bool fresh_ready_sdr(Reading&r)noexcept{try{
 if(!original)return false;const auto begin=GetTickCount64();if(!og::profile_gate(owner_image))return false;
 auto a=og::raw_read_only(),b=og::raw_read_only();
 if(!a||!b||a->target!=original->target||b->target!=original->target||!sameComplete(a->state,b->state)||
    !readyCarrier(b->state,original->state)||!og::profile_gate(owner_image))return false;
 auto now=GetTickCount64();if(now<begin||now-begin>tvled_p1::supervision::max_sample_age_ms)return false;
 r={original->target,og::canonical_state(b->state),begin,now};return true;
 }catch(...){return false;}}
Observation classify_hdr_origin()noexcept{try{
 if(!original||!original->state.hdrUser||!normalHDR(original->state))return {};
 auto begin=GetTickCount64();if(!og::profile_gate(owner_image))return {};
 auto a=og::raw_read_only(),b=og::raw_read_only();
 if(!a||!b||a->target!=original->target||b->target!=original->target||
    !sameComplete(a->state,b->state)||!og::profile_gate(owner_image))return {};
 auto end=GetTickCount64();if(end<begin||end-begin>tvled_p1::supervision::max_sample_age_ms)return {};
 auto phase=Observed::unknown;auto actual=og::classify(b->state,original->state);
 if(actual==og::Mode::ordinary&&sameComplete(b->state,original->state))phase=Observed::origin;
 else if(actual==og::Mode::ordinary&&readyCarrier(b->state,original->state))phase=Observed::ready_sdr;
 else if(actual==og::Mode::carrier)phase=Observed::tagged_carrier;
 if(phase==Observed::unknown)return {};
 auto state=og::canonical_state(b->state);if(!tvled_p1::supervision::nonzero(state))return {};
 return {phase,{original->target,state,begin,end}};
 }catch(...){return {};}}
// A coordinator may defer a single renewal while upstream executes Kodi's
// genuine HDR422 -> HDR RGB8 -> SDR RGB8+WCG -> ready SDR sequence. Never
// issue a grant for either transient. The prior grant/deadline is not extended.
PrepTransient known_prepare_only(Reading* recovery_sample)noexcept{try{
 if(!original||!original->state.hdrUser||!normalHDR(original->state))return PrepTransient::unknown;
 const auto begin=GetTickCount64();if(!og::profile_gate(owner_image))return PrepTransient::unknown;
 auto a=og::raw_read_only(),b=og::raw_read_only();
 if(!a||!b||a->target!=original->target||b->target!=a->target||
    !sameComplete(a->state,b->state)||!og::profile_gate(owner_image)||!fixedLink(b->state).fixed()||
    og::classify(b->state,original->state)!=og::Mode::ordinary||!sameTargetTiming(b->state,original->state)||
    !rgb8(b->state)||b->state.osEncoding!=DISPLAYCONFIG_COLOR_ENCODING_RGB||b->state.osBpc!=8)return PrepTransient::unknown;
 const auto now=GetTickCount64();
 if(now<begin||now-begin>tvled_p1::supervision::max_sample_age_ms)return PrepTransient::unknown;
 auto phase=PrepTransient::unknown;
 if(normalHDR(b->state))phase=PrepTransient::hdr_rgb8;
 else if(normalSDR(b->state)&&b->state.wcgUser&&b->state.wcgSupported&&!b->state.policyLimited)phase=PrepTransient::sdr_wcg;
 if(recovery_sample&&phase!=PrepTransient::unknown)*recovery_sample={b->target,og::canonical_state(b->state),begin,now};
 return phase;
 }catch(...){return PrepTransient::unknown;}}
bool fresh_carrier(Reading&r)noexcept{return read(r,true);}
}



#if defined(YU_P1_EXPLICIT_TRIAL_CANDIDATE) && YU_P1_EXPLICIT_TRIAL_CANDIDATE
#include "p1-trial-native-role.inc"
int run_explicit_p1_role(int argc,wchar_t**v){p1trial::NativeRole role;return tvled_p1::supervision::native::role_entry(argc,v,role);}
#endif
