// SPDX-License-Identifier: GPL-2.0-or-later
#include "tvled-p61-mock.h"
#include <cstdlib>
#include <type_traits>

using namespace tvled_v8;
using F=p61::Fixture;
using T=p6::Phase;
using I=recovery::Intent;
using A=p6::Intent;
namespace {
int checks{};
void check(bool b,const char*msg){
    ++checks;
    if(!b){std::fprintf(stderr,"FAIL %s\n",msg);std::exit(1);}
}
void denied(const bridge::SessionDecision&d){
    check(d.timing.phase==T::manual&&d.timing.intent==A::none&&d.recovery_state.intent==I::none,
          "sticky failure without intent");
}
void own(F&f){
    auto&s=f.session;
    check(f.begin().timing.phase==T::ready,"open");
    check(s.request_trial(f.request(1),550).timing.intent==A::mock_apply_trial,"trial once");
    check(s.acknowledge(f.ack(A::mock_apply_trial,1,560,580),590).timing.phase==T::trial_reads,"ack");
    check(s.observe_trial(f.pair(f.trial,610,730),740).timing.phase==T::owned,"own");
}
void stop(F&f){
    own(f);auto&s=f.session;
    check(s.admit(f.request(2),f.pair(f.active,780,900,false),f.frame,910).admitted,"admit");
    check(s.request_stop(f.request(3),920).recovery_state.intent==I::quiesce_renderer,"stop");
}
void revoke(F&f){
    stop(f);auto&s=f.session;
    check(s.off(f.request(4),f.sample(f.active,950),960).recovery_state.intent==I::end_dv_once,"off");
    check(s.request_revoke(f.request(5),f.pair(f.trial,1100,1220),1230).timing.intent==A::mock_revoke_trial,"revoke");
    check(s.acknowledge(f.ack(A::mock_revoke_trial,5,1240,1250),1260).timing.phase==T::revoke_reads,"ack revoke");
}
}
int main(){
    static_assert(!std::is_copy_constructible_v<bridge::P61Session>);
    static_assert(!bridge::P61Session::physical_output_enabled);
    for(auto name:p61::scenario_names){
        unsigned apply=0,off=0,revoke_count=0,release=0;
        bool ok=p61::run_scenario(name,[&](uint64_t,const bridge::SessionDecision&d,const p6::Key&k){
            check(k.lease==701&&k.transaction==17&&k.generation==5,"fixed binding");
            check(!d.physical_output_enabled&&d.recovery_state.phase!=recovery::Phase::physical_confirmed,"simulation only");
            check(d.recovery_state.intent!=I::revoke_owned_timing,"no second authority");
            apply+=d.timing.intent==A::mock_apply_trial;
            off+=d.recovery_state.intent==I::end_dv_once;
            revoke_count+=d.timing.intent==A::mock_revoke_trial;
            release+=d.recovery_state.intent==I::release_carrier;
            check(apply<=1&&off<=apply&&revoke_count<=off&&release<=revoke_count,"ordered once");
        });
        check(ok&&apply==1,name.data());
        if(name=="cc8-revoke"||name=="cc8-timeout"||name=="off-stuck"||name=="expired")
            check(!revoke_count,"no revoke on residual or expired");
    }
    for(int i=0;i<9;++i){
        F f;own(f);auto frames=f.pair(f.active,780,900,false);
        auto r=f.request(2);
        switch(i){
            case 0:r.caller=f.key.sentinel;break;
            case 1:r.key.lease++;break;
            case 2:frames.second.key.renderer.birth++;break;
            case 3:frames.first.reader=f.key.sentinel;break;
            case 4:f.frame.lease_expires_ms++;break;
            case 5:frames.first.value.timing.value->name="foreign";break;
            case 6:frames.second.value.vrr.value->possible=true;break;
            case 7:f.frame.locked_stop_clear=false;break;
            case 8:f.frame.grant.observed_ms=710;break;
        }
        denied(f.session.admit(r,frames,f.frame,910));
        denied(f.session.request_stop(f.request(3),920));
    }
    for(int i=0;i<5;++i){
        F f;stop(f);auto&s=f.session;
        auto tail=f.active;tail.hdr.value->mode=0;
        if(i==0){denied(s.off(f.request(4),f.sample(tail,950),960));continue;}
        s.off(f.request(4),f.sample(f.active,950),960);
        auto d=s.off(f.request(4),f.sample(tail,1050),1060);
        check(d.timing.phase==T::owned&&d.recovery_state.intent==I::none,"wait only");
        auto reads=f.pair(f.trial,1800,1930);
        auto r=f.request(5);
        if(i==1)r.caller=f.key.sentinel;
        if(i==2)reads.first.value.avi.value->extended_colorimetry=6;
        if(i==3)reads.second.stop_generation++;
        denied(s.request_revoke(r,reads,i==4?1960:1959));
        denied(s.tick(2051));
    }
    for(int i=0;i<5;++i){
        F f;revoke(f);auto&s=f.session;auto r=f.request(6);
        if(i==0)r.caller=f.key.sentinel;
        auto ordinary=f.pair(f.prepared,1280,1400);
        if(i==1)ordinary.second.value.avi.status=-1;
        auto d=s.observe_revoked(r,ordinary,1410);
        if(i<2){denied(d);continue;}
        check(d.recovery_state.intent==I::release_carrier,"release only after pair");
        if(i==2)r.caller=f.key.sentinel;
        if(i==3)f.prepared.vrr.value->indicator=true;
        if(i==4)f.prepared.color.value->depth++;
        denied(s.restore(r,f.sample(f.prepared,1450),true,1460));
    }
    for(int i=0;i<3;++i){
        F f;stop(f);
        if(i==0)denied(f.session.notify_manual_change(f.key));
        if(i==1)denied(f.session.notify_owner_lost(f.key));
        if(i==2)denied(f.session.tick(919));
        denied(f.session.off(f.request(4),f.sample(f.active,950),960));
    }
    // Direct P4 callers must not bypass the joined session's actor checks.
    for(int i=0;i<3;++i){
        recovery::Rehearsal engine;
        recovery::Proof p{};
        p.nonce=17;p.actor_id=41;p.owned_lease=701;
        p.authenticated=p.owner_alive=p.sentinel_alive=p.renderer_stopped=p.independent=p.set7_intent=true;
        engine.begin(mock::neutral(100),{17,41,43,701,15000},100);
        p.now=200;
        check(engine.step(mock::dv(200,7,true),p).intent==I::end_dv_once,"P4 OFF");
        if(i==0){p.actor=recovery::Actor::sentinel;p.actor_id=43;p.owner_alive=false;p.transferred=true;}
        if(i==1)++p.owned_lease;
        if(i==2){
            auto tail=mock::dv(300,0,true);tail.color.value->colorimetry=8;p.now=300;
            check(engine.step(tail,p).intent==I::none,"P4 tail wait");
        }
        p.now=1300;
        auto d=engine.step(mock::dv(1300,0,true),p);
        check(d.phase==recovery::Phase::manual&&d.intent==I::none,"P4 no unauthorized revoke");
    }
    F f;own(f);
    bridge::P61Session other(f.lock);
    auto x=f.pair(f.orig,120,230);auto y=f.pair(f.prepared,410,530);
    check(other.open(f.key,x,y,{1,f.trial},540).timing.reason==p6::Reason::lock_busy,"single lock");
    check(!p61::scenario("unknown",false),"allowlist");
    std::printf("p61_checks=%d physical_output_enabled=false\n",checks);
}
