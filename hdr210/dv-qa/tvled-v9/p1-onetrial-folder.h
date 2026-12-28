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
#include <charconv>
#include <string_view>
#include <bcrypt.h>
#pragma comment(lib,"bcrypt.lib")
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
// Closed history is evidence about its own snapshot, not an instruction to
// restore that old desktop state. A new admission still requires fresh GETs
// matching the current signed target/baseline, and the global native mutex.
inline std::optional<s::Binding> history_binding(const std::array<uint8_t,400>& data,const std::wstring& leaf){
 if(!std::equal(data.begin(),data.begin()+8,"YUP1ONC2"))return {};
 size_t pos=8;
 auto number=[&](){uint64_t n=0;for(unsigned i=0;i<8;++i)n|=uint64_t(data[pos++])<<(8*i);return n;};
 auto bytes=[&](auto& dest){std::copy_n(data.begin()+pos,dest.size(),dest.begin());pos+=dest.size();};
 s::Binding b{};s::Digest cohort{};
 bytes(b.key.nonce);b.key.run=number();bytes(b.key.target);bytes(b.key.baseline);
 bytes(b.key.approval);bytes(cohort);
 for(auto a:{&b.owner,&b.controller,&b.observer,&b.watchdog}){
  a->pid=number();a->birth=number();a->session=number();bytes(a->image);
  if(a->pid>MAXDWORD||a->session>MAXDWORD)return {};
 }
 b.start_ms=number();b.hard_until=number();
 if(pos!=data.size()||!b.valid()||!s::nonzero(cohort)||leaf!=L"p1-hdmi-"+nonce_hex(b.key.nonce))return {};
 return b;
}
inline bool matches_history(const std::array<uint8_t,400>& data,const std::wstring& leaf,
                            const s::Digest& target,const s::Digest& baseline,bool closed=false){
 auto b=history_binding(data,leaf);
 return b&&s::nonzero(target)&&s::nonzero(baseline)&&
   (closed||(target==b->key.target&&baseline==b->key.baseline));
}
// Old PIDs can be recycled; compare creation identity, not PID alone. An
// ambiguous process query is not an inactive receipt.
inline bool history_actor_exited(const s::Actor& a){
 HANDLE h=OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION|SYNCHRONIZE,FALSE,DWORD(a.pid));
 if(!h)return GetLastError()==ERROR_INVALID_PARAMETER;
 FILETIME birth{},exit{},kernel{},user{};const bool got=GetProcessTimes(h,&birth,&exit,&kernel,&user)!=FALSE;
 const bool ended=got&&(((uint64_t(birth.dwHighDateTime)<<32)|birth.dwLowDateTime)!=a.birth||
              WaitForSingleObject(h,0)==WAIT_OBJECT_0);
 CloseHandle(h);return ended;
}
inline bool history_regular(HANDLE h,uint64_t& length){
 BY_HANDLE_FILE_INFORMATION i{};if(h==INVALID_HANDLE_VALUE||!GetFileInformationByHandle(h,&i)||
   (i.dwFileAttributes&(FILE_ATTRIBUTE_REPARSE_POINT|FILE_ATTRIBUTE_DIRECTORY))||i.nNumberOfLinks!=1)return false;
 length=(uint64_t(i.nFileSizeHigh)<<32)|i.nFileSizeLow;return true;
}
inline std::string history_hex(const auto& v){
 const char hex[]="0123456789abcdef";std::string out;out.reserve(v.size()*2);
 for(auto b:v){out+=hex[b>>4];out+=hex[b&15];}return out;
}
inline bool history_number(std::string_view v,uint64_t& n){
 auto r=std::from_chars(v.data(),v.data()+v.size(),n);
 return !v.empty()&&r.ec==std::errc{}&&r.ptr==v.data()+v.size();
}
inline bool history_hash(std::string_view input,std::string_view expected){
 s::Digest got{};
 return BCryptHash(BCRYPT_SHA256_ALG_HANDLE,nullptr,0,
   reinterpret_cast<PUCHAR>(const_cast<char*>(input.data())),ULONG(input.size()),got.data(),ULONG(got.size()))==0&&
   history_hex(got)==expected;
}
// The native coordinator durably records STOP, independent dual FINALIZE,
// CLAIMED and EXACT in that order. Validate this terminal chain and binding
// against the consumed record and independent completion marker; do not
// trust the presence of a filename or a success string. Tail-only validation
// has bounded latency even for films with many hours of renewal records.
inline bool history_recovered(std::string_view tail,const s::Binding& b){
 constexpr unsigned kinds[]={2,9,3,4};
 std::string identity=history_hex(b.key.nonce)+" "+std::to_string(b.key.run)+" "+history_hex(b.key.target)+
    " "+history_hex(b.key.baseline)+" "+history_hex(b.key.approval);
 for(const auto& a:{b.owner,b.controller,b.observer,b.watchdog})
   identity+=" "+std::to_string(a.pid)+" "+std::to_string(a.birth)+" "+std::to_string(a.session)+" "+history_hex(a.image);
 identity+=" "+std::to_string(b.start_ms)+" "+std::to_string(b.hard_until);
 const auto baseline=history_hex(b.key.baseline);
 if(tail.empty()||tail.back()!='\n')return false;
 tail.remove_suffix(1);std::array<std::string_view,4> rows{};
 for(size_t i=rows.size();i>0;--i){auto nl=tail.rfind('\n');
  rows[i-1]=nl==std::string_view::npos?tail:tail.substr(nl+1);
  if(nl==std::string_view::npos){if(i!=1)return false;tail={};}else tail=tail.substr(0,nl);}
 uint64_t prior_seq=0,prior_ordinal=0,prior_now=0,prior_until=0,stop_word=0;
 std::string_view prior_hash;
 for(size_t i=0;i<rows.size();++i){
  auto row=rows[i];if(row.empty()||row.size()>4096)return false;
  std::array<std::string_view,40> f{};size_t count=0;
  size_t begin=0;
  while(begin<=row.size()&&count<f.size()){
   auto end=row.find(' ',begin);f[count++]=row.substr(begin,end==std::string_view::npos?end:end-begin);
   if(end==std::string_view::npos){begin=row.size()+1;break;}begin=end+1;
  }
  if(count!=f.size()||begin!=row.size()+1||f[0]!="YU-P1-LEASE"||f[1]!="2"||
     f[4]!=std::to_string(kinds[i])||f[3].size()!=64||f[39].size()!=64||
     !history_hash(row.substr(0,row.size()-65),f[39]))return false;
  const auto ident_begin=size_t(f[5].data()-row.data()),ident_end=size_t(f[27].data()-row.data())+f[27].size();
  if(row.substr(ident_begin,ident_end-ident_begin)!=identity)return false;
  uint64_t ordinal{},seq{},now{},until{},sw{};
  if(!history_number(f[2],ordinal)||!history_number(f[28],seq)||!history_number(f[29],now)||
     !history_number(f[30],until)||!history_number(f[31],sw)||!ordinal||!seq||!sw||
     !(sw&255)||now<(sw>>8)||now>b.hard_until+s::recovery_ms||now-(sw>>8)>=s::recovery_ms||
     until>b.hard_until)return false;
  if(i&& (ordinal!=prior_ordinal+1||f[3]!=prior_hash||seq!=prior_seq||until!=prior_until||
          sw!=stop_word||now<prior_now))return false;
  if(i==1){uint64_t owner_ms{},observer_ms{};
    if(f[32]!=baseline||f[33]!=baseline||f[34].size()!=64||
       f[34]==std::string(64,'0')||f[35]!="1"||f[38]!="1"||
       !history_number(f[36],owner_ms)||!history_number(f[37],observer_ms)||
       owner_ms<(sw>>8)||observer_ms<(sw>>8)||owner_ms>now||observer_ms>now||
       now-owner_ms>s::max_sample_age_ms||now-observer_ms>s::max_sample_age_ms)return false;
  }
  if(i==3&&(f[32]!=baseline||f[33]!=baseline))return false;
  prior_ordinal=ordinal;prior_now=now;prior_seq=seq;prior_until=until;stop_word=sw;prior_hash=f[39];
 }
 return true;
}
inline bool completed_history(const std::filesystem::path& path,const s::Binding& b){
 HANDLE marker=CreateFileW((path/L"p1-recovery-complete.marker").c_str(),GENERIC_READ,
   FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr);
 HANDLE log=CreateFileW((path/L"p1-lease-v2.log").c_str(),GENERIC_READ,
   FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr);
 uint64_t marker_len{},log_len{};bool good=false;
 if(history_regular(marker,marker_len)&&!marker_len&&history_regular(log,log_len)&&log_len>0){
  auto len=DWORD((std::min)(log_len,uint64_t(4*4097)));
  LARGE_INTEGER offset{};offset.QuadPart=LONGLONG(log_len-len);
  std::string tail(len,'\0');DWORD got{};
  good=SetFilePointerEx(log,offset,nullptr,FILE_BEGIN)&&ReadFile(log,tail.data(),len,&got,nullptr)&&
       got==len&&history_recovered(tail,b);
 }
 if(log!=INVALID_HANDLE_VALUE)CloseHandle(log);
 if(marker!=INVALID_HANDLE_VALUE)CloseHandle(marker);
 return good;
}
inline bool history_absent(const std::filesystem::path& p){
 auto a=GetFileAttributesW(p.c_str());if(a!=INVALID_FILE_ATTRIBUTES)return false;
 auto e=GetLastError();return e==ERROR_FILE_NOT_FOUND||e==ERROR_PATH_NOT_FOUND;
}
inline bool history_never_started(const std::filesystem::path& path){
 // Called only under consumed writer exclusion after all bound roles exited,
 // so the before-SET markers cannot appear after this check.
 constexpr const wchar_t* guarded[]={L"p1-first-film-present.marker",L"p1-sdr-ready.marker",
  L"p1-recovery-complete.marker",L"dolbyvision-colour.bin",L"color-restore-attempted.marker",
  L"hdr-disable-attempted.marker",L"hdr-restore-attempted.marker",L"wcg-entry-disable-attempted.marker",
  L"wcg-exit-restore-attempted.marker"};
 for(auto name:guarded)if(!history_absent(path/name))return false;
 for(unsigned i=0;i<=5;++i)
  if(!history_absent(path/(L"p1-owner-entry-"+std::to_wstring(i)+L".marker")))return false;
 for(unsigned i=0;i<=10;++i)
  if(!history_absent(path/(L"p1-owner-restore-"+std::to_wstring(i)+L".marker")))return false;
 return true;
}
inline bool inactive_history(const std::filesystem::path& path,const s::Digest& target,
                             const s::Digest& baseline){
 Files prior;
 prior.dir=CreateFileW(path.c_str(),FILE_LIST_DIRECTORY|FILE_READ_ATTRIBUTES,
     FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_EXISTING,
     FILE_FLAG_BACKUP_SEMANTICS|FILE_FLAG_OPEN_REPARSE_POINT,nullptr);
 if(prior.dir==INVALID_HANDLE_VALUE||!valid_path_handle(prior.dir,path.wstring()))return false;
 // A live coordinator holds GENERIC_WRITE. Deny writers while checking.
 prior.once=CreateFileW((path/L"p1-session-consumed.bin").c_str(),GENERIC_READ,
     FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr);
 uint64_t size{};std::array<uint8_t,400> raw{};DWORD n{};
 if(!history_regular(prior.once,size)||size!=raw.size()||
    !ReadFile(prior.once,raw.data(),DWORD(raw.size()),&n,nullptr)||n!=raw.size()||
    !s::nonzero(target)||!s::nonzero(baseline))return false;
 auto b=history_binding(raw,path.filename().wstring());if(!b)return false;
 for(const auto& a:{b->owner,b->controller,b->observer,b->watchdog})if(!history_actor_exited(a))return false;
 return history_never_started(path)||completed_history(path,*b);
}
inline bool unresolved_playback_journal(const s::Digest& target={},const s::Digest& baseline={})noexcept{try{
 const std::filesystem::path qa(LR"(D:\tvled-workspace\br_dev_dv\qa)"), sessions=qa/L"p1-play-sessions";
 constexpr const wchar_t* names[]={L"kodi-exact-one-shot-pending.txt",L"kodi-exact-owner-pending.txt",
 L"hdr42212-start-pending.bin",L"kodi-exact-baseline-pending.bin",L"dolbyvision-colour.bin",L"color-restore-attempted.marker",
 L"hdr-disable-attempted.marker",L"hdr-restore-attempted.marker",L"wcg-entry-disable-attempted.marker",L"wcg-exit-restore-attempted.marker"};
 auto absent=[](const std::filesystem::path& p){auto a=GetFileAttributesW(p.c_str());if(a!=INVALID_FILE_ATTRIBUTES)return false;
  auto e=GetLastError();return e==ERROR_FILE_NOT_FOUND||e==ERROR_PATH_NOT_FOUND;};
 for(auto relative:{L"",L"v9-core",L"v9-core15",L"v9-pattern"})for(auto n:names)if(!absent(qa/relative/n))return true;
 for(auto root:{qa,sessions}){
  std::error_code ec;std::filesystem::directory_iterator it(root,ec),end;if(ec)return true;
  for(;it!=end;it.increment(ec)){if(ec)return true;auto p=it->path();if(!leaf_ok(p.filename().wstring()))continue;
    auto a=GetFileAttributesW(p.c_str());if(a==INVALID_FILE_ATTRIBUTES||!(a&FILE_ATTRIBUTE_DIRECTORY)||(a&FILE_ATTRIBUTE_REPARSE_POINT))return true;
    if(!absent(p/L"p1-session-consumed.bin")){
      if(root!=sessions)return true;
      if(!inactive_history(p,target,baseline))return true;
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
