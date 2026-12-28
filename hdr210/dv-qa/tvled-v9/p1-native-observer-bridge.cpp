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
Observation classify_hdr_origin(const tvled_p1::supervision::Nonce* session)noexcept{try{
 if(!original||!og::admissible_origin(original->state))return {};
 auto begin=GetTickCount64();if(!og::profile_gate(owner_image))return {};
 auto a=og::raw_read_only(),b=og::raw_read_only();
 if(!a||!b||a->target!=original->target||b->target!=original->target||
    !sameComplete(a->state,b->state)||!og::profile_gate(owner_image))return {};
 auto end=GetTickCount64();if(end<begin||end-begin>tvled_p1::supervision::max_sample_age_ms)return {};
 auto phase=Observed::unknown;auto actual=og::classify(b->state,original->state);
 if(actual==og::Mode::ordinary&&sameComplete(b->state,original->state)){
   phase=Observed::origin;
   if(session&&!original->state.hdrUser&&readyCarrier(b->state,original->state)){
     auto file=std::filesystem::path(p1trial::approved_root)/(L"p1-hdmi-"+p1trial::nonce_hex(*session))/L"p1-sdr-ready.marker";
     auto flags=GetFileAttributesW(file.c_str());
     if(flags!=INVALID_FILE_ATTRIBUTES){
       if(flags&(FILE_ATTRIBUTE_REPARSE_POINT|FILE_ATTRIBUTE_DIRECTORY))return {};
       phase=Observed::ready_sdr;
     }else if(GetLastError()!=ERROR_FILE_NOT_FOUND)return {};
   }
 }
 else if(original->state.hdrUser&&actual==og::Mode::ordinary&&readyCarrier(b->state,original->state))phase=Observed::ready_sdr;
 else if(actual==og::Mode::carrier)phase=Observed::tagged_carrier;
 if(phase==Observed::unknown)return {};
 auto state=og::canonical_state(b->state);if(!tvled_p1::supervision::nonzero(state))return {};
 return {phase,{original->target,state,begin,end}};
 }catch(...){return {};}}
// A coordinator may defer a single renewal while upstream executes Kodi's
// genuine HDR422 -> HDR RGB8 -> SDR RGB8+WCG -> ready SDR sequence. Never
// issue a grant for either transient. The prior grant/deadline is not extended.
PrepTransient known_prepare_only(Reading* recovery_sample)noexcept{try{
 if(!original||!og::admissible_origin(original->state))return PrepTransient::unknown;
 const auto begin=GetTickCount64();if(!og::profile_gate(owner_image))return PrepTransient::unknown;
 auto a=og::raw_read_only(),b=og::raw_read_only();
 if(!a||!b||a->target!=original->target||b->target!=a->target||
    !sameComplete(a->state,b->state)||!og::profile_gate(owner_image)||!fixedLink(b->state).fixed()||
    !rgb8(b->state)||b->state.osEncoding!=DISPLAYCONFIG_COLOR_ENCODING_RGB||b->state.osBpc!=8)return PrepTransient::unknown;
 const auto now=GetTickCount64();
 if(now<begin||now-begin>tvled_p1::supervision::max_sample_age_ms)return PrepTransient::unknown;
 auto phase=PrepTransient::unknown;
 if(og::tagged_sdr_only(b->state,original->state))phase=PrepTransient::tagged_sdr;
 else if(og::classify(b->state,original->state)!=og::Mode::ordinary||
         !sameTargetTiming(b->state,original->state))return PrepTransient::unknown;
 else if(normalHDR(b->state))phase=PrepTransient::hdr_rgb8;
 else if(normalSDR(b->state)&&b->state.wcgUser&&b->state.wcgSupported&&!b->state.policyLimited)phase=PrepTransient::sdr_wcg;
 if(recovery_sample&&phase!=PrepTransient::unknown)*recovery_sample={b->target,og::canonical_state(b->state),begin,now};
 return phase;
 }catch(...){return PrepTransient::unknown;}}
