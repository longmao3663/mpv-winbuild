// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "p1-supervisor-lease.h"
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <bcrypt.h>
#include <string>
#include <string_view>
#include <sstream>
#include <locale>
#pragma comment(lib,"bcrypt.lib")
namespace tvled_p1::supervision {
struct NativeClock final:Clock {
    uint64_t now_ms()const noexcept override{return GetTickCount64();}
};
// Only a single coordinator writes this fresh artifact in the approved QA
// directory. No re-use or delete, no file-based consent. A caller with a
// pending previous session must refuse before creating a new journal. Digest
// chain detects torn/corrupt records; not a substitute for receipt MACs.
class FileJournal final:public Journal {
    HANDLE file_=INVALID_HANDLE_VALUE;
    uint64_t ordinal_{};
    Digest previous_{};
    bool healthy_{true};
    template<class A> static std::string hex(const A& a) {
        constexpr char digits[]="0123456789abcdef";
        std::string s;s.reserve(a.size()*2);
        for(auto c:a){s.push_back(digits[(c>>4)&15]);s.push_back(digits[c&15]);}
        return s;
    }
    static void actor(std::ostringstream& s,const Actor& a){
        s<<' '<<a.pid<<' '<<a.birth<<' '<<a.session<<' '<<hex(a.image);
    }
    static bool hash(std::string_view input,Digest& out) noexcept{
        return BCryptHash(BCRYPT_SHA256_ALG_HANDLE,nullptr,0,
          reinterpret_cast<PUCHAR>(const_cast<char*>(input.data())),ULONG(input.size()),out.data(),ULONG(out.size()))==0;
    }
public:
    FileJournal()=default;
    FileJournal(const FileJournal&)=delete;
    FileJournal& operator=(const FileJournal&)=delete;
    ~FileJournal(){if(file_!=INVALID_HANDLE_VALUE)CloseHandle(file_);}
    bool create_new(const wchar_t* approved_path)noexcept {
        if(!approved_path||!*approved_path||file_!=INVALID_HANDLE_VALUE||!healthy_)return false;
        file_=CreateFileW(approved_path,GENERIC_WRITE,FILE_SHARE_READ,nullptr,CREATE_NEW,
                            FILE_ATTRIBUTE_NORMAL|FILE_FLAG_WRITE_THROUGH|FILE_FLAG_OPEN_REPARSE_POINT,nullptr);
        if(file_==INVALID_HANDLE_VALUE)healthy_=false;
        return healthy_;
    }
    bool append(const Record& r)noexcept override {
        if(!healthy_||file_==INVALID_HANDLE_VALUE)return false;
        try{
            std::ostringstream s;s.imbue(std::locale::classic());auto& b=r.binding;
            s<<"YU-P1-LEASE 2 "<<ordinal_+1<<' '<<hex(previous_)<<' '<<unsigned(r.kind)
             <<' '<<hex(b.key.nonce)<<' '<<b.key.run<<' '<<hex(b.key.target)<<' '<<hex(b.key.baseline)<<' '<<hex(b.key.approval);
            actor(s,b.owner);actor(s,b.controller);actor(s,b.observer);actor(s,b.watchdog);
            s<<' '<<b.start_ms<<' '<<b.hard_until<<' '<<r.seq<<' '<<r.now_ms<<' '<<r.until<<' '<<r.stop_word
             <<' '<<hex(r.owner_state)<<' '<<hex(r.observer_state)<<' '<<hex(r.phase_pair)
             <<' '<<r.phase_epoch<<' '<<r.owner_sample_ms<<' '<<r.observer_sample_ms<<' '<<unsigned(r.phase_class);
            auto line=s.str();Digest next{};
            if(line.size()>4096||!hash(line,next)){healthy_=false;return false;}
            line+=" "+hex(next)+"\n";DWORD wrote{};
            healthy_=WriteFile(file_,line.data(),DWORD(line.size()),&wrote,nullptr)!=FALSE&&
                       wrote==line.size()&&FlushFileBuffers(file_)!=FALSE;
            if(healthy_){previous_=next;++ordinal_;}
            return healthy_;
        }catch(...){healthy_=false;return false;}
    }
};
// Existing retained handles and private role channels stay outside the lease
// model. Native integration supplies a separately authenticated dedicated
// urgent event that is NOT writable through ordinary control text.
struct NativeWaits {
    HANDLE urgent{},owner{},controller{},observer{},watchdog{};
};
inline bool actual_process(HANDLE process,const Actor& expected)noexcept {
    FILETIME birth{},exit{},kernel{},user{};DWORD session{};
    const auto pid=GetProcessId(process);
    if(!pid||!GetProcessTimes(process,&birth,&exit,&kernel,&user)||
       !ProcessIdToSessionId(pid,&session))return false;
    const uint64_t time=(uint64_t(birth.dwHighDateTime)<<32)|birth.dwLowDateTime;
    return expected.pid==pid&&expected.birth==time&&expected.session==session;
}
inline bool verified_waits(const NativeWaits& w,const Binding& b,const Auth& a)noexcept {
    // Image digests still require the pinned/retained verification adapter.
    // The handles here cannot be substituted with ordinary control input.
    return w.urgent&&w.urgent!=INVALID_HANDLE_VALUE&&
        actual_process(w.owner,b.owner)&&actual_process(w.controller,b.controller)&&
        actual_process(w.observer,b.observer)&&actual_process(w.watchdog,b.watchdog)&&
        a.live(b.owner)&&a.live(b.controller)&&a.live(b.observer)&&a.live(b.watchdog);
}
inline Stop native_wait_cancel(const NativeWaits& w,DWORD wait_ms)noexcept {
    HANDLE handles[]{w.urgent,w.owner,w.controller,w.observer,w.watchdog};
    const DWORD rc=WaitForMultipleObjects(5,handles,FALSE,wait_ms);
    switch(rc){
        case WAIT_OBJECT_0:return Stop::user;
        case WAIT_OBJECT_0+1:return Stop::owner_dead;
        case WAIT_OBJECT_0+2:return Stop::controller_dead;
        case WAIT_OBJECT_0+3:return Stop::observer_dead;
        case WAIT_OBJECT_0+4:return Stop::watchdog_dead;
        case WAIT_TIMEOUT:return Stop::none;
        default:return Stop::protocol;
    }
}
// Independent watcher thread in the supervisor, not on decode/media loop.
// Separate watchdog process/shared authenticated heartbeat is still required
// in real integration (physical_authority=false). Never invokes a setter.
inline Stop watch_until_stop(Lease& lease,const NativeWaits& w,const Auth& a,
                            HANDLE owner_stop_event,const Clock& clock)noexcept {
    auto signal=[&](Stop reason){
        lease.urgent_stop(reason,clock.now_ms());
        if(owner_stop_event&&owner_stop_event!=INVALID_HANDLE_VALUE)SetEvent(owner_stop_event);
        return reason;
    };
    if(!verified_waits(w,lease.binding(),a)||!owner_stop_event||
       owner_stop_event==INVALID_HANDLE_VALUE)return signal(Stop::protocol);
    while(true){
        auto state=lease.current_public_state(clock.now_ms(),lease.binding().owner,lease.binding().key.target);
        if(state.phase==Phase::exact||state.phase==Phase::unknown||state.phase==Phase::refused)
            return state.reason;
        if(state.cancelled)return signal(state.reason==Stop::none?Stop::protocol:state.reason);
        // Short bounded wait; fresh lease expiry checked independently each turn.
        const auto stop=native_wait_cancel(w,50);
        if(stop!=Stop::none)return signal(stop);
    }
}
inline bool urgent_event_ready(HANDLE urgent_event)noexcept {
    if(!urgent_event||urgent_event==INVALID_HANDLE_VALUE)return true;
    const auto r=WaitForSingleObject(urgent_event,0);
    return r!=WAIT_TIMEOUT; // signal, invalid/failed wait or unexpected result all cancel
}
}
