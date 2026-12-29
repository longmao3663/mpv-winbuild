// SPDX-License-Identifier: GPL-2.0-or-later
// A distinct controlled candidate. Never upgrades the tested V9 or the
// compile-only P1 candidate. No window or playback from plain arguments.
#include "p1-native-observer-bridge.h"
#include "p1-trial-supervise.h"
#include "p1-app-trial-native.h"
#include "p1-trial-release.h"
#include "p1-app-preflight-native.h"
#include "p1-supervisor-native-transport.h"
#include <cstdio>
#include <cwchar>

#if defined(YU_P1_SAME_SOURCE_QA)
#if defined(YU_P1_PINNED_RELEASE) || !defined(KODI_EXACT_SAMPLE_LIVE) || KODI_EXACT_SAMPLE_LIVE
#error The same-source QA trial cannot dispatch physical roles or join a signed release
#endif
#include "p1-shadow-audio-pin.h"
#include "p1-audio-session.h"
static int same_source_audio_audit(){
 candidate_pin::Guard guard; UniqueAudioRuntime unique;
 // The build generates a small silent WAV as the exact immutable diagnostic
 // sample. No endpoint is named, and both VO and AO are explicitly null.
 if(!guard.verify(true,true)||!unique.load())return 66;
 namespace au=tvled_p1_audio;
 au::Session audio;
 if(!audio.open(p1app::utf8(candidate_pin::film_path),au::Sink::Null,false)){
  printf("audio open: %s\n",audio.error().c_str());return 67;
 }
 const auto until=GetTickCount64()+8000;
 while(!audio.loaded()&&GetTickCount64()<until){
  if(audio.poll()==au::Phase::Failed){printf("audio load: %s\n",audio.error().c_str());return 68;}
  Sleep(2);
 }
 if(!audio.loaded()||!audio.pause(false))return 69;
 bool observed=false;
 while(GetTickCount64()<until){
  auto phase=audio.poll();
  if(phase==au::Phase::Failed){printf("audio playback: %s\n",audio.error().c_str());return 70;}
  if(phase==au::Phase::Eof){
   printf("same-source P1 null audio EOF=%d physical=false\n",int(observed));return observed?0:71;
  }
  if(audio.output_status()==au::AOStatus::Pcm&&audio.output().ao=="null")observed=true;
  Sleep(2);
 }
 return 72;
}
#endif
#if defined(YU_P1_CB1_MASTER) && !defined(YU_P1_PINNED_RELEASE)
#include "p1-title-test.inc"
static int audit_master(){
 candidate_pin::Guard sdk;if(!sdk.verify(true,false))return 66;
#ifdef YU_P1_SAME_SOURCE_QA
 // This isolated QA fixture is generated from a known synthetic P7 sample.
 // Retain an immutable read handle before reusing the original Master audit.
 #include "p1-master-audit-pin.inc"
 if(!qa_master_available)return 64;
 candidate_pin::Held fixture(CreateFileW(qa_master_path,GENERIC_READ,FILE_SHARE_READ,nullptr,
                OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
 LARGE_INTEGER length{};BY_HANDLE_FILE_INFORMATION info{};
 if(fixture.h==INVALID_HANDLE_VALUE||!candidate_pin::expected_path(fixture.h,qa_master_path)||
    !GetFileInformationByHandle(fixture.h,&info)||(info.dwFileAttributes&FILE_ATTRIBUTE_REPARSE_POINT)||
    !GetFileSizeEx(fixture.h,&length)||uint64_t(length.QuadPart)!=qa_master_bytes||
    !candidate_pin::digest(fixture.h,0,qa_master_bytes,qa_master_sha))return 66;
 const auto master_fixture=p1app::utf8(qa_master_path);
 const auto* source_path=master_fixture.c_str();
#else
 const auto* source_path=R"(D:\tvled-workspace\br_dev_dv\qa\v9-core15\master\fel23976.mp4)";
#endif
 Microsoft::WRL::ComPtr<ID3D11Device> device;
 if(FAILED(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_HARDWARE,nullptr,D3D11_CREATE_DEVICE_VIDEO_SUPPORT,
     nullptr,0,D3D11_SDK_VERSION,&device,nullptr,nullptr)))return 67;
 for(unsigned epoch=1;epoch<=2;epoch++){
  P1MasterGpu master;
  if(!master.open(device.Get(),epoch)){printf("master open error %lu\n",GetLastError());return 68;}
  p1_video_request req{source_path,device.Get(),
      epoch==1?0:83000,epoch,10000,&master,[](void*)->int{return P1_CONTINUE;},
      [](void* opaque,unsigned e,AVFrame* b,AVFrame* el,int64_t us,int64_t)->int{
       auto& gpu=*static_cast<P1MasterGpu*>(opaque);
       auto start=GetTickCount64();
       auto t=gpu.render(e,b,el,us,[]{return true;});
       if(!t||gpu.commit(e+1,us)){puts("master render/epoch failed");return P1_SINK_ERROR;}
       D3D11_TEXTURE2D_DESC desc{};t->GetDesc(&desc);
       if(desc.Width!=3840||desc.Height!=2160||desc.Format!=DXGI_FORMAT_B8G8R8A8_UNORM||
          !(desc.BindFlags&D3D11_BIND_RENDER_TARGET)||!gpu.commit(e,us)){printf("commit/descriptor failed %u %u %u %u\n",desc.Width,desc.Height,unsigned(desc.Format),desc.BindFlags);return P1_SINK_ERROR;}
       printf("epoch=%u pts=%lld DM=%u render_ms=%llu\n",e,us,gpu.packets,GetTickCount64()-start);
       return P1_CONTINUE;
      }};
  p1_video_receipt r{};auto status=p1_video_run(&req,&r);
  printf("offline status=%d line=%d pairs=%llu physical=false\n",int(status),r.line,r.pairs);
  if(status!=P1_EOF||r.pairs!=(epoch==1?6:4))return 69;
 }
 return 0;
}
#endif
int run_explicit_p1_role(int,wchar_t**);
int run_kodi_exit_helper(int,wchar_t**)noexcept;
int wmain(int argc,wchar_t** v){
#if defined(YU_P1_SAME_SOURCE_QA)
 // Compile and link the real trial roles below, but this QA binary admits
 // only the verified null-AO test and the original nonphysical descriptor.
 // In particular, never dispatch owner/helper/preflight or read the display.
 if(argc==2&&!wcscmp(v[1],L"--p1-same-source-audio-offscreen"))return same_source_audio_audit();
 #ifdef YU_P1_CB1_MASTER
 if(argc==2&&!wcscmp(v[1],L"--p1-same-source-master-offscreen"))return audit_master();
 #endif
 if(argc!=2||wcscmp(v[1],L"--p1-trial-describe-json"))return 64;
#endif
 // Same early dispatch as xbmc/platform/win32/WinMain.cpp. No normal
 // player, renderer or playback IPC is initialized in either Kodi helper.
 if(argc>1&&!wcscmp(v[1],L"--dv-exit-helper")){
#ifdef YU_P1_PINNED_RELEASE
  return run_kodi_exit_helper(argc,v);
#else
  return 64;
#endif
 }
#if defined(YU_P1_CB1_MASTER) && !defined(YU_P1_PINNED_RELEASE)
 if(argc==2&&!wcscmp(v[1],L"--p1-title-offscreen"))return audit_title();
 if(argc==4&&!wcscmp(v[1],L"--p1-disc-offscreen"))return audit_disc(v[2],v[3]);
 if(argc==2&&!wcscmp(v[1],L"--p1-master-offscreen"))return audit_master();
 if(argc==2&&!wcscmp(v[1],L"--p1-display-audit")){
  p1kodi_get::Reading live{};bool ok=p1kodi_get::start(live);
  p1kodi_get::describe_display();
  printf("baseline=%d pending=%d setters=0\n",int(ok),int(p1trial::unresolved_playback_journal(live.target,live.state)));
  return ok?0:65;
 }
#endif
 if(argc>1&&!wcscmp(v[1],L"--p1-app-preflight-role-v1"))return p1preflight::role_entry(argc,v);
 if(argc==6&&!wcscmp(v[1],L"--p1-app-preflight-session-v2")){
  auto media=p1app::make_media(p1app::utf8(v[2]),p1app::utf8(v[3]),p1app::utf8(v[4]));if(!media)return 64;
  auto verified=p1releaseauth::verify(false);if(!verified){puts("{\"healthy\":false,\"reason\":\"signed_release_invalid\",\"physical_admission\":false,\"setters\":0}");return 65;}
  if(!p1releaseauth::bind_leaf(*verified,v[5])){
    puts("{\"healthy\":false,\"reason\":\"session_folder_invalid\",\"physical_admission\":false,\"setters\":0}");return 65;
  }
  return p1preflight::serve(verified->pins,*media);
 }
 if(argc==5&&!wcscmp(v[1],L"--p1-source-probe-v2")){
  auto media=p1app::make_media(p1app::utf8(v[2]),p1app::utf8(v[3]),p1app::utf8(v[4]));if(!media)return 64;
  auto verified=p1releaseauth::verify(false);if(!verified)return 65;
  // Suppress pinned SDK and demux diagnostics in the single canonical result.
  p1app::Handle out;if(!DuplicateHandle(GetCurrentProcess(),GetStdHandle(STD_OUTPUT_HANDLE),GetCurrentProcess(),&out.h,0,FALSE,DUPLICATE_SAME_ACCESS))return 65;FILE* silent=nullptr;
  if(!out.ok()||freopen_s(&silent,"NUL","w",stdout))return 65;
  candidate_pin::Guard runtime;
  if(!runtime.verify(true,false))return 65;
  auto bd=LoadLibraryExW((std::wstring(candidate_pin::runtime_path)+L"\\libbluray-4.dll").c_str(),nullptr,
     LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR|LOAD_LIBRARY_SEARCH_SYSTEM32|LOAD_LIBRARY_SEARCH_USER_DIRS);
  if(!bd)return 65;
  std::string reason;auto source=p1media::open(*media,reason);
  auto line=std::string("{\"schema\":2,\"kind\":\"p1-source-probe\",\"physical\":false,\"eligible\":")+
      (source?"true":"false")+",\"reason\":\""+(source?"ok":reason)+"\"}\n";
  FreeLibrary(bd);return p1app::write_exact(out.h,line.data(),DWORD(line.size()))?0:65;
 }
 if(argc==2&&!wcscmp(v[1],L"--p1-release-signature-selftest")){
  std::vector<uint8_t> raw,sig;auto q=std::filesystem::path(p1releaseauth::qa);
  auto h=p1releaseauth::read_locked(q/L"p1-signing-fixture.bin",raw,1024);
  auto sh=p1releaseauth::read_locked(q/L"p1-signing-fixture.sig",sig,64);
  if(!h.ok()||!sh.ok()||!p1releaseauth::standard_verify(p1releaseauth::release_public_xy,raw,sig))return 65;
  auto wrong=raw;wrong[0]^=1;if(p1releaseauth::standard_verify(p1releaseauth::release_public_xy,wrong,sig))return 66;
  sig[0]^=1;if(p1releaseauth::standard_verify(p1releaseauth::release_public_xy,raw,sig))return 67;
  puts("Standard .NET ECDSA P-256/CNG signature: valid fixture accepted, altered manifest and altered signature rejected. No physical operation.");return 0;
 }
 if(argc==2&&(!wcscmp(v[1],L"--p1-release-verify")||!wcscmp(v[1],L"--p1-release-staging-verify"))){
   auto verified=p1releaseauth::verify(false,!wcscmp(v[1],L"--p1-release-staging-verify"));
   printf("{\"release_verified\":%s,\"code_files\":%zu,\"physical_authority\":false}\n",verified?"true":"false",verified?verified->code_count:0);
   return verified?0:65;
 }
 if(argc>1&&!wcscmp(v[1],L"--p1-app-trial-inherited-v1")){
  auto verified=p1releaseauth::verify(false);if(!verified)return 65;
  auto outer=p1app::AppOuter::open(argc,v,verified->pins);if(!outer)return 65;
  p1kodi_get::Reading start{};
  if(!p1kodi_get::start(start)||start.target!=outer->scope().key.target||start.state!=outer->scope().key.baseline)return 65;
  auto outcome=p1trial::supervise(outer->scope(),*outer);return outcome.code;
 }
 if(argc>1&&(!wcscmp(v[1],L"--p1-native-shadow-role")||!wcscmp(v[1],L"--p1-native-trial-role")))return run_explicit_p1_role(argc,v);
 if(argc==2&&!wcscmp(v[1],L"--p1-trial-describe-json")){
  puts("{\"schema\":1,\"kind\":\"p1-optical-trial\",\"default_armed\":false,\"play_from_cli\":false,\"physical_admission\":false,\"source_contract\":\"local-p7-fel-v2\",\"limit_seconds\":21600,\"baseline\":\"hdr10-ycbcr422-limited-12-or-sdr-rgb-full-8\",\"requires_new_leaf\":true,\"requires_real_sink\":true,\"actual_hdmi_verified\":false}");
  return 0;
 }
 if(argc==2&&!wcscmp(v[1],L"--p1-trial-preflight-json")){
  p1kodi_get::Reading initial{},fresh{};const bool ok=p1kodi_get::start(initial)&&p1kodi_get::fresh_ordinary(fresh)&&
    initial.target==fresh.target&&initial.state==fresh.state&&p1kodi_get::classify_hdr_origin().phase==p1kodi_get::Observed::origin;
  printf("{\"display_baseline_readable\":%s,\"endpoint_checked\":false,\"joint_preflight\":false,\"physical_admission\":false,\"setters\":0}\n",ok?"true":"false");
  return ok?0:65;
 }
 return 64;
}
