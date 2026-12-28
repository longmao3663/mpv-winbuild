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
int run_explicit_p1_role(int,wchar_t**);
int wmain(int argc,wchar_t** v){
 if(argc>1&&!wcscmp(v[1],L"--p1-app-preflight-role-v1"))return p1preflight::role_entry(argc,v);
 if(argc==6&&!wcscmp(v[1],L"--p1-app-preflight-session-v2")){
  auto media=p1app::make_media(p1app::utf8(v[2]),p1app::utf8(v[3]),p1app::utf8(v[4]));if(!media)return 64;
  auto verified=p1releaseauth::verify(false);if(!verified){puts("{\"healthy\":false,\"reason\":\"signed_release_invalid\",\"physical_admission\":false,\"setters\":0}");return 65;}
  if(!p1releaseauth::bind_leaf(*verified,v[5])){
    puts(p1trial::unresolved_playback_journal()?"{\"healthy\":false,\"reason\":\"pending_journal\",\"physical_admission\":false,\"setters\":0}":"{\"healthy\":false,\"reason\":\"session_folder_invalid\",\"physical_admission\":false,\"setters\":0}");return 65;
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
  puts("{\"schema\":1,\"kind\":\"p1-optical-trial\",\"default_armed\":false,\"play_from_cli\":false,\"physical_admission\":false,\"source_contract\":\"local-p7-fel-v2\",\"limit_seconds\":21600,\"baseline\":\"hdr10-ycbcr422-limited-12\",\"requires_new_leaf\":true,\"requires_real_sink\":true,\"actual_hdmi_verified\":false}");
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
