// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <string>
#include <array>
#include <cwctype>
#include <vector>
#include <filesystem>
#include <optional>
#include <algorithm>
#include "p1-supervisor-lease.h"
namespace p1trial {
namespace s=tvled_p1::supervision;
// No caller-supplied directory is accepted by the physical player. Pass the
// approved root and approved fresh leaf from a pinned future cohort manifest.
// The CLI never creates directories or authorizes a session.
inline bool leaf_ok(const std::wstring& n){
 constexpr auto prefix=L"p1-hdmi-";if(!n.starts_with(prefix)||n.size()!=8+32)return false;
 for(auto c:n.substr(8))if(!((c>=L'0'&&c<=L'9')||(c>=L'a'&&c<=L'f')))return false;
 return true;
}
struct Files {
 HANDLE dir=INVALID_HANDLE_VALUE,once=INVALID_HANDLE_VALUE;
 Files()=default;Files(const Files&)=delete;Files& operator=(const Files&)=delete;
 ~Files(){if(once!=INVALID_HANDLE_VALUE)CloseHandle(once);if(dir!=INVALID_HANDLE_VALUE)CloseHandle(dir);}
};
inline std::wstring nonce_hex(const s::Nonce& nonce){const wchar_t hex[]=L"0123456789abcdef";std::wstring v;for(auto b:nonce){v+=hex[b>>4];v+=hex[b&15];}return v;}
inline bool valid_path_handle(HANDLE d,const std::wstring& wanted){
 wchar_t p[32768];auto n=GetFinalPathNameByHandleW(d,p,32768,FILE_NAME_NORMALIZED|VOLUME_NAME_DOS);BY_HANDLE_FILE_INFORMATION info{};
 return n&&n<32768&&!_wcsicmp(p,(L"\\\\?\\"+wanted).c_str())&&GetFileInformationByHandle(d,&info)&&
  (info.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY)&&!(info.dwFileAttributes&FILE_ATTRIBUTE_REPARSE_POINT);
}
// Recovery evidence from both original QA and the approved playback parent.
// A session that reached mutation intent must match its full baseline.
// An inactive reservation that never reached intent has no display changes
// to restore. Its old desktop mode must not pin the user's current mode.
inline bool matches_history(const std::array<uint8_t,400>& data,const std::wstring& leaf,
                            const s::Digest& target,const s::Digest& baseline,bool never_started=false){
 s::Nonce nonce{};std::copy_n(data.begin()+8,nonce.size(),nonce.begin());
 s::Digest saved_target{},saved_baseline{};
 std::copy_n(data.begin()+32,saved_target.size(),saved_target.begin());
 std::copy_n(data.begin()+64,saved_baseline.size(),saved_baseline.begin());
 return std::equal(data.begin(),data.begin()+8,"YUP1ONC2")&&s::nonzero(nonce)&&
        leaf==L"p1-hdmi-"+nonce_hex(nonce)&&s::nonzero(target)&&s::nonzero(baseline)&&
        s::nonzero(saved_target)&&s::nonzero(saved_baseline)&&
        (never_started||(target==saved_target&&baseline==saved_baseline));
}
inline bool inactive_history(const std::filesystem::path& path,const s::Digest& target,
                             const s::Digest& baseline,bool never_started){
 Files prior;
 prior.dir=CreateFileW(path.c_str(),FILE_LIST_DIRECTORY|FILE_READ_ATTRIBUTES,
     FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_EXISTING,
     FILE_FLAG_BACKUP_SEMANTICS|FILE_FLAG_OPEN_REPARSE_POINT,nullptr);
 if(prior.dir==INVALID_HANDLE_VALUE||!valid_path_handle(prior.dir,path.wstring()))return false;
 // A live coordinator holds GENERIC_WRITE. Deny writers while checking.
 prior.once=CreateFileW((path/L"p1-session-consumed.bin").c_str(),GENERIC_READ,
     FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr);
 BY_HANDLE_FILE_INFORMATION info{};std::array<uint8_t,400> raw{};DWORD n{};
 return prior.once!=INVALID_HANDLE_VALUE&&GetFileInformationByHandle(prior.once,&info)&&
     !(info.dwFileAttributes&(FILE_ATTRIBUTE_REPARSE_POINT|FILE_ATTRIBUTE_DIRECTORY))&&
     info.nNumberOfLinks==1&&!info.nFileSizeHigh&&info.nFileSizeLow==raw.size()&&
     ReadFile(prior.once,raw.data(),DWORD(raw.size()),&n,nullptr)&&n==raw.size()&&
     matches_history(raw,path.filename().wstring(),target,baseline,never_started);
}
inline bool unresolved_playback_journal(const s::Digest& target={},const s::Digest& baseline={})noexcept{try{
 const std::filesystem::path qa(LR"(D:\tvled-workspace\br_dev_dv\qa)"), sessions=qa/L"p1-play-sessions";
 constexpr const wchar_t* names[]={L"kodi-exact-one-shot-pending.txt",L"kodi-exact-owner-pending.txt",
 L"hdr42212-start-pending.bin",L"kodi-exact-baseline-pending.bin",L"dolbyvision-colour.bin",L"color-restore-attempted.marker",
 L"hdr-disable-attempted.marker",L"hdr-restore-attempted.marker",L"wcg-exit-restore-attempted.marker"};
 auto absent=[](const std::filesystem::path& p){auto a=GetFileAttributesW(p.c_str());if(a!=INVALID_FILE_ATTRIBUTES)return false;
  auto e=GetLastError();return e==ERROR_FILE_NOT_FOUND||e==ERROR_PATH_NOT_FOUND;};
 for(auto relative:{L"",L"v9-core",L"v9-core15",L"v9-pattern"})for(auto n:names)if(!absent(qa/relative/n))return true;
 for(auto root:{qa,sessions}){
  std::error_code ec;std::filesystem::directory_iterator it(root,ec),end;if(ec)return true;
  for(;it!=end;it.increment(ec)){if(ec)return true;auto p=it->path();if(!leaf_ok(p.filename().wstring()))continue;
    auto a=GetFileAttributesW(p.c_str());if(a==INVALID_FILE_ATTRIBUTES||!(a&FILE_ATTRIBUTE_DIRECTORY)||(a&FILE_ATTRIBUTE_REPARSE_POINT))return true;
    if(!absent(p/L"p1-session-consumed.bin")){
      if(root!=sessions)return true;
      // Before the first possible SET only snapshots/reservations exist.
      // After SET require completed independent recovery as well as live GETs.
      bool untouched=absent(p/L"p1-owner-entry-1.marker")&&absent(p/L"p1-first-film-present.marker");
      for(unsigned i=2;i<=4;++i)untouched=untouched&&absent(p/(L"p1-owner-entry-"+std::to_wstring(i)+L".marker"));
      for(size_t i=4;i<std::size(names);++i)untouched=untouched&&absent(p/names[i]);
      const bool never_started=untouched&&absent(p/L"p1-owner-entry-0.marker")&&
          absent(p/L"p1-sdr-ready.marker")&&absent(p/L"p1-recovery-complete.marker");
      if(!inactive_history(p,target,baseline,never_started))return true;
      if(!untouched){
        auto flags=GetFileAttributesW((p/L"p1-recovery-complete.marker").c_str());
        if(flags==INVALID_FILE_ATTRIBUTES||(flags&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT)))return true;
      }
      continue;
    }
    for(auto n:names)if(!absent(p/n))return true;
  }if(ec)return true;
 }return false;
}catch(...){return true;}}
inline bool empty(const std::wstring& path){
 WIN32_FIND_DATAW d{};HANDLE h=FindFirstFileW((path+L"\\*").c_str(),&d);
 if(h==INVALID_HANDLE_VALUE)return GetLastError()==ERROR_FILE_NOT_FOUND;
 bool ok=true;do{if(wcscmp(d.cFileName,L".")&&wcscmp(d.cFileName,L"..")){ok=false;break;}}while(FindNextFileW(h,&d));
 auto rc=GetLastError();FindClose(h);return ok&&rc==ERROR_NO_MORE_FILES;
}
inline constexpr uint64_t first_trial_ms=tvled_p1::supervision::max_session_ms;
inline std::vector<uint8_t> record(const s::Binding& b,const s::Digest& cohort){
 std::vector<uint8_t> out;auto bytes=[&](const auto& v){out.insert(out.end(),v.begin(),v.end());};
 auto num=[&](uint64_t n){for(unsigned i=0;i<8;++i){out.push_back(uint8_t(n));n>>=8;}};
 const std::array<uint8_t,8> magic{'Y','U','P','1','O','N','C','2'};bytes(magic);
 bytes(b.key.nonce);num(b.key.run);bytes(b.key.target);bytes(b.key.baseline);bytes(b.key.approval);bytes(cohort);
 for(const auto& a:{b.owner,b.controller,b.observer,b.watchdog}){num(a.pid);num(a.birth);num(a.session);bytes(a.image);}
 num(b.start_ms);num(b.hard_until);return out;
}
inline bool first_scope(const s::Binding& b,const s::Digest& cohort,uint64_t now){
 return b.valid()&&s::nonzero(cohort)&&b.hard_until-b.start_ms<=first_trial_ms&&
        b.start_ms<=now&&now<b.hard_until;
}
// Independent owner verifies the immutable bytes and retained actual path. This
// is not an admission ticket by itself: private RELEASE, source, endpoint,
// coverage and current hardware proofs remain mandatory.
inline bool verify_consumed(Files& owner,const std::wstring& approved_leaf,const s::Binding& binding,
 const s::Digest& cohort,uint64_t now,const s::Actor& actual_owner)noexcept{try{
 if(owner.dir!=INVALID_HANDLE_VALUE||owner.once!=INVALID_HANDLE_VALUE||!first_scope(binding,cohort,now)||
   binding.owner!=actual_owner||!leaf_ok(approved_leaf)||approved_leaf!=L"p1-hdmi-"+nonce_hex(binding.key.nonce))return false;
 const std::wstring path=LR"(D:\tvled-workspace\br_dev_dv\qa\p1-play-sessions\)"+approved_leaf;
 owner.dir=CreateFileW(path.c_str(),FILE_LIST_DIRECTORY|FILE_READ_ATTRIBUTES,FILE_SHARE_READ|FILE_SHARE_WRITE,
 nullptr,OPEN_EXISTING,FILE_FLAG_BACKUP_SEMANTICS|FILE_FLAG_OPEN_REPARSE_POINT,nullptr);
 if(owner.dir==INVALID_HANDLE_VALUE||!valid_path_handle(owner.dir,path))return false;
 const auto name=path+LR"(\p1-session-consumed.bin)";
 owner.once=CreateFileW(name.c_str(),GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr);
 if(owner.once==INVALID_HANDLE_VALUE)return false;
 wchar_t abs[32768];DWORD k=GetFinalPathNameByHandleW(owner.once,abs,32768,FILE_NAME_NORMALIZED|VOLUME_NAME_DOS);BY_HANDLE_FILE_INFORMATION f{};
 auto expected=record(binding,cohort);LARGE_INTEGER len{};if(!k||k>=32768||_wcsicmp(abs,(LR"(\\?\)"+name).c_str())||
    !GetFileInformationByHandle(owner.once,&f)||(f.dwFileAttributes&(FILE_ATTRIBUTE_REPARSE_POINT|FILE_ATTRIBUTE_DIRECTORY))||
    !GetFileSizeEx(owner.once,&len)||len.QuadPart!=int64_t(expected.size()))return false;
 std::vector<uint8_t> got(expected.size());DWORD n{};
 return ReadFile(owner.once,got.data(),DWORD(got.size()),&n,nullptr)&&n==got.size()&&got==expected;
 }catch(...){return false;}}