void describe_display()noexcept{
 try{
  DISPLAYCONFIG_PATH_INFO p{};DISPLAYCONFIG_MODE_INFO m{};std::wstring name;
  if(!fixedhost::queryPath(p,m,name)){puts("P1 GET: no single active HDMI path");return;}
  const auto& size=m.targetMode.targetVideoSignalInfo.activeSize;
  printf("P1 GET: %ux%u %.4fHz expected=3840x2160 %.4fHz\n",size.cx,size.cy,fixedhost::rate(p),fixedhost::fps);
  if(!fixedhost::bound&&!fixedhost::bind())return;
  auto s=og::raw_read_only();if(!s){puts("P1 GET: timing, output or VRR unavailable");return;}
  const auto& a=s->state;
  printf("P1 GET: HDR=%u WCG=%u encoding=%u bpc=%u driver_mode=%d timing=%x fixed=%d origin=%d DRS=%d\n",
         a.hdrUser,a.wcgUser,a.osEncoding,a.osBpc,int(a.nv.hdr.hdrMode),a.nv.timing.etc.status,
         int(fixedLink(a).fixed()),int(og::admissible_origin(a)),int(og::profile_gate(owner_image)));
 }catch(...){puts("P1 GET failed");}
}
bool fresh_carrier(Reading&r)noexcept{return read(r,true);}
}



#if defined(YU_P1_EXPLICIT_TRIAL_CANDIDATE) && YU_P1_EXPLICIT_TRIAL_CANDIDATE
#include "p1-trial-native-role.inc"
// Only host binding here. Both helper processes, NVAPI calls and their
// ordering belong to the original Kodi CDolbyVisionOutput implementation.
int run_kodi_exit_helper(int argc,wchar_t** argv)noexcept{try{
 const auto leaf=L"p1-hdmi-"+env(L"KODI_EXACT_SAMPLE_TOKEN");
 if(!p1trial::leaf_ok(leaf))return 64;
 fixedhost::dataPath=std::filesystem::path(p1trial::approved_root)/leaf;
 H dir(CreateFileW(fixedhost::dataPath.c_str(),FILE_LIST_DIRECTORY|FILE_READ_ATTRIBUTES,
   FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_EXISTING,FILE_FLAG_BACKUP_SEMANTICS|FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
 if(dir.h==INVALID_HANDLE_VALUE||!p1trial::valid_path_handle(dir.h,fixedhost::dataPath.wstring()))return 64;
 const auto lease=getLease(true);
 if(!lease||!validateHelperArguments(argc,argv,*lease)||!authorizedCleanupHelper(*lease,argc==4))return 64;
 // Bind to the original connector even during timing rollback. The desktop
 // refresh may already have changed, so do not require a movie timing here.
 DiskHdrStart saved{};DWORD bytes{};
 H f(CreateFileW(hdrStartPath().c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
 DISPLAYCONFIG_PATH_INFO path{};DISPLAYCONFIG_MODE_INFO mode{};std::wstring gdi;
 if(f.h==INVALID_HANDLE_VALUE||!ReadFile(f.h,&saved,sizeof(saved),&bytes,nullptr)||bytes!=sizeof(saved)||
    saved.version!=1||saved.size!=sizeof(saved)||saved.state.nv.id!=lease->id||
    !fixedhost::queryPath(path,mode,gdi)||path.targetInfo.id!=saved.target||
    path.targetInfo.adapterId.LowPart!=saved.luid.LowPart||path.targetInfo.adapterId.HighPart!=saved.luid.HighPart)return 64;
 auto id=OpenDisplay(gdi,false);if(!id)return 64;
 NvAPI_Unload();
 if(*id!=lease->id||!authorizedCleanupHelper(*lease,argc==4))return 64;
 fixedhost::openEvidence(argc==4?L"partner":L"helper");
 auto rc=DX::CDolbyVisionOutput::RunExitHelper();
 fixedhost::note(std::format("Kodi exit helper rc={}",rc.value_or(64)));
 return rc.value_or(64);
}catch(...){return 64;}}
int run_explicit_p1_role(int argc,wchar_t**v){p1trial::NativeRole role;return tvled_p1::supervision::native::role_entry(argc,v,role);}
#endif
