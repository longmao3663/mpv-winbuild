// SPDX-License-Identifier: GPL-2.0-or-later
// V8 P6 independent, one-shot GET IPC. No setters, renderer, or physical authority.
#include "tvled-v8-native-contract.h"
#define main v8_existing_readonly_main
#include "tvled-link-observer-v8.cpp"
#undef main
#include <bcrypt.h>
#include <sstream>
#include <array>
#include "tvled-v8-p6-observer-proof.h"

namespace tvled_v8::proof {
namespace {
constexpr uint32_t magic=0x36503856, rev=1;
constexpr int32_t unknown=INT32_MIN;
struct H { HANDLE v{}; ~H(){if(v&&v!=INVALID_HANDLE_VALUE)CloseHandle(v);}
    H()=default; explicit H(HANDLE h):v(h){} H(const H&)=delete; H&operator=(const H&)=delete; };
bool hex(const std::string&s,size_t n){
    if(s.size()!=n)return false;
    for(char c:s)if(!(c>='0'&&c<='9')&&!(c>='a'&&c<='f'))return false;
    return true;
}
template<size_t N> std::string field(const char(&a)[N]){
    const auto*z=static_cast<const char*>(std::memchr(a,0,N));
    return z?std::string(a,z):std::string{};
}
template<size_t N> bool copy(char(&a)[N],const std::string&s){
    if(s.size()>=N)return false;std::memcpy(a,s.c_str(),s.size()+1);return true;
}
ProcessId process_id(HANDLE h){
    FILETIME b{},e{},k{},u{};DWORD sess{},pid=GetProcessId(h);
    if(!pid||!GetProcessTimes(h,&b,&e,&k,&u)||!ProcessIdToSessionId(pid,&sess))return{};
    return{pid,(uint64_t(b.dwHighDateTime)<<32)|b.dwLowDateTime,sess};
}
bool eq(ProcessId a,ProcessId b){return a.pid&&a.birth&&a.pid==b.pid&&a.birth==b.birth&&a.session==b.session;}
bool live(HANDLE h){return h&&WaitForSingleObject(h,0)==WAIT_TIMEOUT;}
bool handle_number(const char*s,HANDLE& h){
    uint64_t u{};if(!native::decimal_token(s,u)||!u||u>UINTPTR_MAX)return false;
    h=reinterpret_cast<HANDLE>(uintptr_t(u));return true;
}
std::string sha(const std::string&s){
    BCRYPT_ALG_HANDLE a{};BCRYPT_HASH_HANDLE h{};std::vector<UCHAR> mem;
    DWORD len{},ret{};UCHAR raw[32]{};std::string out;
    if(BCryptOpenAlgorithmProvider(&a,BCRYPT_SHA256_ALGORITHM,nullptr,0)<0)return{};
    if(BCryptGetProperty(a,BCRYPT_OBJECT_LENGTH,(PUCHAR)&len,sizeof(len),&ret,0)>=0&&len&&len<1048576){
        mem.resize(len);
        if(BCryptCreateHash(a,&h,mem.data(),len,nullptr,0,0)>=0&&
           BCryptHashData(h,(PUCHAR)s.data(),ULONG(s.size()),0)>=0&&BCryptFinishHash(h,raw,32,0)>=0){
            constexpr char hexchars[]="0123456789abcdef";for(auto b:raw){out+=hexchars[b>>4];out+=hexchars[b&15];}
        }
    }
    if(h)BCryptDestroyHash(h);BCryptCloseAlgorithmProvider(a,0);return out;
}
bool profile(const HdmiLinkState&s,Profile p){
    return native::profile(s,p==Profile::hdr?native::State::original_hdr:
        p==Profile::ordinary?native::State::ordinary:native::State::tagged);
}
bool sony(const HdmiLinkState&s){
    if(!s.stable_target||!s.identity.known())return false;const auto& id=*s.identity.value;
    LUID l{};l.HighPart=LONG(id.adapter_hi);l.LowPart=id.adapter_lo;
    auto n=obs::request<DISPLAYCONFIG_TARGET_DEVICE_NAME>(DISPLAYCONFIG_DEVICE_INFO_GET_TARGET_NAME,l,id.target_id);
    return DisplayConfigGetDeviceInfo(&n.header)==ERROR_SUCCESS&&
        obs::utf8(n.monitorDevicePath)==id.path&&_wcsnicmp(n.monitorFriendlyDeviceName,L"SONY TV",7)==0;
}
Observation observe_fields(const obs::Result& r) {
    Observation v{};const auto& s=r.link;v.begin=s.begin_ms;v.end=s.end_ms;
    auto status=[](const auto& x){return x.status.value_or(unknown);};
    int32_t fields[]={status(s.identity),status(s.os_timing),status(s.windows),status(s.color),
        status(s.hdr),status(s.timing),status(s.vrr),status(s.avi),status(s.output)};
    std::copy(std::begin(fields),std::end(fields),v.status);
    // Fixed field-order JSON from the audited observer; strip sample clocks,
    // not values, flags, statuses, or full endpoint identity. Hash the real
    // private path in-memory, never print it. Separate hash binds full target.
    if(p6::complete(s)){
        auto r0=r;r0.link.begin_ms=r0.link.end_ms=0;
        std::ostringstream o;auto* old=std::cout.rdbuf(o.rdbuf());
        std::cout<<std::boolalpha;dump(r0);std::cout.rdbuf(old);
        const auto& id=*s.identity.value;
        std::string endpoint=std::to_string(id.adapter_hi)+":"+std::to_string(id.adapter_lo)+":"+
            std::to_string(id.source_id)+":"+std::to_string(id.target_id)+":"+std::to_string(id.nv_id)+":"+
            std::to_string(id.hdmi)+":"+id.gdi+":"+id.path;
        copy(v.endpoint_sha,sha(endpoint));copy(v.content_sha,sha(o.str()+"|endpoint="+endpoint));
    }
    return v;
}
bool flags_ready(const Receipt&r){return r.flags==all;}
std::wstring wide(const std::string&s){return std::wstring(s.begin(),s.end());}
int child(int argc,char**argv) {
    if(argc!=11||std::strcmp(argv[1],"--p6-get-child")!=0)return 64;
    Request req{};req.nonce=argv[2];uint64_t p{},ctlpid{},ctlbirth{};
    if(!native::decimal_token(argv[3],req.operation)||!native::decimal_token(argv[4],req.deadline_ms)||
       !native::decimal_token(argv[5],p)||p<1||p>3||!native::decimal_token(argv[7],ctlpid)||
       !native::decimal_token(argv[8],ctlbirth))return 64;
    req.profile=Profile(p);if(std::strcmp(argv[6],"-")!=0)req.baseline=argv[6];
    HANDLE parent{},writer{};if(!handle_number(argv[9],parent)||!handle_number(argv[10],writer)||
       !valid_request(req,GetTickCount64())||!live(parent)||GetFileType(writer)!=FILE_TYPE_PIPE)return 64;
    Receipt r{};r.magic=magic;r.version=rev;r.profile=uint32_t(req.profile);r.operation=req.operation;
    r.deadline=req.deadline_ms;copy(r.nonce,req.nonce);copy(r.baseline,req.baseline);
    r.controller=process_id(parent);r.child=process_id(GetCurrentProcess());
    if(r.controller.pid!=ctlpid||r.controller.birth!=ctlbirth||!r.child.birth||
       r.child.pid==r.controller.pid||r.child.session!=r.controller.session||
       r.child.session!=WTSGetActiveConsoleSessionId())return 3;
    const auto a=obs::capture();const bool sony_a=sony(a.link);
    if(!live(parent)||GetTickCount64()+100>=req.deadline_ms)return 4;
    Sleep(110);
    const auto b=obs::capture();const bool sony_b=sony(b.link);
    r.first=observe_fields(a);r.second=observe_fields(b);
    if(p6::complete(a.link)&&p6::complete(b.link)&&sony_a&&sony_b)r.flags|=complete;
    if(profile(a.link,req.profile)&&profile(b.link,req.profile))r.flags|=profile_match;
    if(b.link.begin_ms>=a.link.end_ms&&b.link.begin_ms-a.link.end_ms>=100)r.flags|=separated;
    if(p6::exact_snapshot(a.link,b.link)&&hex(field(r.first.content_sha),64)&&
       field(r.first.content_sha)==field(r.second.content_sha)&&
       field(r.first.endpoint_sha)==field(r.second.endpoint_sha))r.flags|=exact;
    if(req.baseline.empty()||(req.baseline==field(r.first.content_sha)&&req.baseline==field(r.second.content_sha)))
        r.flags|=baseline_match;
    if(live(parent)&&eq(process_id(parent),r.controller)&&eq(process_id(GetCurrentProcess()),r.child))r.flags|=identity_live;
    if(r.child.session==r.controller.session&&r.child.session==WTSGetActiveConsoleSessionId())r.flags|=console_session;
    if(GetTickCount64()>=req.deadline_ms)return 4;
    DWORD n{};if(!WriteFile(writer,&r,sizeof(r),&n,nullptr)||n!=sizeof(r))return 4;
    return flags_ready(r)?0:2;
}
Result launch(const std::wstring& exe,const Request& req,const Request& wire) {
    Result result{};const uint64_t start=GetTickCount64();
    if(!valid_request(req,start)||exe.empty()||exe.find(L'"')!=std::wstring::npos)return result;
    H reader,writer,parent;
    SECURITY_ATTRIBUTES sa{sizeof(sa),nullptr,TRUE};
    if(!CreatePipe(&reader.v,&writer.v,&sa,4096)||!SetHandleInformation(reader.v,HANDLE_FLAG_INHERIT,0))return result;
    parent.v=OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION|SYNCHRONIZE,TRUE,GetCurrentProcessId());
    auto actual_parent=process_id(parent.v);if(!actual_parent.birth)return result;
    std::wstring cmd=L"\""+exe+L"\" --p6-get-child "+wide(wire.nonce)+L" "+std::to_wstring(wire.operation)+L" "+
        std::to_wstring(wire.deadline_ms)+L" "+std::to_wstring(uint32_t(wire.profile))+L" "+
        (wire.baseline.empty()?L"-":wide(wire.baseline))+L" "+std::to_wstring(actual_parent.pid)+L" "+
        std::to_wstring(actual_parent.birth)+L" "+std::to_wstring(uintptr_t(parent.v))+L" "+std::to_wstring(uintptr_t(writer.v));
    SIZE_T bytes{};InitializeProcThreadAttributeList(nullptr,1,0,&bytes);if(!bytes)return result;
    std::vector<unsigned char> mem(bytes);auto* attr=(PPROC_THREAD_ATTRIBUTE_LIST)mem.data();
    if(!InitializeProcThreadAttributeList(attr,1,0,&bytes))return result;
    HANDLE allowed[]={writer.v,parent.v};
    bool ok=UpdateProcThreadAttribute(attr,0,PROC_THREAD_ATTRIBUTE_HANDLE_LIST,allowed,sizeof(allowed),nullptr,nullptr);
    STARTUPINFOEXW setup{};setup.StartupInfo.cb=sizeof(setup);setup.lpAttributeList=attr;
    PROCESS_INFORMATION pi{};std::vector<wchar_t> args(cmd.begin(),cmd.end());args.push_back(0);
    if(ok)ok=CreateProcessW(exe.c_str(),args.data(),nullptr,nullptr,TRUE,
        CREATE_SUSPENDED|CREATE_NO_WINDOW|EXTENDED_STARTUPINFO_PRESENT,nullptr,nullptr,&setup.StartupInfo,&pi);
    DeleteProcThreadAttributeList(attr);if(!ok)return result;
    H process(pi.hProcess),thread(pi.hThread);CloseHandle(writer.v);writer.v=nullptr;
    auto actual_child=process_id(process.v);
    if(!actual_child.birth||actual_child.session!=actual_parent.session||GetTickCount64()>=req.deadline_ms||
       ResumeThread(thread.v)==DWORD(-1)){TerminateProcess(process.v,71);WaitForSingleObject(process.v,1000);return result;}
    const auto now=GetTickCount64();if(now>=req.deadline_ms||
        WaitForSingleObject(process.v,DWORD(req.deadline_ms-now))!=WAIT_OBJECT_0){
        TerminateProcess(process.v,71);WaitForSingleObject(process.v,1000);return result;
    }
    DWORD rc{},available{},n{};
    if(!GetExitCodeProcess(process.v,&rc))return result;result.child_exit=rc;
    if(!PeekNamedPipe(reader.v,nullptr,0,nullptr,&available,nullptr)||available!=sizeof(Receipt))return result;
    if(!ReadFile(reader.v,&result.receipt,sizeof(Receipt),&n,nullptr)||n!=sizeof(Receipt))return result;
    result.read=true;
    result.valid=rc==0&&validate(req,result.receipt,actual_parent,actual_child,start,GetTickCount64());
    return result;
}
}
bool valid_request(const Request&r,uint64_t now){
    return hex(r.nonce,32)&&r.operation&&r.deadline_ms>now&&r.deadline_ms-now<=5000&&
        uint32_t(r.profile)>=1&&uint32_t(r.profile)<=3&&(r.baseline.empty()||hex(r.baseline,64));
}
bool validate(const Request&q,const Receipt&r,ProcessId c,ProcessId p,uint64_t start,uint64_t received){
    if(!valid_request(q,start)||received>=q.deadline_ms||r.magic!=magic||r.version!=rev||
       r.flags!=all||r.operation!=q.operation||r.deadline!=q.deadline_ms||
       r.profile!=uint32_t(q.profile)||field(r.nonce)!=q.nonce||field(r.baseline)!=q.baseline||
       !eq(c,r.controller)||!eq(p,r.child)||c.pid==p.pid||c.session!=p.session)return false;
    for(const auto* o:{&r.first,&r.second}){
        if(o->begin<start||o->end<o->begin||o->end>received||
           !hex(field(o->content_sha),64)||!hex(field(o->endpoint_sha),64))return false;
        for(int32_t s:o->status)if(s!=0)return false;
    }
    return r.second.begin>=r.first.end&&r.second.begin-r.first.end>=100&&
        field(r.first.content_sha)==field(r.second.content_sha)&&
        field(r.first.endpoint_sha)==field(r.second.endpoint_sha)&&
        (q.baseline.empty()||q.baseline==field(r.first.content_sha));
}
Result observe(const std::wstring& exe,const Request& req){return launch(exe,req,req);}
#ifndef TVLED_P6_OBSERVER_LIBRARY_ONLY
int selftest(){
    wchar_t image[32768]{};if(!GetModuleFileNameW(nullptr,image,32768))return 1;
    auto req=[](uint64_t id){return Request{"0123456789abcdef0123456789abcdef",id,GetTickCount64()+3500,Profile::hdr,{}};};
    auto q=req(1);auto a=observe(image,q);
    if(!a.valid){std::printf("current baseline rejected read=%d flags=%u child_rc=%u\n",a.read,a.receipt.flags,a.child_exit);return 2;}
    std::string fp=field(a.receipt.first.content_sha);
    std::printf("GET-only positive pid=%llu birth=%llu session=%llu fingerprint=%s endpoint=%s first=%llu..%llu second=%llu..%llu\n",
        (unsigned long long)a.receipt.child.pid,(unsigned long long)a.receipt.child.birth,(unsigned long long)a.receipt.child.session,
        fp.c_str(),a.receipt.first.endpoint_sha,(unsigned long long)a.receipt.first.begin,(unsigned long long)a.receipt.first.end,
        (unsigned long long)a.receipt.second.begin,(unsigned long long)a.receipt.second.end);
    q=req(2);q.baseline=fp;if(!observe(image,q).valid)return 3;
    q=req(3);auto w=q;w.nonce="ffffffffffffffffffffffffffffffff";auto n=launch(image,q,w);
    if(!n.read||n.valid||n.child_exit!=0)return 4; // actual independent child receipt rejected by caller nonce
    q=req(4);q.profile=Profile::ordinary;auto wrong=observe(image,q);if(wrong.valid||!wrong.read||wrong.child_exit!=2)return 5;
    q=req(5);q.baseline=std::string(64,'0');auto mismatch=observe(image,q);if(mismatch.valid||!mismatch.read||mismatch.child_exit!=2)return 6;
    q=req(6);q.deadline_ms=GetTickCount64();auto old=observe(image,q);if(old.valid||old.read)return 7;
    std::puts("P6 proof 6 cases PASS: positive+exact baseline, wrong nonce, wrong profile, wrong fingerprint, expired; GET only; no authority");
    return 0;
}
#endif
}
#ifndef TVLED_P6_OBSERVER_LIBRARY_ONLY
int main(int argc,char**argv){
    if(argc==2&&!std::strcmp(argv[1],"--p6-get-selftest"))return tvled_v8::proof::selftest();
    return tvled_v8::proof::child(argc,argv);
}
#endif
