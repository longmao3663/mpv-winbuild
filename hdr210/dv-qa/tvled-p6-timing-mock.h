// SPDX-License-Identifier: GPL-2.0-or-later
// Fixed synthetic P6 fixture replay. No user-provided operation/key/HDMI state.
#pragma once
#include "tvled-p6-timing-transaction.h"
#include "tvled-v8-recovery-mock.h"
#include <string_view>
#include <cstdio>

namespace tvled_v8::p6 {
struct ReplayEvent {uint64_t now_ms{};Decision state{};Key binding{};};
inline constexpr std::array<std::string_view,17> scenario_names{{
    "normal","sdr-normal","set-failed-after-change","get-stale","get-error",
    "target-changed","duplicate","owner-died","revoke-unknown","manual-change",
    "late-failure","foreign-receipt","raw-tag-only","residual-mode7","missing-stop",
    "late-monitor","conflicting-operation"
}};
namespace mock {
struct Fixture {
    Key key{17,5,701,100,15000,{41,101},{42,102},{43,103},{44,104}};
    MockModeLock lock;
    uint64_t seq=0;
    HdmiLinkState orig,prepared,trial;
    explicit Fixture(bool sdr=false) : orig(sdr?tvled_v8::mock::neutral(100):tvled_v8::mock::hdr(100)),
        prepared(tvled_v8::mock::neutral(100)),trial(prepared) {
        // Strict synthetic known fields; no historical incomplete GET fills.
        for(auto*s:{&orig,&prepared,&trial}){
            s->timing.value->logical_rr=24;
            s->timing.value->aspect=0x100009;
            s->timing.value->repetition=1;
            s->avi.value->rgb_range=2;
            s->avi.value->colorimetry=3;
        }
        trial.timing.value->status_bits=0x57401b00u;
        trial.timing.value->name="synthetic-trial-timing";
        trial.avi.value->vic=0;
    }
    Observation sample(HdmiLinkState s,uint64_t when,bool stop=true) {
        s.begin_ms=when-10;s.end_ms=when;
        Observation o{};
        o.key=key;o.reader=key.observer;o.sequence=++seq;o.receipt_ms=when;
        o.stop_generation=key.generation;o.authenticated=o.independent=o.owner_alive=o.sentinel_alive=true;
        o.renderer_quiesced=stop;o.value=std::move(s);
        return o;
    }
    Pair pair(const HdmiLinkState&s,uint64_t a,uint64_t b,bool stop=true) {
        return {sample(s,a,stop),sample(s,b,stop)};
    }
    Decision open(P6TimingTransaction&t) {
        auto x=pair(orig,120,230);auto y=pair(prepared,410,530);
        return t.open(key,x,y,Recipe{1,trial},540);
    }
    OwnerRequest request(uint64_t op)const{return {key,key.owner,op,true,true,true};}
    ApplyReceipt ack(Intent i,uint64_t id,uint64_t a,uint64_t b)const {
        return {key,key.owner,i,id,a,b,true,true,true,true,0};
    }
};
inline bool no_write(const Decision&d,Reason reason) {
    return d.phase==Phase::manual&&d.intent==Intent::none&&d.reason==reason;
}
template<class Sink> bool run(std::string_view name,Sink&&sink) {
    bool found=false;for(auto n:scenario_names)found|=n==name;
    if(!found)return false;
    Fixture f(name=="sdr-normal");P6TimingTransaction t(f.lock);
    auto emit=[&](Decision d,uint64_t now){sink(ReplayEvent{now,d,f.key});return d;};
    auto d=emit(f.open(t),540);
    if(d.phase!=Phase::ready||d.intent!=Intent::none)return false;
    d=emit(t.request_trial(f.request(1001),550),550);
    if(d.intent!=Intent::mock_apply_trial||d.ownership!=Ownership::possible||d.op_id!=1001)return false;
    if(name=="duplicate"){
        d=emit(t.request_trial(f.request(1001),551),551);
        if(d.intent!=Intent::none||d.reason!=Reason::duplicate_request||d.phase!=Phase::trial_ack)return false;
    }
    if(name=="conflicting-operation") {
        d=emit(t.request_trial(f.request(2222),551),551);
        return no_write(d,Reason::conflicting_request)&&d.ownership==Ownership::uncertain;
    }
    auto a=f.ack(Intent::mock_apply_trial,1001,560,580);
    if(name=="set-failed-after-change")a.status=-1;
    if(name=="foreign-receipt")a.writer.birth++;
    d=emit(t.acknowledge(a,590),590);
    if(name=="set-failed-after-change"){
        if(!no_write(d,Reason::apply_uncertain)||d.ownership!=Ownership::uncertain)return false;
        // The actual trial may have happened despite failed return status.
        d=emit(t.observe_trial(f.pair(f.trial,610,730),740),740);
        return no_write(d,Reason::apply_uncertain)&&d.ownership==Ownership::uncertain;
    }
    if(name=="foreign-receipt")return no_write(d,Reason::foreign_receipt)&&d.ownership==Ownership::uncertain;
    if(d.phase!=Phase::trial_reads||d.intent!=Intent::none||d.ownership!=Ownership::possible)return false;
    if(name=="duplicate"){
        d=emit(t.acknowledge(a,591),591);
        if(d.intent!=Intent::none||d.reason!=Reason::duplicate_request||d.phase!=Phase::trial_reads)return false;
    }
    auto reads=f.pair(f.trial,610,730);
    if(name=="get-stale")reads.second.sequence=reads.first.sequence;
    if(name=="get-error")reads.second.value.timing.status=-1; // stale payload retained deliberately
    if(name=="target-changed")reads.second.value.identity.value->target_id++;
    if(name=="raw-tag-only")reads.second.value.avi.value->rgb_range=1;
    d=emit(t.observe_trial(reads,740),740);
    if(name=="get-stale")return no_write(d,Reason::stale_get)&&d.ownership==Ownership::uncertain;
    if(name=="get-error")return no_write(d,Reason::unknown_snapshot)&&d.ownership==Ownership::uncertain;
    if(name=="target-changed")return no_write(d,Reason::target_changed)&&d.ownership==Ownership::uncertain;
    if(name=="raw-tag-only")return no_write(d,Reason::inconsistent_snapshot)&&d.ownership==Ownership::uncertain;
    if(d.ownership!=Ownership::verified_owned||d.phase!=Phase::owned||d.intent!=Intent::none)return false;
    if(name=="owner-died"){
        d=emit(t.notify_owner_lost(f.key),750);
        if(!no_write(d,Reason::owner_lost)||d.ownership!=Ownership::uncertain)return false;
        d=emit(t.request_revoke(f.request(1002),f.pair(f.trial,910,1030),1040),1040);
        return no_write(d,Reason::owner_lost)&&d.ownership==Ownership::uncertain;
    }
    if(name=="manual-change"){
        auto altered=f.sample(f.trial,790);altered.value.color.value->policy++;
        d=emit(t.check_owned(altered,800),800);
        return no_write(d,Reason::manual_change)&&d.ownership==Ownership::uncertain;
    }
    auto stopping=f.pair(f.trial,910,1030);
    if(name=="residual-mode7")stopping.second.value.hdr.value->mode=7;
    if(name=="missing-stop")stopping.second.stop_generation++;
    d=emit(t.request_revoke(f.request(1002),stopping,1040),1040);
    if(name=="residual-mode7")return no_write(d,Reason::manual_change)&&d.ownership==Ownership::uncertain;
    if(name=="missing-stop")return no_write(d,Reason::stop_unproven)&&d.ownership==Ownership::uncertain;
    if(d.intent!=Intent::mock_revoke_trial||d.ownership!=Ownership::revoke_pending||d.op_id!=1002)return false;
    if(name=="duplicate"){
        d=emit(t.request_revoke(f.request(1002),stopping,1041),1041);
        if(d.intent!=Intent::none||d.reason!=Reason::duplicate_request||d.phase!=Phase::revoke_ack)return false;
    }
    auto b=f.ack(Intent::mock_revoke_trial,1002,1050,1060);
    if(name=="revoke-unknown")b.status.reset();
    d=emit(t.acknowledge(b,1070),1070);
    if(name=="revoke-unknown"){
        if(!no_write(d,Reason::apply_uncertain)||d.ownership!=Ownership::uncertain)return false;
        // An ordinary tag after ambiguous revoke is not a release receipt.
        return no_write(emit(t.observe_revoked(f.pair(f.prepared,1090,1210),1220),1220),Reason::apply_uncertain);
    }
    if(d.phase!=Phase::revoke_reads||d.ownership!=Ownership::revoke_pending||d.intent!=Intent::none)return false;
    d=emit(t.observe_revoked(f.pair(f.prepared,1090,1210),1220),1220);
    if(d.phase!=Phase::timing_released||d.ownership!=Ownership::released||d.intent!=Intent::none)return false;
    d=emit(t.observe_restored(f.pair(f.orig,1310,1430),1440),1440);
    if(d.phase!=Phase::observe_restore||d.intent!=Intent::none)return false;
    unsigned i=0;
    for(uint64_t dt:{5000ull,30000ull,120000ull,300000ull,600000ull}){
        ++i;uint64_t end=1430+dt;
        if(name=="late-monitor"&&i==2)end+=2001;
        auto o=f.sample(f.orig,end);o.picture=Picture::simulated_visible;
        if(name=="late-failure"&&i==4)o.picture=Picture::simulated_no_signal;
        d=emit(t.monitor(o,end+10),end+10);
        if(name=="late-failure"&&i==4)return no_write(d,Reason::delayed_failure)&&t.checkpoints()==3;
        if(name=="late-monitor"&&i==2)return no_write(d,Reason::late_monitor)&&t.checkpoints()==1;
        if(d.intent!=Intent::none||t.checkpoints()!=i)return false;
    }
    return d.phase==Phase::software_observed&&d.ownership==Ownership::released&&
           !d.physical_output_enabled&&t.checkpoints()==5;
}
inline bool scenario(const char*name,bool print) {
    if(!name)return false;
    return run(name,[&](const ReplayEvent&e){
        if(print)std::printf("{\"mock\":true,\"phase\":\"%s\",\"intent\":\"%s\",\"reason\":\"%s\",\"ownership\":\"%s\",\"now_ms\":%llu,\"transaction\":%llu,\"generation\":%llu,\"lease\":%llu,\"op_id\":%llu,\"physical_output_enabled\":false}\n",
            phase_name(e.state.phase),intent_name(e.state.intent),reason_name(e.state.reason),ownership_name(e.state.ownership),
            (unsigned long long)e.now_ms,(unsigned long long)e.binding.transaction,(unsigned long long)e.binding.generation,
            (unsigned long long)e.binding.lease,(unsigned long long)e.state.op_id);
    });
}
} // namespace mock
template<class Sink> bool run_scenario(std::string_view name,Sink&&sink) {return mock::run(name,std::forward<Sink>(sink));}
} // namespace tvled_v8::p6

