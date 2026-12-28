// SPDX-License-Identifier: GPL-2.0-or-later
// Local P1 outer wire v1. This is not an authorization token. The receiver
// MUST compare independent pinned artifacts, retained GUI identity and current
// native readback. No display, audio, network, or driver APIs.
#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <bcrypt.h>
#include <array>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>
#include <algorithm>
#include <utility>
#include <cwchar>
#include <charconv>
#include <system_error>
#include <type_traits>
#include <climits>
#include <optional>
namespace p1app {
using Digest=std::array<uint8_t,32>;
using Nonce=std::array<uint8_t,16>;
template<class A> bool nz(const A& a){return std::any_of(a.begin(),a.end(),[](auto x){return x!=0;});}
struct Handle{
 HANDLE h=nullptr;
 Handle()=default; explicit Handle(HANDLE x):h(x){}
 Handle(const Handle&)=delete;Handle& operator=(const Handle&)=delete;
 Handle(Handle&& x)noexcept:h(std::exchange(x.h,nullptr)){}
 Handle& operator=(Handle&& x)noexcept{if(this!=&x){reset();h=std::exchange(x.h,nullptr);}return *this;}
 ~Handle(){reset();} bool ok()const{return h&&h!=INVALID_HANDLE_VALUE;}
 void reset(){if(ok())CloseHandle(h);h=nullptr;}
 HANDLE release(){return std::exchange(h,nullptr);}
};
struct View{void* p=nullptr;explicit View(void* x):p(x){}~View(){if(p)UnmapViewOfFile(p);}View(const View&)=delete;};
inline uint64_t ticks(FILETIME t){return (uint64_t(t.dwHighDateTime)<<32)|t.dwLowDateTime;}
inline bool identity(HANDLE process,uint64_t& pid,uint64_t& birth,uint64_t& session){
 DWORD id=GetProcessId(process),s=0;FILETIME c,e,k,u;
 if(!id||!GetProcessTimes(process,&c,&e,&k,&u)||!ProcessIdToSessionId(id,&s))return false;
 pid=id;birth=ticks(c);session=s;return birth!=0;
}
inline std::wstring process_path(HANDLE process){
 wchar_t path[32768]{};DWORD n=DWORD(std::size(path));
 return QueryFullProcessImageNameW(process,0,path,&n)&&n<std::size(path)?std::wstring(path,n):L"";
}
inline bool canonical_file(HANDLE h,const std::wstring& path){
 BY_HANDLE_FILE_INFORMATION f{};wchar_t buf[32768]{};
 DWORD n=GetFinalPathNameByHandleW(h,buf,DWORD(std::size(buf)),FILE_NAME_NORMALIZED|VOLUME_NAME_DOS);
 return n&&n<std::size(buf)&&!_wcsicmp(buf,(L"\\\\?\\"+path).c_str())&&
   GetFileInformationByHandle(h,&f)&&!(f.dwFileAttributes&(FILE_ATTRIBUTE_REPARSE_POINT|FILE_ATTRIBUTE_DIRECTORY));
}
inline bool sha(const void* data,size_t n,Digest& result){
 return n<=ULONG_MAX && BCryptHash(BCRYPT_SHA256_ALG_HANDLE,nullptr,0,
   const_cast<PUCHAR>(static_cast<const UCHAR*>(data)),ULONG(n),result.data(),ULONG(result.size()))==0;
}
inline bool hash_locked(HANDLE h,Digest& d){
 LARGE_INTEGER size{},zero{};
 if(!GetFileSizeEx(h,&size)||size.QuadPart<=0||size.QuadPart>64*1024*1024||
    !SetFilePointerEx(h,zero,nullptr,FILE_BEGIN))return false;
 std::vector<uint8_t> bytes(size_t(size.QuadPart));DWORD n=0;
 return ReadFile(h,bytes.data(),DWORD(bytes.size()),&n,nullptr)&&n==bytes.size()&&sha(bytes.data(),bytes.size(),d);
}
inline Handle lock_image(const std::wstring& path,const Digest& digest){
 Handle h(CreateFileW(path.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
 Digest got{};if(!h.ok()||!canonical_file(h.h,path)||!hash_locked(h.h,got)||got!=digest)h.reset();
 return h;
}
template<size_t N> bool set_text(std::array<char,N>& dst,std::string_view s){
 if(s.empty()||s.size()>=N||s.find('\0')!=std::string_view::npos)return false;
 dst.fill(0);std::copy(s.begin(),s.end(),dst.begin());return true;
}
template<size_t N> std::string get_text(const std::array<char,N>& x){
 auto z=std::find(x.begin(),x.end(),0);
 if(z==x.end()||std::any_of(z,x.end(),[](char b){return b!=0;}))return {};
 return {x.begin(),z};
}
template<class A> std::string hex(const A& a){const char* h="0123456789abcdef";std::string s;for(auto x:a){s+=h[x>>4];s+=h[x&15];}return s;}
template<class A> bool unhex(std::string_view s,A& a){
 if(s.size()!=a.size()*2)return false;
 for(size_t i=0;i<a.size();i++){unsigned n=0;auto x=s.substr(i*2,2);
   if(x.find_first_not_of("0123456789abcdefABCDEF")!=std::string_view::npos)return false;
   auto r=std::from_chars(x.data(),x.data()+2,n,16);if(r.ec!=std::errc{}||r.ptr!=x.data()+2)return false;a[i]=uint8_t(n);}
 return true;
}
inline bool endpoint_ok(std::string_view s){
 constexpr std::string_view prefix="wasapi/{0.0.0.00000000}.";
 if(!s.starts_with(prefix))return false;s.remove_prefix(prefix.size());
 if(s.size()!=38||s.front()!='{'||s.back()!='}')return false;
 for(size_t i=1;i<37;i++)if(i==9||i==14||i==19||i==24){if(s[i]!='-')return false;}
 else if(std::string_view("0123456789abcdefABCDEF").find(s[i])==std::string_view::npos)return false;
 return true;
}
// A media request carries a local Unicode path, not an invocation or
// authorization. The native resolver later locks/revalidates its content.
inline std::wstring utf8_path(std::string_view text) {
 if(text.empty()||text.size()>4095||text.find('\0')!=text.npos)return {};
 int count=MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,text.data(),int(text.size()),nullptr,0);
 if(count<=0)return {};std::wstring out(size_t(count),L'\0');
 if(MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,text.data(),int(text.size()),out.data(),count)!=count)return {};
 return out;
}
inline std::string utf8(std::wstring_view text) {
 if(text.empty()||text.size()>32767)return {};
 int count=WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,text.data(),int(text.size()),nullptr,0,nullptr,nullptr);
 if(count<=0)return {};std::string out(size_t(count),'\0');
 if(WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,text.data(),int(text.size()),out.data(),count,nullptr,nullptr)!=count)return {};
 return out;
}
inline bool playlist_id(std::string_view s){
 return s.size()==5&&std::all_of(s.begin(),s.end(),[](char c){return c>='0'&&c<='9';});
}
struct Media {
 std::array<char,4> kind{}; // "f": local file; "bd": local BDMV root.
 std::array<char,6> playlist{}; // "none", "auto" or five-digit explicit title.
 std::array<char,4096> path{};
 bool operator==(const Media&)const=default;
 bool valid()const{
  const auto k=get_text(kind),pl=get_text(playlist);
  const auto p=utf8_path(get_text(path));
  if(p.size()<3||!((p[0]>=L'A'&&p[0]<=L'Z')||(p[0]>=L'a'&&p[0]<=L'z'))||p[1]!=L':'||p[2]!=L'\\')return false;
  for(size_t i=2;i<p.size();++i){auto c=p[i];if(c<L' '||c==L':'||c==L'/'||c==L'<'||c==L'>'||c==L'"'||c==L'|'||c==L'?'||c==L'*')return false;}
  size_t start=3;while(start<p.size()){auto end=p.find(L'\\',start);if(end==p.npos)end=p.size();
    auto part=p.substr(start,end-start);if(part.empty()||part==L"."||part==L".."||part.back()==L'.'||part.back()==L' ')return false;start=end+1;}
  return (k=="f"&&pl=="none"&&p.size()>3&&p.back()!=L'\\')||
         (k=="bd"&&(pl=="auto"||playlist_id(pl)));
 }
 Digest request_hash()const{Digest out{};if(valid())sha(this,sizeof(*this),out);return out;}
};
static_assert(sizeof(Media)==4106);
inline std::optional<Media> make_media(std::string_view kind,std::string_view path,std::string_view playlist){
 Media m{};if(!set_text(m.kind,kind)||!set_text(m.path,path)||!set_text(m.playlist,playlist)||!m.valid())return {};
 return m;
}
// No native padding/handles/pointers in wire. Digests of two independently
// verified reports are carried, never substituted for guardian's native GETs.
#pragma pack(push,1)
struct Plan{
 uint64_t magic=0x5955503141505032ULL;
 uint32_t version=2,bytes=sizeof(Plan);
 uint64_t app_pid{},app_birth{},app_session{},run{},issued_ms{},expires_ms{},start_us{},limit_ms=21600000;
 Nonce nonce{},first_challenge{},fresh_challenge{};
 Digest app_image{},candidate_image{},cohort{},target{},baseline{},endpoint_hash{},guardian_report{},native_report{},approval{};
 std::array<char,41> leaf{};std::array<char,80> endpoint{};
 Media media{};Digest media_identity{};
};
enum class StatusKind:uint32_t{lease_admitted=1,first_presented=2,restored=3,refused=4,unknown=5};
struct Status{
 uint64_t magic=0x5955503153544131ULL;
 uint32_t version=1,bytes=sizeof(Status);
 StatusKind kind{};uint32_t flags{};uint64_t sequence{},presented{};
 Nonce nonce{},challenge{};
 Digest approval{},cohort{},baseline{},endpoint_hash{};
};
#pragma pack(pop)
static_assert(sizeof(Plan)==4675);
static_assert(sizeof(Status)==200);
static_assert(std::is_trivially_copyable_v<Plan> && std::is_trivially_copyable_v<Status>);
inline constexpr uint32_t status_native_yes=1,status_dual_get=2,status_guardian_retained=4,
 status_exact=8,status_owner_exited=16,status_native_exit=32,status_journal_retained=64,status_attempted=128,status_first_present=256;
