// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "tvled-p61-session.h"
#include "tvled-p6-timing-mock.h"

namespace tvled_v8::p61 {
inline constexpr std::array<std::string_view,20> scenario_names{{
    "normal","sdr-normal","cc0","cc8-timeout","cc8-revoke","residual-mode7",
    "off-stuck","expired","manual-change","late-no-signal","avi-drift","vrr-drift",
    "sentinel-write","foreign-generation","missing-stop","owner-died","revoke-unknown",
    "late-monitor","bad-frame","early-ordinary"
}};
struct Inputs : p6::mock::Fixture {
    HdmiLinkState active;
    link::FirstFrameEvidence frame{};
    explicit Inputs(bool sdr=false,int cc=8):p6::mock::Fixture(sdr),active(trial){
        active.hdr.value->mode=7;
        if(cc==8){active.color.value->colorimetry=8;active.avi.value->extended_colorimetry=6;}
        frame.grant={key.transaction,key.generation,key.owner.pid,key.renderer.pid,750,cc};
        frame.first=frame.second=frame.grant;
        frame.first.observed_ms=780;frame.second.observed_ms=900;
        frame.now_ms=910;frame.lease_expires_ms=key.deadline_ms;
        frame.reference_target_qualified=frame.guardian_alive=frame.owner_alive=true;
        frame.ready_authenticated=frame.same_adapter_fse=frame.exact_coverage=frame.clean_carrier=true;
        frame.locked_stop_clear=frame.bl_present=frame.el_present=frame.el_pair_confirmed=true;
        frame.same_frame_rpu=frame.gpu_ready=frame.pts_known=true;
    }
};
struct Fixture : Inputs {
    using Inputs::Inputs;
    bridge::P61Session session{lock};
    bridge::SessionDecision begin(){
        auto original=pair(orig,120,230);auto base=pair(prepared,410,530);
        return session.open(key,original,base,{1,trial},540);
    }
};
template<class Sink> bool run_scenario(std::string_view name,Sink&&sink){
    using T=p6::Phase;using R=p6::Reason;using A=p6::Intent;using I=recovery::Intent;
    bool found=false;for(auto n:scenario_names)found|=n==name;
    if(!found)return false;
    const bool sdr=name=="sdr-normal";
    Fixture f(sdr,name=="cc0"?0:8);
    auto&s=f.session;
    bridge::SessionDecision d;
    auto emit=[&](uint64_t now,bridge::SessionDecision next){
        d=next;sink(now,d,f.key);
    };
    auto denied=[&](R why){
        return d.timing.phase==T::manual&&d.timing.reason==why&&
            d.timing.intent==A::none&&d.recovery_state.intent==I::none;
    };
    emit(540,f.begin());
    emit(550,s.request_trial(f.request(1),550));
    if(d.timing.intent!=A::mock_apply_trial)return false;
    emit(590,s.acknowledge(f.ack(A::mock_apply_trial,1,560,580),590));
    emit(740,s.observe_trial(f.pair(f.trial,610,730),740));
    if(name=="foreign-generation")++f.frame.grant.generation;
    if(name=="bad-frame")++f.frame.rpu_pts;
    emit(910,s.admit(f.request(2),f.pair(f.active,780,900,false),f.frame,910));
    if(name=="foreign-generation")return denied(R::foreign_receipt);
    if(name=="bad-frame")return denied(R::inconsistent_snapshot);
    if(!d.admitted)return false;
    emit(920,s.request_stop(f.request(3),920));
    if(d.recovery_state.intent!=I::quiesce_renderer)return false;
    auto off=f.request(4);
    if(name=="sentinel-write")off.caller=f.key.sentinel;
    if(name=="owner-died")off.owner_alive=false;
    emit(960,s.off(off,f.sample(f.active,950,name!="missing-stop"),960));
    if(name=="sentinel-write")return denied(R::foreign_receipt);
    if(name=="owner-died")return denied(R::owner_lost);
    if(name=="missing-stop")return denied(R::stop_unproven);
    if(d.recovery_state.intent!=I::end_dv_once)return false;
    auto residual=f.active;
    if(name=="residual-mode7")residual.timing=f.prepared.timing;
    emit(1010,s.off(off,f.sample(residual,1000),1010));
    if(name=="residual-mode7")return denied(R::manual_change);
    if(d.recovery_state.intent!=I::none)return false;
    if(name=="off-stuck"){emit(15000,s.tick(15000));return denied(R::deadline);}
    auto tail=f.active;tail.hdr.value->mode=0;
    if(name!="cc0"&&name!="expired"){
        emit(1060,s.off(off,f.sample(tail,1050),1060));
        if(d.timing.phase!=T::owned||d.recovery_state.intent!=I::none)return false;
    }
    if(name=="cc8-timeout"){
        emit(1900,s.off(off,f.sample(tail,1890),1900));
        if(d.timing.phase!=T::owned)return false;
        emit(2050,s.tick(2050));return denied(R::deadline);
    }
    auto reads=f.pair(f.trial,1100,1220);
    if(name=="cc8-revoke")reads=f.pair(tail,1100,1220);
    if(name=="manual-change")++reads.second.value.color.value->policy;
    if(name=="early-ordinary")reads=f.pair(f.prepared,1100,1220);
    auto now=name=="expired"?15000u:1230u;
    emit(now,s.request_revoke(f.request(5),reads,now));
    if(name=="expired")return denied(R::deadline);
    if(name=="cc8-revoke"||name=="manual-change"||name=="early-ordinary")return denied(R::manual_change);
    if(d.timing.intent!=A::mock_revoke_trial||d.recovery_state.intent!=I::none)return false;
    auto ack=f.ack(A::mock_revoke_trial,5,1240,1250);
    if(name=="revoke-unknown")ack.status.reset();
    emit(1260,s.acknowledge(ack,1260));
    if(name=="revoke-unknown")return denied(R::apply_uncertain);
    emit(1410,s.observe_revoked(f.request(6),f.pair(f.prepared,1280,1400),1410));
    if(d.recovery_state.intent!=I::release_carrier)return false;
    emit(1460,s.restore(f.request(7),f.sample(f.prepared,1450),true,1460));
    if(!sdr){
        if(d.recovery_state.intent!=I::restore_color)return false;
        auto color=f.prepared;color.color=f.orig.color;
        color.windows.value->encoding=2;color.windows.value->bpc=12;
        emit(1510,s.restore(f.request(8),f.sample(color,1500),true,1510));
        if(d.recovery_state.intent!=I::restore_original_advanced)return false;
    }
    auto original=f.pair(f.orig,1550,1670);
    if(name=="avi-drift")++original.second.value.avi.value->content_type;
    if(name=="vrr-drift")original.second.value.vrr.value->indicator=true;
    emit(1680,s.observe_restored(original,1680));
    if(name=="avi-drift"||name=="vrr-drift")return denied(R::inconsistent_snapshot);
    if(d.timing.phase!=T::observe_restore)return false;
    for(auto dt:{5000u,30000u,120000u,300000u,600000u}){
        auto end=1670+dt;
        if(name=="late-monitor"&&dt==30000)end+=2001;
        auto o=f.sample(f.orig,end);o.picture=p6::Picture::simulated_visible;
        if(name=="late-no-signal"&&dt==300000)o.picture=p6::Picture::simulated_no_signal;
        emit(end+10,s.monitor(o,end+10));
        if(name=="late-no-signal"&&dt==300000)return denied(R::delayed_failure)&&s.checkpoints()==3;
        if(name=="late-monitor"&&dt==30000)return denied(R::late_monitor)&&s.checkpoints()==1;
    }
    return d.timing.phase==T::software_observed&&d.recovery_state.phase==recovery::Phase::software_observed&&
           s.checkpoints()==5&&!d.physical_output_enabled;
}
inline bool scenario(const char*name,bool print){
    return name&&run_scenario(name,[&](uint64_t now,const bridge::SessionDecision&d,const p6::Key&k){
        const auto&t=d.timing;
        if(print)std::printf("{\"mock\":true,\"now_ms\":%llu,\"transaction\":%llu,\"generation\":%llu,"
            "\"lease\":%llu,\"op_id\":%llu,\"phase\":\"%s\",\"recovery\":\"%s\",\"intent\":\"%s\","
            "\"reason\":\"%s\",\"ownership\":\"%s\",\"admitted\":%s,\"physical_output_enabled\":false,\"writes_display\":false}\n",
            (unsigned long long)now,(unsigned long long)k.transaction,(unsigned long long)k.generation,
            (unsigned long long)k.lease,(unsigned long long)t.op_id,p6::phase_name(t.phase),mock::label(d.recovery_state.phase),
            t.intent==p6::Intent::none?mock::label(d.recovery_state.intent):p6::intent_name(t.intent),
            p6::reason_name(t.reason),p6::ownership_name(t.ownership),d.admitted?"true":"false");
    });
}
} // namespace tvled_v8::p61