// consume only on explicit authenticated opt-in. Source/build/output/path scope
// must be bound by the external confirmation to the same key+owner, not by a
// flag in an argv/environment variable. This helper cannot create that grant.
template<class Validate> bool open_once(Files&out,const std::wstring& trusted_root,const std::wstring& approved_leaf,
 const s::Binding& binding,const s::Digest& cohort,const Validate& external)noexcept {
 try{
 if(out.dir!=INVALID_HANDLE_VALUE||!first_scope(binding,cohort,GetTickCount64())||!leaf_ok(approved_leaf)||
    approved_leaf!=L"p1-hdmi-"+nonce_hex(binding.key.nonce)||
    _wcsicmp(trusted_root.c_str(),L"D:\\tvled-workspace\\br_dev_dv\\qa\\p1-play-sessions")||
    !external(binding,cohort,approved_leaf))return false;
 auto path=trusted_root+L"\\"+approved_leaf;
 out.dir=CreateFileW(path.c_str(),FILE_LIST_DIRECTORY|FILE_READ_ATTRIBUTES,FILE_SHARE_READ|FILE_SHARE_WRITE,
 nullptr,OPEN_EXISTING,FILE_FLAG_BACKUP_SEMANTICS|FILE_FLAG_OPEN_REPARSE_POINT,nullptr);
 if(out.dir==INVALID_HANDLE_VALUE||!valid_path_handle(out.dir,path)||!empty(path))return false;
 // This handle is retained through restoration. CREATE_NEW plus the persistent
 // consumed marker prevents subsequent runs/retries, including crash/restart.
 out.once=CreateFileW((path+L"\\p1-session-consumed.bin").c_str(),GENERIC_WRITE,FILE_SHARE_READ,nullptr,CREATE_NEW,
 FILE_FLAG_WRITE_THROUGH|FILE_FLAG_OPEN_REPARSE_POINT,nullptr);
 if(out.once==INVALID_HANDLE_VALUE)return false;
 auto payload=record(binding,cohort);DWORD n{};
 return WriteFile(out.once,payload.data(),DWORD(payload.size()),&n,nullptr)&&n==payload.size()&&FlushFileBuffers(out.once);
 }catch(...){return false;}
}
}
