// SPDX-License-Identifier: GPL-2.0-or-later
#include "tvled-v8-rehearsal-bridge.h"
#include "tvled-v8-recovery-mock.h"
#include <cstdlib>
using namespace tvled_v8;
using namespace tvled_v8::link;
using namespace tvled_v8::recovery;
using namespace tvled_v8::mock;
using namespace tvled_v8::bridge;

namespace {
struct Fixture {
    HdmiLinkState original,base,a,b;
    FirstFrameProof grant{};
    Proof proof{};
    Fixture(bool hdr_desktop):original(hdr_desktop?hdr(100):neutral(100)),
        base(neutral(900)),a(dv(1010,7,true)),b(dv(1120,7,true)) {
        for(auto*s:{&a,&b}) {
            s->timing.value->logical_rr=24;s->timing.value->aspect=0x100009;
            s->timing.value->repetition=1;s->color.value->colorimetry=8;
            s->avi=known(AviRead{0,0,3,6,2,0,0,0,0});
        }
        a.begin_ms=1001;b.begin_ms=1110;
        grant.grant={17,5,41,42,1000,8};grant.first=grant.second=grant.grant;
        grant.first.observed_ms=a.end_ms;grant.second.observed_ms=b.end_ms;
        grant.now_ms=1200;grant.lease_expires_ms=1500;
        grant.reference_target_qualified=grant.timing_lease_owned=grant.guardian_alive=grant.owner_alive=true;
        grant.ready_authenticated=grant.same_adapter_fse=grant.exact_coverage=grant.clean_carrier=grant.locked_stop_clear=true;
        grant.bl_present=grant.el_present=grant.el_pair_confirmed=grant.same_frame_rpu=grant.gpu_ready=grant.pts_known=true;
        grant.bl_pts=grant.el_pts=grant.rpu_pts=100000;
        if(!grant.trial.plan(base,grant.grant,true)||!grant.trial.observe_trial(a,grant.grant)) std::exit(2);
        proof.nonce=grant.grant.transaction;proof.actor_id=grant.grant.owner;proof.owned_lease=51;
        proof.authenticated=proof.owner_alive=proof.sentinel_alive=proof.renderer_stopped=proof.independent=true;
    }
    bool admit(OfflineSession&s)const{return s.admit(original,base,a,b,grant,43,51,15000);}
    Decision step(OfflineSession&s,HdmiLinkState x) {
        proof.now=x.end_ms;
        auto binding=grant.grant;binding.observed_ms=x.end_ms;
        return s.step(x,binding,proof);
    }
};
int checks=0;
void expect(bool b,const char*why) {
    if(!b){std::fprintf(stderr,"FAIL %s\n",why);std::exit(1);}++checks;
}
void denial(const Decision&d,const char*name) {
    expect(d.phase==Phase::manual && d.intent==Intent::none,name);
}
void lifecycle(bool hdr_desktop,bool lose_late=false) {
    Fixture f(hdr_desktop);OfflineSession s;
    expect(f.admit(s),"P3 same transaction admissible");
    expect(s.request_stop().intent==Intent::quiesce_renderer,"P4 STOP");
    expect(f.step(s,dv(1300,7,true)).intent==Intent::end_dv_once,"owned tagged7 OFF once");
    expect(f.step(s,dv(1310,7,true)).intent==Intent::none,"no duplicate OFF");
    expect(f.step(s,dv(1400,0,true)).intent==Intent::revoke_owned_timing,"tagged0 revoke own P3 timing");
    expect(f.step(s,dv(1450,0,true)).intent==Intent::none,"tagged0 wait");
    expect(f.step(s,neutral(1500)).intent==Intent::none,"ordinary NV0 lease-release evidence");
    expect(f.step(s,neutral(1605)).intent==Intent::release_carrier,"stable neutral before carrier release");
    expect(f.step(s,neutral(1700)).intent==Intent::none,"wait carrier release");
    f.proof.carrier_released=true;
    auto d=f.step(s,neutral(1800));
    if(hdr_desktop) {
        expect(d.intent==Intent::restore_color,"restore prior color first");
        auto x=neutral(1900);x.color=f.original.color;
        x.windows.value->encoding=2;x.windows.value->bpc=12;
        expect(f.step(s,x).intent==Intent::restore_original_advanced,"restore prior HDR and WCG after color");
    } else expect(d.phase==Phase::verify,"SDR desktop unchanged after neutral");
    auto x=f.original;x.begin_ms=x.end_ms=2000;
    expect(f.step(s,x).intent==Intent::none,"observe only");
    x.begin_ms=x.end_ms=2120;
    d=f.step(s,x);expect(d.phase==Phase::observe,"exact restored desktop confirmed in software observations");
    unsigned count=0;
    for(auto dt:{5000u,30000u,120000u,300000u,600000u}) {
        x.begin_ms=x.end_ms=2120+dt;
        // Deliberately provide fabricated "visible" to prove the bridge still
        // refuses to claim physical verification.
        f.proof.physical=lose_late && count==3 ? Picture::no_signal:Picture::visible;
        d=f.step(s,x);++count;
        if(lose_late && count==4) {
            expect(d.phase==Phase::physical_failed && d.intent==Intent::none &&
                   s.checkpoints()==3,"late synthetic no-signal after three agreeing checks");
            expect(!f.admit(s),"no retry after late loss");
            expect(s.request_stop().phase==Phase::physical_failed,"terminal failure preserved");
            return;
        }
        expect(s.checkpoints()==count && d.intent==Intent::none,"passive checkpoint");
    }
    expect(d.phase==Phase::software_observed,"five software checkpoints, no physical claim");
    expect(!f.admit(s),"forbid rearm");
    expect(s.request_stop().phase==Phase::software_observed,"terminal observation preserved");
}
}
int main() {
    static_assert(!OfflineSession::physical_output_enabled &&
                  !FirstFrameDecision::physical_output_enabled &&
                  !Decision::physical_output_enabled,"software-only joined contract");
    lifecycle(true);lifecycle(false);lifecycle(true,true);
    for(int fault=0;fault<10;++fault) {
        Fixture f(true);OfflineSession s;
        if(fault==0)f.grant.second.generation++;
        if(fault==1)f.original.identity.value->target_id++;
        if(fault==2)f.grant.locked_stop_clear=false;
        if(fault<3){expect(!f.admit(s),"entry fault no admission or output");denial(s.request_stop(),"no fake STOP on failed entry");continue;}
        expect(f.admit(s),"valid admission before exit fault");
        auto x=dv(1300,7,true);f.proof.now=x.end_ms;
        auto binding=f.grant.grant;binding.observed_ms=x.end_ms;
        if(fault==3){denial(s.step(x,binding,f.proof),"no exit action before requested STOP");continue;}
        expect(s.request_stop().intent==Intent::quiesce_renderer,"STOP emitted");
        switch(fault) {
            case 4:binding.generation++;break;
            case 5:x.identity.value->target_id++;break;
            case 6:f.proof.renderer_stopped=false;break;
            case 7:f.proof.owned_lease++;break;
            case 8:x=neutral(1300);break;
            case 9:f.proof.nonce++;break;
        }
        denial(s.step(x,binding,f.proof),"exit fault no intent");
        denial(s.step(x,binding,f.proof),"terminal once");
    }
    // Also verify an immediate synthetic no-signal during STOP.
    Fixture f(true);OfflineSession late;expect(f.admit(late),"late failure setup");
    expect(late.request_stop().intent==Intent::quiesce_renderer,"late STOP");
    f.proof.physical=Picture::no_signal;
    expect(f.step(late,dv(1300,7,true)).phase==Phase::physical_failed,"synthetic no-signal preserved");
    std::printf("joined_v8_checks=%d physical_output_enabled=false\n",checks);
}
