// SPDX-License-Identifier: GPL-2.0-or-later
// Win32 protocol plumbing only. No display calls, no physical authority issuer.
#include "tvled-v8-p6-owner-session.h"
#include <bcrypt.h>
#include "tvled-v8-p6-qa-operator-grant.h"
#include <algorithm>
#include <cwchar>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <atomic>
#include <cstddef>
namespace tvled_v8::p6_owner_session {
constexpr uint32_t stop_magic=0x50365354, journal_magic=0x50364a52;
bool Identity::valid()const{return pid&&birth;}
bool Identity::operator==(const Identity&o)const{return pid==o.pid&&birth==o.birth&&session==o.session;}
bool Nonce::operator==(const Nonce&o)const{return hi==o.hi&&lo==o.lo;}
bool Binding::valid()const{
    if(!(nonce.hi||nonce.lo)||!generation||!start_ms||entry_until<=start_ms||entry_until-start_ms>15000||
       recovery_until<=entry_until||recovery_until-entry_until>8000||
       std::all_of(endpoint.begin(),endpoint.end(),[](auto c){return c==0;}))return false;
    std::array<Identity,4> actors{owner,sentinel,controller,observer};
    for(size_t i=0;i<actors.size();++i){
        if(!actors[i].valid()||actors[i].session!=owner.session)return false;
        for(size_t j=0;j<i;++j)if(actors[i].pid==actors[j].pid)return false;
    }
    return true;
}
Handle::~Handle(){reset();}
Handle::Handle(Handle&&o)noexcept:h(o.h){o.h=nullptr;}
Handle&Handle::operator=(Handle&&o)noexcept{if(this!=&o){reset();h=o.h;o.h=nullptr;}return *this;}
bool Handle::ok()const{return h&&h!=INVALID_HANDLE_VALUE;}
void Handle::reset(){if(ok())CloseHandle(h);h=nullptr;}
Identity identify(HANDLE h){
    FILETIME b{},e{},k{},u{};DWORD pid=GetProcessId(h),session{};
    if(!pid||!GetProcessTimes(h,&b,&e,&k,&u)||!ProcessIdToSessionId(pid,&session))return {};
    return {pid,(uint64_t(b.dwHighDateTime)<<32)|b.dwLowDateTime,session};
}
Identity current_identity(){return identify(GetCurrentProcess());}
bool same_image(HANDLE h){
    wchar_t self[32768]{},other[32768]{};DWORD n=32768,m=GetModuleFileNameW(nullptr,self,32768);
    return m&&m<32768&&QueryFullProcessImageNameW(h,0,other,&n)&&_wcsicmp(self,other)==0;
}
static bool exact_dead(HANDLE h,const Identity&i){
    FILETIME b{},e{},k{},u{};
    return WaitForSingleObject(h,0)==WAIT_OBJECT_0&&GetProcessId(h)==i.pid&&
        GetProcessTimes(h,&b,&e,&k,&u)&&((uint64_t(b.dwHighDateTime)<<32)|b.dwLowDateTime)==i.birth;
}
static bool matches(HANDLE h,const std::wstring&path){
    if(path.empty())return same_image(h);
    wchar_t image[32768]{};DWORD n=32768;
    return QueryFullProcessImageNameW(h,0,image,&n)&&!_wcsicmp(image,path.c_str());
}
RetainedProcess RetainedProcess::adopt_verified(Handle&&h,const Identity&i,const std::wstring&image){
    RetainedProcess out;
    if(h.ok()&&i.valid()&&WaitForSingleObject(h.h,0)==WAIT_TIMEOUT&&identify(h.h)==i&&matches(h.h,image)){
        out.expected_image=image;
        out.process=std::move(h);out.bound=i;
    }
    return out;
}
RetainedProcess RetainedProcess::open_verified(const Identity&i){
    return adopt_verified(Handle(OpenProcess(SYNCHRONIZE|PROCESS_QUERY_LIMITED_INFORMATION,FALSE,static_cast<DWORD>(i.pid))),i);
}
bool RetainedProcess::live()const{
    return process.ok()&&WaitForSingleObject(process.h,0)==WAIT_TIMEOUT&&identify(process.h)==bound&&matches(process.h,expected_image);
}
bool RetainedProcess::dead()const{return process.ok()&&exact_dead(process.h,bound);}
std::wstring hex_digest(const Bytes32& b){
    const wchar_t* digits=L"0123456789abcdef";std::wstring out;
    for(auto x:b){out+=digits[x>>4];out+=digits[x&15];}return out;
}
std::wstring hex_nonce(Nonce n){wchar_t text[33]{};std::swprintf(text,33,L"%016llx%016llx",
    static_cast<unsigned long long>(n.hi),static_cast<unsigned long long>(n.lo));return text;}
std::wstring handle_argument(HANDLE h){return std::to_wstring(reinterpret_cast<uintptr_t>(h));}
static std::atomic<bool> local_owner_busy{false};
OwnerLock::~OwnerLock(){
    if(thread==GetCurrentThreadId()){
        if(target_owned)ReleaseMutex(target.h);
        if(guard_owned)ReleaseMutex(guard.h);
        if(app_owned)ReleaseMutex(app.h);
        if(local_owned)local_owner_busy.store(false);
    }
}
static bool acquire_mutex(HANDLE h){
    DWORD w=WaitForSingleObject(h,0);
    if(w==WAIT_ABANDONED){ReleaseMutex(h);return false;} // never reuse uncertain physical ownership
    return w==WAIT_OBJECT_0;
}
bool OwnerLock::acquire(const Bytes32&ep){
    if(thread||std::all_of(ep.begin(),ep.end(),[](auto x){return x==0;}))return false;
    bool free=false;
    if(!local_owner_busy.compare_exchange_strong(free,true))return false;
    local_owned=true;thread=GetCurrentThreadId();
    app=Handle(CreateMutexW(nullptr,FALSE,L"Global\\YUPlayer.TVled.P6.Owner"));
    if(!app.ok()||!(app_owned=acquire_mutex(app.h)))return false;
    guard=Handle(CreateMutexW(nullptr,FALSE,L"Local\\YUPlayer.TVled.V8.Owner"));
    if(!guard.ok()||!(guard_owned=acquire_mutex(guard.h)))return false;
    std::wstring name=L"Global\\YUPlayer.TVled.P6.Target."+hex_digest(ep);
    target=Handle(CreateMutexW(nullptr,FALSE,name.c_str()));
    if(!target.ok()||!(target_owned=acquire_mutex(target.h)))return false;
    return holds_current_thread();
}
bool OwnerLock::holds_current_thread()const{return app_owned&&guard_owned&&target_owned&&thread==GetCurrentThreadId();}
bool random_nonce(Nonce&n){
    return BCryptGenRandom(nullptr,reinterpret_cast<PUCHAR>(&n),sizeof(n),BCRYPT_USE_SYSTEM_PREFERRED_RNG)>=0&&(n.hi||n.lo);
}
bool random_secret(Bytes32&n){return BCryptGenRandom(nullptr,n.data(),static_cast<ULONG>(n.size()),BCRYPT_USE_SYSTEM_PREFERRED_RNG)>=0;}
static bool digest(const void*buf,size_t size,Bytes32&out,const Bytes32*key){
    if(size>MAXDWORD||(!buf&&size))return false;
    BCRYPT_ALG_HANDLE alg{};BCRYPT_HASH_HANDLE hash{};DWORD bytes{},returned{};
    bool ok=BCryptOpenAlgorithmProvider(&alg,BCRYPT_SHA256_ALGORITHM,nullptr,key?BCRYPT_ALG_HANDLE_HMAC_FLAG:0)>=0&&
        BCryptGetProperty(alg,BCRYPT_OBJECT_LENGTH,reinterpret_cast<PUCHAR>(&bytes),sizeof(bytes),&returned,0)>=0&&bytes>0&&bytes<=65536;
    std::vector<unsigned char> storage(bytes);
    if(ok)ok=BCryptCreateHash(alg,&hash,storage.data(),bytes,key?const_cast<PUCHAR>(key->data()):nullptr,
        key?static_cast<ULONG>(key->size()):0,0)>=0;
    if(ok&&size)ok=BCryptHashData(hash,static_cast<PUCHAR>(const_cast<void*>(buf)),static_cast<ULONG>(size),0)>=0;
    if(ok)ok=BCryptFinishHash(hash,out.data(),static_cast<ULONG>(out.size()),0)>=0;
    if(hash)BCryptDestroyHash(hash);if(alg)BCryptCloseAlgorithmProvider(alg,0);
    return ok;
}
bool sha256(const void*p,size_t n,Bytes32&out){return digest(p,n,out,nullptr);}
static bool equal_mac(const Bytes32&a,const Bytes32&b){unsigned diff=0;for(size_t i=0;i<a.size();++i)diff|=a[i]^b[i];return diff==0;}
bool seal_stop(const Binding&b,const Bytes32&secret,StopTrigger why,uint64_t issued,StopWire&out){
    if(!b.valid()||!(current_identity()==b.sentinel)||issued<b.start_ms||issued>=b.recovery_until||
        (why!=StopTrigger::user_cancel&&why!=StopTrigger::lease_expired&&why!=StopTrigger::control_dead)||
        (why==StopTrigger::lease_expired&&issued<b.entry_until))return false;
    out={};out.magic=stop_magic;out.version=1;out.nonce=b.nonce;out.generation=b.generation;out.sequence=1;
    out.entry_until=b.entry_until;out.recovery_until=b.recovery_until;out.issued_ms=issued;out.actor=b.sentinel;
    out.owner=b.owner;out.controller=b.controller;out.endpoint=b.endpoint;out.trigger=why;
    return digest(&out,offsetof(StopWire,mac),out.mac,&secret);
}
bool verify_stop(const Binding&b,const Bytes32&secret,const RetainedProcess&sentinel,const StopWire&w,uint64_t now){
    if(!b.valid()||!sentinel.live()||!(sentinel.identity()==b.sentinel)||w.magic!=stop_magic||w.version!=1||
        !(w.nonce==b.nonce)||w.generation!=b.generation||w.sequence!=1||w.entry_until!=b.entry_until||
        w.recovery_until!=b.recovery_until||w.issued_ms<b.start_ms||w.issued_ms>now||now>=b.recovery_until||
        !(w.actor==b.sentinel)||!(w.owner==b.owner)||!(w.controller==b.controller)||w.endpoint!=b.endpoint||
        (w.trigger!=StopTrigger::user_cancel&&w.trigger!=StopTrigger::lease_expired&&w.trigger!=StopTrigger::control_dead)||
        (w.trigger==StopTrigger::lease_expired&&w.issued_ms<b.entry_until)||w.reserved)return false;
    Bytes32 mac{};return digest(&w,offsetof(StopWire,mac),mac,&secret)&&equal_mac(mac,w.mac);
}
bool request_stop(StopChannel&c,const RetainedProcess&s,StopWire&out,uint64_t now){
    if(c.ready!=1||c.published!=1)return false;
    MemoryBarrier();out=c.stop;return verify_stop(c.binding,c.secret,s,out,now);
}
static DWORD ms_until(uint64_t until){
    auto now=GetTickCount64();return until>now?static_cast<DWORD>(std::min<uint64_t>(until-now,MAXDWORD-1)):0;
}
// Relative kernel timeouts may expire one tick before GetTickCount64
// reaches the absolute deadline. Recheck without moving that deadline.
static DWORD wait_until(DWORD count,const HANDLE*handles,uint64_t until){
    DWORD rc;
    do{
        rc=WaitForMultipleObjects(count,handles,FALSE,ms_until(until));
    }while(rc==WAIT_TIMEOUT&&GetTickCount64()<until);
    return rc;
}
DWORD sentinel_wait(StopChannel&c,const RetainedProcess&owner,const RetainedProcess&controller,
                    HANDLE cancel,HANDLE ready,HANDLE stopped,HANDLE acknowledged){
    const auto&b=c.binding;
    if(!b.valid()||!(current_identity()==b.sentinel)||!(owner.identity()==b.owner)||
        !(controller.identity()==b.controller)||!owner.live()||!controller.live()||GetTickCount64()>=b.entry_until)
        return 10;
    InterlockedExchange(&c.ready,1);if(!SetEvent(ready))return 11;
    HANDLE waits[]{owner.get(),controller.get(),cancel};
    DWORD event=wait_until(3,waits,b.entry_until);
    if(event==WAIT_OBJECT_0||!owner.live())return 20; // dead owner: never issue a cross-process revert
    StopTrigger trigger=event==WAIT_OBJECT_0+1?StopTrigger::control_dead:
        event==WAIT_OBJECT_0+2?StopTrigger::user_cancel:
        event==WAIT_TIMEOUT?StopTrigger::lease_expired:StopTrigger::none;
    InterlockedExchange(&c.dispatch,-1); // wins against any uncommitted entry
    StopWire proof{};
    if(!seal_stop(b,c.secret,trigger,GetTickCount64(),proof)||c.published)return 12;
    c.stop=proof;MemoryBarrier();if(InterlockedCompareExchange(&c.published,1,0)!=0)return 13;
    if(!SetEvent(stopped))return 14;
    HANDLE finish[]{acknowledged,owner.get()};
    DWORD result=wait_until(2,finish,b.recovery_until);
    if(result==WAIT_OBJECT_0&&c.ack==1)return 0;
    return result==WAIT_OBJECT_0+1?20:19;
}
bool launch_suspended(const std::wstring& exe,const std::wstring& args,
                      const std::vector<HANDLE>& whitelist,LaunchedRole&out,bool attach_current_console){
    if(exe.empty()||exe.find(L'"')!=std::wstring::npos||whitelist.empty()||whitelist.size()>16)return false;
    static std::mutex lock;std::lock_guard<std::mutex> guard(lock);
    std::vector<DWORD> old(whitelist.size());size_t set=0;
    for(;set<whitelist.size();++set){
        if(!GetHandleInformation(whitelist[set],&old[set])||
           !SetHandleInformation(whitelist[set],HANDLE_FLAG_INHERIT,HANDLE_FLAG_INHERIT))break;
    }
    auto restore=[&](){for(size_t i=0;i<set;++i)SetHandleInformation(whitelist[i],HANDLE_FLAG_INHERIT,old[i]&HANDLE_FLAG_INHERIT);};
    if(set!=whitelist.size()){restore();return false;}
    SIZE_T size{};InitializeProcThreadAttributeList(nullptr,1,0,&size);
    if(!size){restore();return false;}
    std::vector<unsigned char> bytes(size);
    auto* attrs=reinterpret_cast<PPROC_THREAD_ATTRIBUTE_LIST>(bytes.data());
    if(!InitializeProcThreadAttributeList(attrs,1,0,&size)){restore();return false;}
    bool ok=UpdateProcThreadAttribute(attrs,0,PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
        const_cast<HANDLE*>(whitelist.data()),whitelist.size()*sizeof(HANDLE),nullptr,nullptr)!=FALSE;
    std::wstring cmd=L"\""+exe+L"\" "+args;std::vector<wchar_t> mutable_cmd(cmd.begin(),cmd.end());mutable_cmd.push_back(0);
    STARTUPINFOEXW si{};si.StartupInfo.cb=sizeof(si);si.lpAttributeList=attrs;PROCESS_INFORMATION pi{};
    if(ok)ok=CreateProcessW(exe.c_str(),mutable_cmd.data(),nullptr,nullptr,TRUE,
        CREATE_SUSPENDED|EXTENDED_STARTUPINFO_PRESENT|(attach_current_console?0:CREATE_NO_WINDOW),nullptr,nullptr,&si.StartupInfo,&pi)!=FALSE;
    DeleteProcThreadAttributeList(attrs);restore();if(!ok)return false;
    out.process=Handle(pi.hProcess);out.thread=Handle(pi.hThread);out.actor=identify(pi.hProcess);
    if(!out.actor.valid()){TerminateProcess(pi.hProcess,10);WaitForSingleObject(pi.hProcess,1000);return false;}
    return true;
}
bool EvidenceJournal::create_new(const std::wstring&path,const Binding&b){
    if(file.ok()||!b.valid()||!(current_identity()==b.owner)||GetTickCount64()>=b.entry_until)return false;
    file=Handle(CreateFileW(path.c_str(),GENERIC_WRITE|GENERIC_READ,FILE_SHARE_READ,nullptr,CREATE_NEW,
        FILE_ATTRIBUTE_NORMAL|FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
    if(!file.ok())return false;binding=b;return true;
}
bool EvidenceJournal::append_raw(Kind kind,uint64_t op,const Identity&actor,uint64_t begin,uint64_t end,
                                 const void*data,size_t size,uint64_t until,uint64_t&flushed){
    const auto now=GetTickCount64();
    if(!file.ok()||poisoned||!binding.valid()||!(current_identity()==binding.owner)||!op||!size||
        !data||size>max_payload||begin>end||end>now||now>=until||until>binding.recovery_until)return false;
    RecordHeader r{};r.magic=journal_magic;r.version=1;r.kind=kind;r.size=static_cast<uint32_t>(size);
    r.nonce=binding.nonce;r.generation=binding.generation;r.sequence=seq+1;r.operation=op;
    r.begin_ms=begin;r.end_ms=end;r.written_ms=now;r.actor=actor;r.writer=binding.owner;r.endpoint=binding.endpoint;
    if(!sha256(data,size,r.payload_sha)||!sha256(&r,offsetof(RecordHeader,header_sha),r.header_sha))return false;
    // One complete record per write. The explicit flush remains mandatory.
    std::vector<unsigned char> record(sizeof(r)+size);
    std::memcpy(record.data(),&r,sizeof(r));std::memcpy(record.data()+sizeof(r),data,size);
    LARGE_INTEGER zero{};DWORD n{};
    if(!SetFilePointerEx(file.h,zero,nullptr,FILE_END)||
       !WriteFile(file.h,record.data(),DWORD(record.size()),&n,nullptr)||n!=record.size()||
       !FlushFileBuffers(file.h)){
        poisoned=true;return false;
    }
    flushed=GetTickCount64();++seq;
    if(flushed>=until){poisoned=true;return false;}return true;
}
bool EvidenceJournal::append(Kind kind,uint64_t op,const Identity&actor,uint64_t begin,uint64_t end,
                             const void*data,size_t size,uint64_t until,uint64_t&flushed){
    if(kind==Kind::baseline){
        if(baseline||consent||!(actor==binding.observer)||until>binding.entry_until)return false;
        baseline=append_raw(kind,op,actor,begin,end,data,size,until,flushed);return baseline;
    }
    if(kind==Kind::session)return !seq&&actor==binding.owner&&append_raw(kind,op,actor,begin,end,data,size,until,flushed);
    if(!consent||kind==Kind::consent||kind==Kind::mock_consent||kind==Kind::qa_operator_consent)return false;
    if(((kind==Kind::observation||kind==Kind::dispatch_proof)&&!(actor==binding.observer))||
       (kind==Kind::stop&&!(actor==binding.sentinel))||
       ((kind==Kind::intent||kind==Kind::receipt||kind==Kind::not_dispatched)&&!(actor==binding.owner)))return false;
    return append_raw(kind,op,actor,begin,end,data,size,until,flushed);
}
std::wstring EvidenceJournal::consent_text(Nonce n){return L"I ACCEPT ONE P6 TIMING TRIAL "+hex_nonce(n);}
bool EvidenceJournal::consume_mock_once(const std::wstring& phrase,uint64_t until,uint64_t&flushed){
    if(!baseline||consent||phrase!=consent_text(binding.nonce)||until>binding.entry_until)return false;
    auto now=GetTickCount64();
    consent=append_raw(Kind::mock_consent,1,binding.owner,now,now,phrase.data(),phrase.size()*sizeof(wchar_t),until,flushed);
    return consent; // never sets manual_consent
}
bool EvidenceJournal::consume_console_once(uint64_t until,uint64_t&flushed){
    if(!baseline||consent||until>binding.entry_until||GetTickCount64()>=until)return false;
    Handle console(CreateFileW(L"CONIN$",GENERIC_READ|GENERIC_WRITE,FILE_SHARE_READ|FILE_SHARE_WRITE,
                               nullptr,OPEN_EXISTING,0,nullptr));
    HANDLE input=console.h;DWORD mode{};
    if(!console.ok()||!GetConsoleMode(input,&mode)||!FlushConsoleInputBuffer(input))return false;
    const auto phrase=consent_text(binding.nonce);
    std::printf("Enter exactly once: %ls\n",phrase.c_str());std::fflush(stdout);
    std::wstring entered;
    for(;;){
        INPUT_RECORD record{};DWORD count{};
        if(GetTickCount64()>=until||wait_until(1,&input,until)!=WAIT_OBJECT_0||
           !ReadConsoleInputW(input,&record,1,&count)||count!=1)return false;
        if(record.EventType!=KEY_EVENT||!record.Event.KeyEvent.bKeyDown)continue;
        wchar_t c=record.Event.KeyEvent.uChar.UnicodeChar;
        if(!c)continue;
        if(c==L'\r')break;
        if(entered.size()>=phrase.size()||c!=phrase[entered.size()])return false;
        entered+=c;
    }
    if(entered!=phrase)return false;
    const auto now=GetTickCount64();
    consent=append_raw(Kind::consent,1,binding.owner,now,now,entered.data(),entered.size()*sizeof(wchar_t),until,flushed);
    manual_consent=consent;return manual_consent;
}
bool EvidenceJournal::consume_qa_once(const std::wstring& image,const std::wstring& id,const std::string& self_sha,
                                      const std::string& roles_sha,uint64_t until,uint64_t&flushed){
#if defined(TVLED_P6_MANUAL_QUALIFIED) && TVLED_P6_MANUAL_QUALIFIED && !defined(TVLED_P63_FAKE) && !defined(TVLED_P63_ROLES)
    if(!baseline||consent||until>binding.entry_until||GetTickCount64()>=until)return false;
    std::string receipt;
    if(!p6_qa_grant::take(std::filesystem::path(image).parent_path(),id,self_sha,roles_sha,binding,receipt))return false;
    const auto now=GetTickCount64();
    consent=append_raw(Kind::qa_operator_consent,1,binding.owner,now,now,receipt.data(),receipt.size(),until,flushed);
    qa_operator_consent=consent;return consent;
#else
    (void)image;(void)id;(void)self_sha;(void)roles_sha;(void)until;(void)flushed;return false;
#endif
}
static Handle event(){return Handle(CreateEventW(nullptr,TRUE,FALSE,nullptr));}
OwnerSession::~OwnerSession(){
    // No destructor mutates a display or blindly kills a native worker. The
    // child waits the fixed deadline and independently notices actual owner death.
    SecureZeroMemory(stop_key.data(),stop_key.size());
    if(channel){
        if(finished||sentinel.dead())SecureZeroMemory(channel->secret.data(),channel->secret.size());
        else if(cancel.ok())SetEvent(cancel.h); // request STOP only, no claim of restoration
        UnmapViewOfFile(channel);
    }
}
bool OwnerSession::start(RetainedProcess&&control,RetainedProcess&&observed,const Bytes32&endpoint,
                         uint64_t entry_ms,uint64_t recovery_ms,const std::wstring&exe){
    Nonce nonce{};const auto now=GetTickCount64();
    if(!entry_ms||entry_ms>15000||!recovery_ms||recovery_ms>8000||!random_nonce(nonce))return false;
    return start(std::move(control),std::move(observed),endpoint,nonce,1,now+entry_ms,now+entry_ms+recovery_ms,exe);
}
bool OwnerSession::start(RetainedProcess&&control,RetainedProcess&&observed,const Bytes32&endpoint,
                         Nonce nonce,uint64_t generation,uint64_t absolute_entry,uint64_t absolute_recovery,
                         const std::wstring&exe){
    const auto start_ms=GetTickCount64();
    if(channel||!(nonce.hi||nonce.lo)||!generation||absolute_entry<=start_ms||absolute_entry-start_ms>15000||
        absolute_recovery<=absolute_entry||absolute_recovery-absolute_entry>8000||!control.live()||!observed.live()||
        !lock.acquire(endpoint))return false;
    controller=std::move(control);observer=std::move(observed);
    owner_handle=Handle(OpenProcess(SYNCHRONIZE|PROCESS_QUERY_LIMITED_INFORMATION,FALSE,GetCurrentProcessId()));
    mapping=Handle(CreateFileMappingW(INVALID_HANDLE_VALUE,nullptr,PAGE_READWRITE,0,sizeof(StopChannel),nullptr));
    cancel=event();ready=event();stopped=event();ack=event();
    if(!owner_handle.ok()||!mapping.ok()||!cancel.ok()||!ready.ok()||!stopped.ok()||!ack.ok())return false;
    channel=static_cast<StopChannel*>(MapViewOfFile(mapping.h,FILE_MAP_ALL_ACCESS,0,0,sizeof(StopChannel)));
    if(!channel)return false;std::memset(channel,0,sizeof(*channel));
    bound.nonce=nonce;if(!random_secret(stop_key))return false;channel->secret=stop_key;
    std::wstring args=L"--p6-owner-sentinel "+hex_nonce(bound.nonce);
    std::vector<HANDLE> handles{mapping.h,owner_handle.h,controller.get(),cancel.h,ready.h,stopped.h,ack.h};
    for(HANDLE h:handles)args+=L" "+handle_argument(h);
    LaunchedRole child;
    if(!launch_suspended(exe,args,handles,child))return false;
    bound.owner=current_identity();bound.controller=controller.identity();bound.observer=observer.identity();
    bound.sentinel=child.actor;bound.endpoint=endpoint;bound.generation=generation;bound.start_ms=start_ms;
    bound.entry_until=absolute_entry;bound.recovery_until=absolute_recovery;
    if(!bound.valid()){TerminateProcess(child.process.h,10);WaitForSingleObject(child.process.h,1500);return false;}
    channel->binding=bound;MemoryBarrier();
    sentinel=RetainedProcess::adopt_verified(std::move(child.process),bound.sentinel,exe);
    if(!sentinel.live()||ResumeThread(child.thread.h)==DWORD(-1))return false;
    HANDLE waits[]{ready.h,sentinel.get()};
    if(wait_until(2,waits,std::min<uint64_t>(GetTickCount64()+1500,bound.entry_until))!=WAIT_OBJECT_0||
       channel->ready!=1||!sentinel.live())return false;
    return entry_ready();
}
bool OwnerSession::entry_ready()const{
    return channel&&bound.valid()&&lock.holds_current_thread()&&current_identity()==bound.owner&&
        controller.live()&&observer.live()&&sentinel.live()&&channel->dispatch>=0&&channel->ready==1&&!channel->published&&WaitForSingleObject(cancel.h,0)==WAIT_TIMEOUT&&
        GetTickCount64()<bound.entry_until&&!stop_verified&&!finished;
}
// Linearization point shared by console cancellation, sentinel and owner.
// A winning call is in flight. STOP cannot preempt a synchronous driver call.
bool OwnerSession::commit_entry(LONG ordinal)const{
    return (ordinal==1||ordinal==2)&&entry_ready()&&
        InterlockedCompareExchange(&channel->dispatch,ordinal,ordinal-1)==ordinal-1;
}
bool OwnerSession::proof(StopWire&wire)const{
    if(!channel||channel->dispatch!=-1||channel->ready!=1||channel->published!=1)return false;
    MemoryBarrier();wire=channel->stop;
    return verify_stop(bound,stop_key,sentinel,wire,GetTickCount64());
}
bool OwnerSession::recovery_ready()const{
    StopWire wire{};
    return channel&&bound.valid()&&lock.holds_current_thread()&&current_identity()==bound.owner&&observer.live()&&
        sentinel.live()&&stop_verified&&!finished&&proof(wire);
}
bool OwnerSession::request_stop(){if(channel)InterlockedExchange(&channel->dispatch,-1);return channel&&lock.holds_current_thread()&&sentinel.live()&&!finished&&SetEvent(cancel.h);}
bool OwnerSession::wait_stop(StopWire&proof,uint64_t until){
    if(!channel||finished||!lock.holds_current_thread()||until>bound.recovery_until||GetTickCount64()>=until)return false;
    HANDLE waits[]{stopped.h,sentinel.get()};
    if(wait_until(2,waits,until)!=WAIT_OBJECT_0)return false;
    stop_verified=this->proof(proof);
    return stop_verified;
}
bool OwnerSession::acknowledge(){
    if(!recovery_ready())return false;
    InterlockedExchange(&channel->ack,1);finished=SetEvent(ack.h)!=FALSE;
    if(!finished)return false;
    DWORD rc{};
    HANDLE process=sentinel.get();
    return wait_until(1,&process,bound.recovery_until)==WAIT_OBJECT_0&&
        sentinel.dead()&&GetExitCodeProcess(sentinel.get(),&rc)&&rc==0&&GetTickCount64()<bound.recovery_until;
}
static HANDLE parse_handle(const wchar_t*t){
    wchar_t*end{};auto n=std::wcstoull(t,&end,10);
    if(!n||!end||*end||n>UINTPTR_MAX)return nullptr;
    return reinterpret_cast<HANDLE>(static_cast<uintptr_t>(n));
}
int sentinel_entry(int argc,wchar_t**argv){
    if(argc!=10||std::wcscmp(argv[1],L"--p6-owner-sentinel")!=0)return 64;
    Handle map(parse_handle(argv[3])),owner_handle(parse_handle(argv[4])),controller_handle(parse_handle(argv[5])),
        cancel(parse_handle(argv[6])),ready(parse_handle(argv[7])),stopped(parse_handle(argv[8])),ack(parse_handle(argv[9]));
    if(!map.ok()||!owner_handle.ok()||!controller_handle.ok()||!cancel.ok()||!ready.ok()||!stopped.ok()||!ack.ok())return 10;
    auto*c=static_cast<StopChannel*>(MapViewOfFile(map.h,FILE_MAP_ALL_ACCESS,0,0,sizeof(StopChannel)));
    if(!c)return 10;auto binding=c->binding;
    int rc=10;
    if(binding.valid()&&hex_nonce(binding.nonce)==argv[2]&&current_identity()==binding.sentinel){
        std::wstring parent;
#ifdef TVLED_P63_ROLES
        wchar_t path[32768]{};DWORD n=GetModuleFileNameW(nullptr,path,32768);
        if(n<=10||n>=32768||_wcsicmp(path+n-10,L".roles.exe"))return 10;
        parent.assign(path,n-10);
#endif
        auto o=RetainedProcess::adopt_verified(std::move(owner_handle),binding.owner,parent);
        auto p=RetainedProcess::adopt_verified(std::move(controller_handle),binding.controller,parent);
        rc=static_cast<int>(sentinel_wait(*c,o,p,cancel.h,ready.h,stopped.h,ack.h));
#ifdef TVLED_P63_ROLES
        // Independent diagnostic only. No write handle to the owner's log.
        auto log=parent+L"."+hex_nonce(binding.nonce)+L".sentinel";
        Handle f(CreateFileW(log.c_str(),GENERIC_WRITE,FILE_SHARE_READ,nullptr,CREATE_NEW,
                            FILE_FLAG_WRITE_THROUGH|FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
        struct Diagnostic {Binding actors;uint64_t time;int result;LONG published;StopWire stop;};
        Diagnostic d{binding,GetTickCount64(),rc,c->published,c->stop};DWORD written{};
        if(!f.ok()||!WriteFile(f.h,&d,sizeof(d),&written,nullptr)||written!=sizeof(d)||!FlushFileBuffers(f.h))rc=21;
#endif
    }
    UnmapViewOfFile(c);return rc;
}
}
