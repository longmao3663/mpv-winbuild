// SPDX-License-Identifier: GPL-2.0-or-later
// Actual OS role handles; mock-only admission and STOP.
#include "tvled-v8-p6-owner-session.h"
#include <cwchar>
#include <cstdio>
#include <string>
using namespace tvled_v8::p6_owner_session;
namespace {
std::wstring exe(){wchar_t p[32768]{};auto n=GetModuleFileNameW(nullptr,p,32768);return n&&n<32768?std::wstring(p,n):std::wstring{};}
HANDLE parse(const wchar_t*t){wchar_t*end{};auto n=std::wcstoull(t,&end,10);return n&&end&&!*end?reinterpret_cast<HANDLE>(static_cast<uintptr_t>(n)):nullptr;}
struct Idle {
    Handle until{CreateEventW(nullptr,TRUE,FALSE,nullptr)};
    LaunchedRole role;
    ~Idle(){if(role.process.ok()){SetEvent(until.h);if(WaitForSingleObject(role.process.h,1200)!=WAIT_OBJECT_0){
        if(identify(role.process.h)==role.actor&&same_image(role.process.h))TerminateProcess(role.process.h,71);
        WaitForSingleObject(role.process.h,1000);}}}
    bool start(){return until.ok()&&launch_suspended(exe(),L"--p6-owner-qa-idle "+handle_argument(until.h),{until.h},role)&&ResumeThread(role.thread.h)!=DWORD(-1);}
    bool kill_own(){return identify(role.process.h)==role.actor&&same_image(role.process.h)&&
        TerminateProcess(role.process.h,71)&&WaitForSingleObject(role.process.h,1500)==WAIT_OBJECT_0;}
};
bool mutex_conflict(){
    Handle dummy{CreateEventW(nullptr,TRUE,FALSE,nullptr)};
    LaunchedRole role;
    if(!launch_suspended(exe(),L"--p6-owner-qa-lock",{dummy.h},role)||ResumeThread(role.thread.h)==DWORD(-1)||
        WaitForSingleObject(role.process.h,1500)!=WAIT_OBJECT_0)return false;
    DWORD code{};return GetExitCodeProcess(role.process.h,&code)&&code==12;
}
enum class Mode{normal,expiry,control_death,observer_death};
bool run(const std::wstring&qa,Mode mode){
    Idle control,observer;
    if(!control.start()||!observer.start())return false;
    auto c=RetainedProcess::open_verified(control.role.actor),o=RetainedProcess::open_verified(observer.role.actor);
    if(!c.live()||!o.live())return false;
    OwnerSession s; Bytes32 ep{};ep[0]=0x31;ep[31]=0x42;
    Nonce nonce{};if(!random_nonce(nonce))return false;
    const uint64_t start=GetTickCount64();
    const uint64_t entry=start+(mode==Mode::expiry?1100:4500);
    const uint64_t recovery=entry+(mode==Mode::observer_death?1000:2500);
    if(!s.start(std::move(c),std::move(o),ep,nonce,42,entry,recovery,exe())){std::puts("start failed");return false;}
    const auto&b=s.binding();if(!(b.nonce==nonce)||b.generation!=42||b.entry_until!=entry||b.recovery_until!=recovery||
        !(b.owner==current_identity())||!s.entry_ready())return false;
    bool journal_ok=true;
    std::wstring journal=qa+L"\\v8-p6-owner-session-"+hex_nonce(nonce)+L".bin";
    if(mode==Mode::normal){
        EvidenceJournal j;
        std::string synthetic_pair="MOCK complete-baseline bytes independent observer snapshot";uint64_t flushed{},now=GetTickCount64();
        const auto text=EvidenceJournal::consent_text(nonce);
        journal_ok=j.create_new(journal,b)&&j.append(Kind::baseline,1,b.observer,now,now,synthetic_pair.data(),synthetic_pair.size(),entry,flushed)&&
            !j.consume_mock_once(L"INCORRECT",entry,flushed)&&j.consume_mock_once(text,entry,flushed)&&
            j.consent_recorded()&&!j.manual_consent_recorded()&&!j.consume_mock_once(text,entry,flushed)&&
            !j.append(Kind::intent,2,b.observer,now,now,synthetic_pair.data(),synthetic_pair.size(),entry,flushed)&&
            j.append(Kind::intent,2,b.owner,now,now,synthetic_pair.data(),synthetic_pair.size(),entry,flushed)&&
            mutex_conflict();
        if(!journal_ok)return false;
        // Same pathname and nonce cannot be reused even when first handle is open.
        EvidenceJournal duplicate;if(duplicate.create_new(journal,b))return false;
    }
    StopTrigger expected=StopTrigger::user_cancel;
    if(mode==Mode::normal){if(!s.request_stop()||s.entry_ready())return false;}
    if(mode==Mode::expiry){expected=StopTrigger::lease_expired;}
    if(mode==Mode::control_death){expected=StopTrigger::control_dead;if(!control.kill_own())return false;}
    if(mode==Mode::observer_death){if(!observer.kill_own()||!s.request_stop())return false;}
    StopWire proof{};
    if(!s.wait_stop(proof,recovery)||proof.trigger!=expected||!(proof.nonce==nonce)||!(proof.actor==b.sentinel))return false;
    DWORD rc{};
    if(mode==Mode::observer_death){
        if(s.recovery_ready()||s.acknowledge()||WaitForSingleObject(s.sentinel_handle(),6000)!=WAIT_OBJECT_0||
            !GetExitCodeProcess(s.sentinel_handle(),&rc)||rc!=19)return false;
    }else{
        if(!s.recovery_ready()||!s.acknowledge()||!GetExitCodeProcess(s.sentinel_handle(),&rc)||rc!=0)return false;
    }
    std::printf("mode=%u PASS owner=%llu control=%llu observer=%llu sentinel=%llu trigger=%u stop_seq=%llu sentinel_rc=%lu "
        "entry=%llu recovery=%llu issued=%llu journal_negative_checks=%u physical_authority=0\n",
        unsigned(mode),static_cast<unsigned long long>(b.owner.pid),static_cast<unsigned long long>(b.controller.pid),
        static_cast<unsigned long long>(b.observer.pid),static_cast<unsigned long long>(b.sentinel.pid),
        unsigned(proof.trigger),static_cast<unsigned long long>(proof.sequence),static_cast<unsigned long>(rc),
        static_cast<unsigned long long>(b.entry_until),static_cast<unsigned long long>(b.recovery_until),
        static_cast<unsigned long long>(proof.issued_ms),mode==Mode::normal?1u:0u);
    return true;
}
}
int wmain(int argc,wchar_t**argv){
    if(argc>=2&&!std::wcscmp(argv[1],L"--p6-owner-sentinel"))return sentinel_entry(argc,argv);
    if(argc==3&&!std::wcscmp(argv[1],L"--p6-owner-qa-idle")){
        Handle h(parse(argv[2]));return h.ok()&&WaitForSingleObject(h.h,15000)==WAIT_OBJECT_0?0:19;
    }
    if(argc==2&&!std::wcscmp(argv[1],L"--p6-owner-qa-lock")){
        OwnerLock lock;Bytes32 x{};x[0]=77;return lock.acquire(x)?0:12;
    }
    if(argc!=3||std::wcscmp(argv[1],L"--p6-owner-session-selftest"))return 64;
    for(auto m:{Mode::normal,Mode::expiry,Mode::control_death,Mode::observer_death})if(!run(argv[2],m)){
        std::printf("mode=%u FAIL\n",unsigned(m));return 1;
    }
    std::puts("owner_session_os_cases=4 physical_setter_calls=0 physical_authority=0");return 0;
}
