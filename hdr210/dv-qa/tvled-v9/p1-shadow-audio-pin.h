// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "candidate-pin.h"
#include <mpv/client.h>
#include <psapi.h>
#include <filesystem>
struct UniqueAudioRuntime final {
 candidate_pin::Held held{INVALID_HANDLE_VALUE};
#if defined(YU_P1_SAME_SOURCE_QA)
 #if defined(YU_P1_PINNED_RELEASE)
 #error QA-only audio pin is not a signed release contract
 #endif
 #include "p1-audio-build-pin.inc"
#else
 static constexpr const wchar_t* full=L"D:\\tvled-workspace\\br_dev_dv\\qa\\v9-core15\\libmpv-p1-audio.dll";
 static constexpr const char* sha="1a6f5afe8d1e2d8a6ea688315d59d4dcad9d69154d471b992d6854ab67ff6c56";
 static constexpr uint64_t audio_bytes=4934704;
#endif
 bool load(){
  if(held.h!=INVALID_HANDLE_VALUE||GetModuleHandleW(L"libmpv-2.dll")||GetModuleHandleW(L"libmpv-p1-audio.dll"))return false;
  held.h=CreateFileW(full,GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr);
  if(held.h==INVALID_HANDLE_VALUE||!candidate_pin::expected_path(held.h,full))return false;
  BY_HANDLE_FILE_INFORMATION fi{};LARGE_INTEGER size{};
  if(!GetFileInformationByHandle(held.h,&fi)||(fi.dwFileAttributes&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT))||
     !GetFileSizeEx(held.h,&size)||uint64_t(size.QuadPart)!=audio_bytes||!candidate_pin::digest(held.h,0,size.QuadPart,sha))return false;
  // Never use DLL_LOAD_DIR here: QA contains unapproved sibling binaries. The
  // Guard already hashed and locked all allowed SDK dependencies and selected
  // only its own DLL_DIRECTORY and System32. Hold the unique file until close.
  HMODULE m=LoadLibraryExW(full,nullptr,LOAD_LIBRARY_SEARCH_USER_DIRS|LOAD_LIBRARY_SEARCH_SYSTEM32);
  std::wstring actual(32768,L'\0');auto n=m?GetModuleFileNameW(m,actual.data(),DWORD(actual.size())):0;
  if(!n||n>=actual.size())return false;actual.resize(n);
  if(_wcsicmp(actual.c_str(),full)||GetModuleHandleW(L"libmpv-2.dll"))return false;
  auto api=reinterpret_cast<decltype(&mpv_client_api_version)>(GetProcAddress(m,"mpv_client_api_version"));
  if(!api||api()!=MPV_CLIENT_API_VERSION)return false;
  HMODULE mods[1024];DWORD bytes{};if(!K32EnumProcessModules(GetCurrentProcess(),mods,sizeof(mods),&bytes)||bytes>sizeof(mods))return false;
  unsigned verified=0;
  for(size_t i=0;i<bytes/sizeof(HMODULE);++i){std::wstring path(32768,L'\0');auto k=GetModuleFileNameW(mods[i],path.data(),DWORD(path.size()));
    if(!k||k>=path.size())return false;path.resize(k);auto leaf=std::filesystem::path(path).filename().wstring();
    for(auto& item:candidate_pin::runtime_files){if(_wcsicmp(leaf.c_str(),item.name))continue;
      auto want=std::wstring(candidate_pin::runtime_path)+L"\\"+item.name;if(_wcsicmp(path.c_str(),want.c_str()))return false;++verified;}}
  printf("P1_AUDIO_PIN abi=%lu sha256=%s dependencies_locked=%zu loaded_sdk_modules=%u standard_libmpv_loaded=0\n",api(),sha,std::size(candidate_pin::runtime_files)-1,verified);
  return true;
 }
};
