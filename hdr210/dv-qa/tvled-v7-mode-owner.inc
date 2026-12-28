// Long-lived, independently job-owned mode worker, V7.
// No real entry in the published/default review build. The controller sends
// START once after READY; STOP only after authenticated quiesce or empty
// renderer job. The exact same worker/PID owns entry SET and exit OFF.
// The worker exits BEFORE independent neutral-SDR verification.
#pragma once
namespace v7_mode_owner {
enum class Scenario:U { native=0, mock_off_ok, mock_off_ignored, mock_entry_failed, mock_regrant_to0, mock_regrant_to8, mock_regrant_flap };
enum Phase:LONG { idle=0, entering=1, held=2, leaving=3, finished=4, canceled=5, uncertain=6 };
struct Shared {
    U magic=0x59564f37; Wire wire{}; Scenario scenario=Scenario::native;
    volatile LONG phase=idle,entry_calls=0,off_calls=0;
    DWORD entry_pid=0,off_pid=0;
    Proof entry{},off{};
    volatile LONG regrant_state=0; // 0 unused; 1 requested; 2 granted; 3 refused
    U requested_cc=~0u;
    uint64_t regrant_deadline=0;
    DWORD regrant_pid=0;
    tvled_mode::PollResult regrant_proof{};
};
struct Link {
    H job,map,go,stop,entered_event,exited_event,process,journal,regrant_event,regrant_done;
    DWORD pid=0;
    bool valid()const{return job.ok()&&map.ok()&&go.ok()&&stop.ok()&&entered_event.ok()&&exited_event.ok()&&process.ok()&&journal.ok()&&regrant_event.ok()&&regrant_done.ok();}
};
static bool inspect(HANDLE map,Shared& out){
    const auto*v=static_cast<const Shared*>(MapViewOfFile(map,FILE_MAP_READ,0,0,sizeof(Shared)));
    if(!v)return false;
    bool ok=v->magic==0x59564f37;
    if(ok)memcpy(&out,v,sizeof(out));
    UnmapViewOfFile(v);return ok;
}
static DWORD remain(uint64_t until){
    const auto n=GetTickCount64();return DWORD(std::min<uint64_t>(until>n?until-n:0,0x7FFFFFFFull));
}
static Link start(const Wire&w,HANDLE parent,HANDLE journal,Scenario scenario){
    Link out;
    if(!saved_worker_process&&scenario==Scenario::native)return out;
    SECURITY_ATTRIBUTES sa{sizeof(sa),nullptr,TRUE};
    out.job=create_job(1);
    out.map=H(CreateFileMappingW(INVALID_HANDLE_VALUE,&sa,PAGE_READWRITE,0,sizeof(Shared),nullptr));
    out.go=H(CreateEventW(&sa,TRUE,FALSE,nullptr));out.stop=H(CreateEventW(&sa,TRUE,FALSE,nullptr));
    out.entered_event=H(CreateEventW(&sa,TRUE,FALSE,nullptr));out.exited_event=H(CreateEventW(&sa,TRUE,FALSE,nullptr));
    out.regrant_event=H(CreateEventW(&sa,TRUE,FALSE,nullptr));out.regrant_done=H(CreateEventW(&sa,TRUE,FALSE,nullptr));
    H dp=duplicate(parent,PROCESS_QUERY_LIMITED_INFORMATION|SYNCHRONIZE);
    H dj=duplicate(journal);out.journal=duplicate(journal);
    if(!out.job.ok()||!out.map.ok()||!out.go.ok()||!out.stop.ok()||!out.entered_event.ok()||!out.exited_event.ok()||!out.regrant_event.ok()||!out.regrant_done.ok()||!dp.ok()||!dj.ok()||!out.journal.ok())return {};
    auto*v=static_cast<Shared*>(MapViewOfFile(out.map.h,FILE_MAP_WRITE,0,0,sizeof(Shared)));
    if(!v)return {};
    *v=Shared{};v->wire=w;v->scenario=scenario;UnmapViewOfFile(v);
    wchar_t args[512];
    swprintf_s(args,L" --private-v7-mode-owner %llX %llX %llX %llX %llX %llX %llX %llX %llX",
        (unsigned long long)(uintptr_t)out.map.h,(unsigned long long)(uintptr_t)dp.h,
        (unsigned long long)(uintptr_t)dj.h,(unsigned long long)(uintptr_t)out.go.h,
        (unsigned long long)(uintptr_t)out.stop.h,(unsigned long long)(uintptr_t)out.entered_event.h,
        (unsigned long long)(uintptr_t)out.exited_event.h,(unsigned long long)(uintptr_t)out.regrant_event.h,(unsigned long long)(uintptr_t)out.regrant_done.h);
    auto proc=launch_self(args,{out.map.h,dp.h,dj.h,out.go.h,out.stop.h,out.entered_event.h,out.exited_event.h,out.regrant_event.h,out.regrant_done.h},out.job.h);
    out.process=std::move(proc.p);out.pid=proc.pid;
    if(out.process.ok())log_owned_role("mode_owner_waiting",out.process.h,out.pid,0,scenario!=Scenario::native);
    return out;
}
static int owner_main(int argc,wchar_t**argv){
    if(argc!=11)return 64;
    HANDLE h[9]{};
    for(unsigned i=0;i<9;i++)if(!parse_handle(argv[2+i],h[i]))return 64;
    H hm(h[0]),hp(h[1]),hj(h[2]),hg(h[3]),hs(h[4]),hi(h[5]),he(h[6]),hreq(h[7]),hdone(h[8]);
    auto*v=static_cast<Shared*>(MapViewOfFile(hm.h,FILE_MAP_WRITE,0,0,sizeof(Shared)));
    if(!v)return 64;
    auto* j=static_cast<native_mutators::Journal*>(MapViewOfFile(hj.h,FILE_MAP_WRITE,0,0,sizeof(native_mutators::Journal)));
    if(!j){UnmapViewOfFile(v);return 64;}
    const auto w=v->wire;const auto scenario=v->scenario;
    const bool mock=scenario!=Scenario::native;
    const bool mock_regrant=U(scenario)>=U(Scenario::mock_regrant_to0);
    auto finish=[&](LONG phase,int rc){
        InterlockedExchange(&v->phase,phase);
        SetEvent(he.h);
        native_mutators::journal=nullptr;
        native_mutators::mode_owner_session=false;native_mutators::mode_owner_stop=nullptr;native_mutators::mode_owner_parent=nullptr;
        UnmapViewOfFile(j);UnmapViewOfFile(v);return rc;
    };
    if(v->magic!=0x59564f37||U(scenario)>U(Scenario::mock_regrant_flap)||(!mock&&!saved_worker_process)||
       w.magic!=0x59475631||w.version!=1||!pid_and_image(hp.h,w.caller)||!remain(w.deadline)||
       w.deadline-GetTickCount64()>15000||v->phase!=idle)return finish(canceled,64);
    // Stop/parent death is prioritized over activation. No mutation in this phase.
    HANDLE waiting[]={hs.h,hp.h,hg.h};
    DWORD trigger=WaitForMultipleObjects(3,waiting,FALSE,remain(w.deadline));
    if(trigger!=WAIT_OBJECT_0+2||WaitForSingleObject(hs.h,0)!=WAIT_TIMEOUT||
       WaitForSingleObject(hp.h,0)!=WAIT_TIMEOUT||!remain(w.deadline))return finish(canceled,0);
    if(InterlockedCompareExchange(&v->phase,entering,idle)!=idle)return finish(uncertain,64);
    native_mutators::journal=j;
    native_mutators::mode_owner_session=true;native_mutators::mode_owner_stop=hs.h;native_mutators::mode_owner_parent=hp.h;
    v->entry_pid=GetCurrentProcessId();InterlockedIncrement(&v->entry_calls);
    v->entry.op=SetMode7;
    bool initialized=false,entry_ok=false;
    if(mock){
        v->entry.init_status=0;
        // Simulates even an ambiguous failed entry after the one intent.
        const bool claimed=native_mutators::owner_alive_to_enter(w.deadline)&&native_mutators::claim_entry(j);
        entry_ok=claimed&&scenario!=Scenario::mock_entry_failed;
        v->entry.mode_proof.set_status=entry_ok?0:-1;v->entry.mode_proof.poll.exact=entry_ok;
        if(mock_regrant&&entry_ok){
            const U initial=scenario==Scenario::mock_regrant_to8?0:8;
            v->entry.mode_proof.poll.last.colorimetry=initial;
            InterlockedExchange(&j->mode7_cc_plus_one,LONG(initial+1));
        }
    }else{
        v->entry.init_status=NvAPI_Initialize();
        initialized=v->entry.init_status==NVAPI_OK;
        if(initialized){Wire enter=w;enter.op=SetMode7;entry_ok=do_operation(enter,v->entry);}
    }
    v->entry.complete=1;v->entry.success=entry_ok;
    if(trace_handle!=INVALID_HANDLE_VALUE){
        const auto&m=v->entry.mode_proof;const auto&p=m.poll;
        trace_printf("owner_direct SET7 pid=%lu status=%d reads=%u exact=%u mask=0x%05X success=%u mock=%u",GetCurrentProcessId(),m.set_status,p.reads,p.exact,p.last_mask,entry_ok,mock);
        if(!mock&&p.reads)native_mutators::print_mode_observation("owner-direct-entry-last",p.last,p.last_mask);
    }
    InterlockedExchange(&v->phase,held);SetEvent(hi.h);
    // Stay alive with the original NVAPI session. On parent death, the sentinel
    // first terminates/joins only the renderer job, then explicitly signals STOP.
    // Never infer no-more-Present merely from controller death.

    if(TVLED_V77_FILM_MANUAL==1&&(!mock||mock_regrant)&&entry_ok){
        HANDLE grants[]={hs.h,hreq.h};
        const auto event=WaitForMultipleObjects(2,grants,FALSE,remain(w.deadline+3500));
        if(event==WAIT_OBJECT_0+1){
            const auto desired=v->requested_cc;
            const auto until=std::min(w.deadline,v->regrant_deadline);
            const auto initial_cc=InterlockedCompareExchange(&j->mode7_cc_plus_one,0,0);
            bool approved=false;
            if(v->regrant_state==1&&(desired==0||desired==8)&&initial_cc!=LONG(desired+1)&&
               (initial_cc==1||initial_cc==9)&&native_mutators::owner_alive_to_enter(until)&&
               !(native_mutators::flags()&(native_mutators::stop_requested|native_mutators::off_claimed))){
                if(mock_regrant){
                    struct Reader final:tvled_mode::Ops{
                        U candidate;bool flap;U sample=0;uint64_t end;
                        Reader(U c,bool f,uint64_t e):candidate(c),flap(f),end(e){}
                        uint64_t now()override{return GetTickCount64();}
                        void sleep(uint32_t ms)override{WaitForSingleObject(native_mutators::mode_owner_stop,ms);}
                        tvled_mode::Observation read()override{
                            tvled_mode::Observation o;
                            if(!native_mutators::owner_alive_to_enter(end)||
                               (native_mutators::flags()&native_mutators::stop_requested))return o;
                            o.captured=o.identity_known=o.identity_match=o.target_qualifies=o.timing_match=true;
                            o.dc=o.adv=o.nv_hdr=o.nv_color=0;o.current_mode=7;o.current_advanced_mode=0;
                            o.os_encoding=0;o.os_bpc=8;o.color_format=0;o.colorimetry=flap&&(sample++%2)?(candidate==0?8:0):candidate;
                            o.color_range=0;o.color_bpc=2;o.hdr_format=0;o.hdr_range=0;o.hdr_bpc=2;return o;
                        }
                    }reader(desired,scenario==Scenario::mock_regrant_flap,until);
                    v->regrant_proof=tvled_mode::await_regrant(reader,until,desired);
                }else{
                    Shot base;
                    if(unpack(w,base)){
                        native_mutators::RegrantReader reader(base,until);
                        v->regrant_proof=tvled_mode::await_regrant(reader,until,desired);
                    }
                }
                if(v->regrant_proof.exact&&native_mutators::owner_alive_to_enter(until)&&
                    native_mutators::claim_regrant(j)&&native_mutators::owner_alive_to_enter(until)&&
                    !(native_mutators::flags()&(native_mutators::stop_requested|native_mutators::off_claimed))){
                    InterlockedExchange(&j->mode7_cc_plus_one,LONG(desired+1));approved=true;
                }
            }
            v->regrant_pid=GetCurrentProcessId();
            const auto&p=v->regrant_proof;
            trace_printf("V77 owner read-only regrant desired=%u reads=%u stable=%u elapsed=%llu mask=0x%05X approved=%u writes=0",
                         desired,p.reads,p.stable,(unsigned long long)p.elapsed,p.last_mask,approved);
            if(p.reads)native_mutators::print_mode_observation("owner-regrant-last",p.last,p.last_mask);
            InterlockedExchange(&v->regrant_state,approved?2:3);SetEvent(hdone.h);
        }else if(event!=WAIT_OBJECT_0){
            if(initialized)NvAPI_Unload();
            return finish(uncertain,3);
        }
    }
    if(WaitForSingleObject(hs.h,remain(w.deadline+3500))!=WAIT_OBJECT_0){
        if(initialized)NvAPI_Unload();
        return finish(uncertain,3);
    }
    InterlockedExchange(&v->phase,leaving);
    bool owner_off_ok=false;
    v->off.op=Disarm;v->off_pid=GetCurrentProcessId();
    if(native_mutators::flags()&native_mutators::entered){
        InterlockedIncrement(&v->off_calls);
        if(mock){
            const bool claimed=native_mutators::claim(native_mutators::off_claimed);
            v->off.init_status=0;v->off.mode_proof.set_status=claimed?0:-1;
            owner_off_ok=claimed&&scenario!=Scenario::mock_off_ignored;
            v->off.mode_proof.poll.exact=owner_off_ok;
        }else if(initialized){
            // Submit at most one documented OFF while same owner is alive.
            // Give lifecycle cleanup a chance by keeping the pre-exit read-only
            // poll short; authoritative intermediate proof is AFTER owner exit.
            Wire off=w;off.op=Disarm;off.deadline=GetTickCount64()+500;
            v->off.init_status=NVAPI_OK;
            owner_off_ok=do_operation(off,v->off);
        }
    }else owner_off_ok=true; // No entry intent; only preparation rollback may remain.
    v->off.complete=1;v->off.success=owner_off_ok;
    if(trace_handle!=INVALID_HANDLE_VALUE){
        const auto&m=v->off.mode_proof;const auto&p=m.poll;
        trace_printf("owner_direct OFF pid=%lu entry_pid=%lu calls=%ld status=%d reads=%u exact=%u mask=0x%05X success=%u mock=%u",
                     GetCurrentProcessId(),v->entry_pid,long(v->off_calls),m.set_status,p.reads,p.exact,p.last_mask,owner_off_ok,mock);
        if(!mock&&p.reads)native_mutators::print_mode_observation("owner-direct-off-last",p.last,p.last_mask);
    }
    if(initialized)NvAPI_Unload();
    return finish(finished,owner_off_ok?0:4);
}
static bool activate(Link& link,uint64_t deadline){
    if(!link.valid()||WaitForSingleObject(link.stop.h,0)!=WAIT_TIMEOUT||
       WaitForSingleObject(link.process.h,0)!=WAIT_TIMEOUT||!SetEvent(link.go.h))return false;
    HANDLE waits[]={link.entered_event.h,link.process.h};
    if(WaitForMultipleObjects(2,waits,FALSE,remain(deadline))!=WAIT_OBJECT_0)return false;
    Shared proof;
    if(!inspect(link.map.h,proof))return false;
    trace_printf("V7 owner entry pid=%lu phase=%ld attempts=%ld status=%d reads=%u exact=%u\n",
           proof.entry_pid,long(proof.phase),long(proof.entry_calls),proof.entry.mode_proof.set_status,
           proof.entry.mode_proof.poll.reads,proof.entry.mode_proof.poll.exact);fflush(stdout);
    if(proof.scenario==Scenario::native){
        const auto&m=proof.entry.mode_proof;const auto&p=m.poll;
        native_mutators::print_mode_observation("v7-owner-entry-pre",m.before,m.pre_mask);
        if(p.reads){native_mutators::print_mode_observation("v7-owner-entry-first",p.first,p.first_mask);
                    native_mutators::print_mode_observation("v7-owner-entry-last",p.last,p.last_mask);}
    }
    return proof.entry_pid==link.pid&&proof.entry_calls==1&&proof.phase==held&&proof.entry.complete&&
        proof.entry.success&&WaitForSingleObject(link.process.h,0)==WAIT_TIMEOUT;
}

static bool requalify(Link&link,U desired,uint64_t deadline){
    if(TVLED_V77_FILM_MANUAL!=1||!link.valid()||(desired!=0&&desired!=8)||
       WaitForSingleObject(link.stop.h,0)!=WAIT_TIMEOUT||WaitForSingleObject(link.process.h,0)!=WAIT_TIMEOUT||
       GetTickCount64()>=deadline)return false;
    auto*v=static_cast<Shared*>(MapViewOfFile(link.map.h,FILE_MAP_WRITE,0,0,sizeof(Shared)));
    if(!v)return false;
    const bool eligible=v->magic==0x59564f37&&v->phase==held&&v->entry.success&&v->entry_pid==link.pid&&v->regrant_state==0;
    if(eligible){v->requested_cc=desired;v->regrant_deadline=std::min(deadline,GetTickCount64()+1200);}
    const bool requested=eligible&&InterlockedCompareExchange(&v->regrant_state,1,0)==0;
    UnmapViewOfFile(v);
    if(!requested||!SetEvent(link.regrant_event.h))return false;
    HANDLE waits[]={link.stop.h,link.process.h,link.regrant_done.h};
    if(WaitForMultipleObjects(3,waits,FALSE,remain(deadline))!=WAIT_OBJECT_0+2)return false;
    Shared proof;
    if(!inspect(link.map.h,proof)||proof.regrant_state!=2||proof.phase!=held||proof.regrant_pid!=link.pid||
       proof.requested_cc!=desired||!proof.regrant_proof.exact||proof.regrant_proof.last.colorimetry!=desired||
       proof.regrant_proof.elapsed<300||WaitForSingleObject(link.stop.h,0)!=WAIT_TIMEOUT)return false;
    auto*j=static_cast<const native_mutators::Journal*>(MapViewOfFile(link.journal.h,FILE_MAP_READ,0,0,sizeof(native_mutators::Journal)));
    if(!j)return false;
    const bool exact=(j->flags&native_mutators::regrant_claimed)&&
       !(j->flags&(native_mutators::stop_requested|native_mutators::off_claimed))&&j->mode7_cc_plus_one==LONG(desired+1);
    UnmapViewOfFile(j);return exact&&GetTickCount64()<deadline;
}
static bool stop_and_join(Link& link,uint64_t deadline){
    if(!link.valid()||!native_mutators::record_stop(link.journal.h,link.stop.h))return false;
    // The authoritative result is job-empty plus independent neutral SDR GET,
    // not the owner's own OFF return or even its pre-exit proof.
    if(WaitForSingleObject(link.process.h,remain(deadline))!=WAIT_OBJECT_0||
       !empty_job(link.job.h,deadline))return false;
    Shared proof;
    if(!inspect(link.map.h,proof))return false;
    trace_printf("V7 owner exit pid=%lu entry_pid=%lu phase=%ld attempts=%ld OFFstatus=%d pre_exit_sdr=%u\n",
           proof.off_pid,proof.entry_pid,long(proof.phase),long(proof.off_calls),
           proof.off.mode_proof.set_status,proof.off.mode_proof.poll.exact);fflush(stdout);
    if(proof.scenario==Scenario::native){
        const auto&m=proof.off.mode_proof;const auto&p=m.poll;
        native_mutators::print_mode_observation("v7-owner-off-pre",m.before,m.pre_mask);
        if(p.reads){native_mutators::print_mode_observation("v7-owner-off-first",p.first,p.first_mask);
                    native_mutators::print_mode_observation("v7-owner-off-last",p.last,p.last_mask);}
    }
    // A failed/missing ack does NOT authorize another OFF. A dead owner may
    // allow only readback-based recovery if the strict intermediate is proven.
    return proof.entry_calls<=1&&proof.off_calls<=1&&
        (!proof.off_calls||proof.entry_pid==proof.off_pid);
}
static bool selftest(Scenario scenario,bool stop_first){
    SECURITY_ATTRIBUTES sa{sizeof(sa),nullptr,TRUE};
    H journal(CreateFileMappingW(INVALID_HANDLE_VALUE,&sa,PAGE_READWRITE,0,sizeof(native_mutators::Journal),nullptr));
    if(!journal.ok())return false;
    Wire w;w.caller=GetCurrentProcessId();w.deadline=GetTickCount64()+6000;
    auto owner=start(w,GetCurrentProcess(),journal.h,scenario);
    if(!owner.valid())return false;
    bool active=false;
    if(!stop_first)active=activate(owner,w.deadline);
    if(!stop_and_join(owner,w.deadline))return false;
    Shared proof;if(!inspect(owner.map.h,proof))return false;
    auto*j=static_cast<const native_mutators::Journal*>(MapViewOfFile(journal.h,FILE_MAP_READ,0,0,sizeof(native_mutators::Journal)));
    if(!j)return false;const LONG flags=j->flags;UnmapViewOfFile(j);
    bool ok;
    if(stop_first)ok=proof.phase==canceled&&proof.entry_calls==0&&proof.off_calls==0&&flags==native_mutators::stop_requested;
    else ok=active==(scenario!=Scenario::mock_entry_failed)&&proof.entry_pid==owner.pid&&proof.off_pid==owner.pid&&
            proof.entry_calls==1&&proof.off_calls==1&&flags==(native_mutators::entered|native_mutators::off_claimed|native_mutators::stop_requested)&&
            bool(proof.off.success)==(scenario!=Scenario::mock_off_ignored);
    // Late start/stop events cannot wake the finished owner or generate SETs.
    SetEvent(owner.go.h);SetEvent(owner.stop.h);Sleep(50);
    Shared after;ok=ok&&inspect(owner.map.h,after)&&after.entry_calls==proof.entry_calls&&after.off_calls==proof.off_calls&&
        WaitForSingleObject(owner.process.h,0)==WAIT_OBJECT_0;
    trace_printf("V7 owner mock scenario=%u stop_first=%u same_pid=%u one_shot=%u\n",
           U(scenario),stop_first,proof.entry_pid==proof.off_pid,ok);return ok;
}

static bool regrant_selftest(Scenario scenario,U desired,bool stop_first){
    SECURITY_ATTRIBUTES sa{sizeof(sa),nullptr,TRUE};
    H journal(CreateFileMappingW(INVALID_HANDLE_VALUE,&sa,PAGE_READWRITE,0,sizeof(native_mutators::Journal),nullptr));
    if(!journal.ok())return false;
    Wire w;w.caller=GetCurrentProcessId();w.deadline=GetTickCount64()+6000;
    auto owner=start(w,GetCurrentProcess(),journal.h,scenario);
    if(!owner.valid()||!activate(owner,w.deadline))return false;
    if(stop_first&&!native_mutators::record_stop(journal.h,owner.stop.h))return false;
    const bool grant=requalify(owner,desired,w.deadline);
    const bool replay=requalify(owner,desired,w.deadline);
    if(!stop_and_join(owner,w.deadline))return false;
    Shared proof;if(!inspect(owner.map.h,proof))return false;
    const bool expected=!stop_first&&scenario!=Scenario::mock_regrant_flap;
    const bool okay=grant==expected&&!replay&&proof.entry_calls==1&&proof.off_calls==1&&
        proof.entry_pid==proof.off_pid&&(!grant||(proof.regrant_pid==owner.pid&&proof.regrant_proof.exact&&proof.regrant_proof.elapsed>=300))&&
        (!stop_first||proof.regrant_state==0);
    trace_printf("V77 owner mock scenario=%u stop_first=%u grant=%u replay=%u one_set=%u pass=%u",U(scenario),stop_first,grant,replay,proof.entry_calls==1,okay);
    return okay;
}
static int run_regrant_selftests(){
    native_mutators::Journal j{},stopped{};
    j.flags=native_mutators::entered;stopped.flags=native_mutators::entered|native_mutators::stop_requested;
    if(!native_mutators::claim_regrant(&j)||native_mutators::claim_regrant(&j)||native_mutators::claim_regrant(&stopped))return 3;
    if(!tvled_mode::valid_hold("HOLD abc 1 0","abc",8,false)||
       !tvled_mode::valid_hold("HOLD abc 1 8","abc",0,false)||
       tvled_mode::valid_hold("HOLD abc 1 0","abc",8,true)||
       tvled_mode::valid_hold("HOLD wrong 1 0","abc",8,false)||
       tvled_mode::valid_hold("HOLD abc 2 0","abc",8,false)||
       tvled_mode::valid_hold("HOLD abc 1 8","abc",8,false)||
       tvled_mode::valid_hold("HOLD abc 1 9","abc",8,false)||
       tvled_mode::valid_hold("HOLD abc 1 0 extra","abc",8,false))return 3;
    trace_puts("V77 HOLD parser 8/8 and STOP atomic regrant claim 3/3");
    return regrant_selftest(Scenario::mock_regrant_to0,0,false)&&regrant_selftest(Scenario::mock_regrant_to8,8,false)&&
        regrant_selftest(Scenario::mock_regrant_flap,0,false)&&regrant_selftest(Scenario::mock_regrant_to0,0,true)?0:3;
}
static int run_owner_selftests(){
    // Race linearization is pure interlocked state: STOP wins => no entry;
    // claim wins => possible SET is permanently journaled despite later STOP.
    native_mutators::Journal stop_first{},entry_first{};
    InterlockedOr(&stop_first.flags,native_mutators::stop_requested);
    if(native_mutators::claim_entry(&stop_first)||stop_first.flags!=native_mutators::stop_requested||
        !native_mutators::claim_entry(&entry_first)||native_mutators::claim_entry(&entry_first))return 3;
    InterlockedOr(&entry_first.flags,native_mutators::stop_requested);
    if(entry_first.flags!=(native_mutators::entered|native_mutators::stop_requested))return 3;
    trace_puts("owner STOP-versus-entry atomic linearization 2/2");
    return selftest(Scenario::mock_off_ok,false)&&selftest(Scenario::mock_off_ignored,false)&&
           selftest(Scenario::mock_entry_failed,false)&&selftest(Scenario::mock_off_ok,true)?0:3;
}
} // namespace v7_mode_owner