inline bool seal(Plan& p){p.approval={};return sha(&p,sizeof(p),p.approval);}
inline bool valid(const Plan& p,uint64_t now,bool admission_age=true){
 if(p.magic!=0x5955503141505032ULL||p.version!=2||p.bytes!=sizeof(p)||!p.app_pid||!p.app_birth||!p.run||
   p.limit_ms!=21600000||p.start_us!=0||p.issued_ms==0||p.expires_ms<=p.issued_ms||p.expires_ms-p.issued_ms>10000||
   (admission_age&&(now<p.issued_ms||now>=p.expires_ms))||
   !nz(p.nonce)||!nz(p.first_challenge)||!nz(p.fresh_challenge)||
   p.nonce==p.first_challenge||p.nonce==p.fresh_challenge||p.first_challenge==p.fresh_challenge||
   !nz(p.app_image)||!nz(p.candidate_image)||!nz(p.cohort)||!nz(p.target)||!nz(p.baseline)||
   !nz(p.guardian_report)||!nz(p.native_report)||p.guardian_report==p.native_report||
   !p.media.valid()||!nz(p.media_identity)||
   get_text(p.leaf)!="p1-hdmi-"+hex(p.nonce))return false;
 const auto e=get_text(p.endpoint);Digest hash{};
 if(!endpoint_ok(e)||!sha(e.data(),e.size(),hash)||hash!=p.endpoint_hash)return false;
 auto copy=p;return seal(copy)&&copy.approval==p.approval;
}
// Supplied by an INDEPENDENT approved lock, not copied from Plan. Default
// empty trust fails closed. No mutual embedded SHA cycle between app/child.
struct TrustedPins{
 Digest app{},candidate{},cohort{};
 std::wstring app_path,candidate_path;
 std::string leaf;
 bool valid()const{return nz(app)&&nz(candidate)&&nz(cohort)&&!app_path.empty()&&
   !candidate_path.empty()&&leaf.size()==40;}
 bool accepts(const Plan&p)const{return valid()&&app==p.app_image&&candidate==p.candidate_image&&
   cohort==p.cohort&&leaf==get_text(p.leaf);}
};
inline bool parent_matches(HANDLE parent,const Plan& p,const TrustedPins& trust){
 uint64_t pid=0,birth=0,session=0;
 return trust.accepts(p)&&WaitForSingleObject(parent,0)==WAIT_TIMEOUT&&identity(parent,pid,birth,session)&&
   pid==p.app_pid&&birth==p.app_birth&&session==p.app_session&&
   !_wcsicmp(process_path(parent).c_str(),trust.app_path.c_str());
}
inline bool duplicate_inherit(HANDLE from,DWORD rights,Handle& out){
 return DuplicateHandle(GetCurrentProcess(),from,GetCurrentProcess(),&out.h,rights,TRUE,
   rights?0:DUPLICATE_SAME_ACCESS)!=0;
}
inline bool pipe_pair(Handle& read,Handle& write){
 return CreatePipe(&read.h,&write.h,nullptr,4096)!=0;
}
inline bool peek(HANDLE h,DWORD& available){
 return GetFileType(h)==FILE_TYPE_PIPE&&PeekNamedPipe(h,nullptr,0,nullptr,&available,nullptr)!=0;
}
inline bool write_exact(HANDLE h,const void* data,DWORD size){DWORD n{};return WriteFile(h,data,size,&n,nullptr)&&n==size;}
inline bool parse_handle(std::wstring_view s,HANDLE& h){
 if(s.empty()||s.size()>20||s.find_first_not_of(L"0123456789")!=std::wstring_view::npos)return false;
 uint64_t v=0;for(wchar_t c:s){if(v>(UINTPTR_MAX-uint64_t(c-L'0'))/10)return false;v=v*10+uint64_t(c-L'0');}
 h=reinterpret_cast<HANDLE>(uintptr_t(v));return h&&h!=INVALID_HANDLE_VALUE;
}
inline bool status_valid(const Status& s,const Plan& p,uint64_t last){
 return s.magic==0x5955503153544131ULL&&s.version==1&&s.bytes==sizeof(s)&&s.sequence==last+1&&s.sequence<=3&&
   s.nonce==p.nonce&&s.challenge==p.fresh_challenge&&s.approval==p.approval&&
   s.cohort==p.cohort&&s.baseline==p.baseline&&s.endpoint_hash==p.endpoint_hash&&
   ((s.kind==StatusKind::lease_admitted&&s.flags==(status_native_yes|status_dual_get|status_guardian_retained)&&!s.presented)||
    (s.kind==StatusKind::first_presented&&s.flags==status_first_present&&s.presented>0)||
    (s.kind==StatusKind::restored&&s.flags==(status_exact|status_owner_exited|status_native_exit|status_journal_retained|status_attempted)&&!s.presented)||
    (s.kind==StatusKind::refused&&s.flags==(status_exact|status_owner_exited|status_native_exit|status_journal_retained)&&!s.presented)||
    (s.kind==StatusKind::unknown&&!(s.flags&~uint32_t(status_exact|status_owner_exited|status_native_exit|status_journal_retained|status_attempted))&&!s.presented));
}
} // p1app
