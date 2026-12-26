// Bounded recovery of an identity-pinned display snapshot. No action may be
// repeated simply because its return code was success but GET disagreed.
#pragma once
#include <algorithm>
#include <cstdint>
namespace tvled_restore {
enum class Health:uint32_t{valid=0,transient=1,different_target=2};
enum class Phase:uint32_t{initial=1,hdr_set,hdr_wait,wcg_set,wcg_wait,timing_set,timing_wait,color_set,color_wait,stable,complete};
enum class Failure:uint32_t{none=0,target_changed,deadline,read_failed,hdr_api,hdr_unconfirmed,wcg_api,wcg_unconfirmed,
    timing_api,timing_unconfirmed,color_api,color_unconfirmed,unstable,metadata_unconfirmed,mode_not_off};
struct Observation{
    Health health=Health::transient;
    bool hdr_on=false,wcg_enabled=false,timing_match=false,color_match=false,metadata_match=false;
    uint32_t mode=0,nv_mode=0,encoding=0,bpc=0,format=0,range=0,nv_bpc=0;
};
struct Result{
    Phase phase=Phase::initial;Failure failure=Failure::none;
    int32_t hdr_set=-1,wcg_set=-1,timing_set=-1,color_set=-1;
    uint32_t reads=0;uint64_t elapsed=0;
    bool wire_restored=false,exact=false;
    Observation last{};
};
struct Ops{
    virtual ~Ops()=default;
    virtual void mark(Phase){}
    virtual uint64_t now()=0;
    virtual Observation read()=0;
    virtual void sleep(unsigned)=0;
    virtual int32_t hdr_on()=0;
    virtual int32_t wcg(bool)=0;
    virtual int32_t timing()=0;
    virtual int32_t color()=0;
};
inline Result restore(Ops& o,bool original_wcg,uint64_t deadline,bool probe_wcg_first=false){
    Result r;const auto start=o.now();
    auto stage=[&](Phase p){r.phase=p;o.mark(p);};stage(Phase::initial);
    auto finish=[&](Failure f){r.failure=f;r.elapsed=o.now()-start;return r;};
    auto hdr=[](const Observation& x){return x.hdr_on&&x.mode==2&&x.nv_mode==2;};
    auto wcg=[&](const Observation& x){return hdr(x)&&x.wcg_enabled==original_wcg;};
    auto timing=[&](const Observation&x){return hdr(x)&&x.timing_match;};
    auto wire=[&](const Observation&x){return timing(x)&&x.color_match;};
    auto poll=[&](uint64_t ms,auto predicate,Failure timeout){
        const auto until=std::min(deadline,o.now()+ms);
        for(;;){
            if(o.now()>=deadline)return Failure::deadline;
            r.last=o.read();++r.reads;
            if(r.last.health==Health::different_target)return Failure::target_changed;
            if(r.last.health==Health::valid){
                if(!r.last.timing_match)return Failure::timing_unconfirmed;
                if(r.last.nv_mode!=0&&r.last.nv_mode!=2)return Failure::mode_not_off;
            }
            if(o.now()>=deadline)return Failure::deadline;
            if(o.now()>until)return timeout;
            if(r.last.health==Health::valid&&predicate(r.last))return Failure::none;
            if(o.now()>=until)return timeout;
            o.sleep(50);
        }
    };
    auto f=poll(600,[](const Observation&){return true;},Failure::read_failed);if(f!=Failure::none)return finish(f);
    Failure wcg_problem=Failure::none;bool wcg_attempted=false;
    auto restore_wcg=[&](bool before_hdr){
        stage(Phase::wcg_set);if(o.now()>=deadline)return Failure::deadline;
        wcg_attempted=true;r.wcg_set=o.wcg(original_wcg);
        if(r.wcg_set!=0)return Failure::wcg_api;
        stage(Phase::wcg_wait);
        if(before_hdr)return poll(2000,[&](const Observation& x){
            return !x.hdr_on&&x.nv_mode==0&&x.wcg_enabled==original_wcg&&x.mode==(original_wcg?1u:0u);
        },Failure::wcg_unconfirmed);
        return poll(2000,wcg,Failure::wcg_unconfirmed);
    };
    // If the carrier was never armed or mode7 was confirmed off, reverse
    // WCG in the same known ordinary SDR state before restoring HDR.
    // Never recover Windows HDR over a remaining/unknown DV transport. A WCG failure
    // is not retried and must not prevent the independent HDR/wire rollback.
    if(probe_wcg_first&&!r.last.hdr_on&&r.last.nv_mode==0&&r.last.mode==0&&r.last.wcg_enabled!=original_wcg){
        wcg_problem=restore_wcg(true);
        if(wcg_problem==Failure::deadline||wcg_problem==Failure::target_changed)return finish(wcg_problem);
    }
    if(!hdr(r.last)){
        stage(Phase::hdr_set);if(o.now()>=deadline)return finish(Failure::deadline);
        r.hdr_set=o.hdr_on();if(r.hdr_set!=0)return finish(Failure::hdr_api);
        stage(Phase::hdr_wait);f=poll(2500,hdr,Failure::hdr_unconfirmed);if(f!=Failure::none)return finish(f);
    }
    if(r.last.wcg_enabled!=original_wcg&&!wcg_attempted){
        wcg_problem=restore_wcg(false);
        if(wcg_problem==Failure::deadline||wcg_problem==Failure::target_changed)return finish(wcg_problem);
    }
    // If WCG failed, preserve HDR and exact physical wire properties where
    // safely possible, but do not claim complete rollback or repeat the SET.
    if(!hdr(r.last)){
        f=poll(400,hdr,Failure::wcg_unconfirmed);if(f!=Failure::none)return finish(f);
    }
    if(r.last.wcg_enabled!=original_wcg&&wcg_problem==Failure::none)wcg_problem=Failure::wcg_unconfirmed;
    // V6 does not set timing; on any drift, poll() already failed closed.
    if(!r.last.color_match){
        stage(Phase::color_set);if(o.now()>=deadline)return finish(Failure::deadline);
        r.color_set=o.color();if(r.color_set!=0)return finish(Failure::color_api);
        stage(Phase::color_wait);f=poll(1800,wire,Failure::color_unconfirmed);if(f!=Failure::none)return finish(f);
    }
    stage(Phase::stable);
    f=poll(400,wire,Failure::unstable);if(f!=Failure::none)return finish(f);
    const bool metadata1=r.last.metadata_match&&wcg(r.last);
    // GET alone does not prove the physical screen ever relocked. This is
    // just software snapshot stabilization for later human confirmation.
    if(deadline-o.now()<200)return finish(Failure::deadline);
    o.sleep(200);
    f=poll(400,wire,Failure::unstable);if(f!=Failure::none)return finish(f);
    r.wire_restored=true;r.exact=metadata1&&r.last.metadata_match&&wcg(r.last)&&wcg_problem==Failure::none;
    if(wcg_problem!=Failure::none)return finish(wcg_problem);
    if(!r.exact)return finish(Failure::metadata_unconfirmed);
    stage(Phase::complete);return finish(Failure::none);
}
// A later, distinct recovery action can only be offered to a user with a
// black physical screen AFTER the original software snapshot was verified.
// It is never automatically executed on normal exit or by agent guessing.
inline bool may_offer_relock(bool wire_restored,bool user_says_black,bool separately_approved,bool already_attempted,bool identity_stable){
    return wire_restored&&user_says_black&&separately_approved&&!already_attempted&&identity_stable;
}
}
