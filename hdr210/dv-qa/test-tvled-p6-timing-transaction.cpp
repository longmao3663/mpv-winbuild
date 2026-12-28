// SPDX-License-Identifier: GPL-2.0-or-later
// Standalone offline P6 contract and fixed fixture mutation tests.
#include "tvled-p6-timing-mock.h"
#include <cstdlib>
#include <iostream>
#include <string_view>
using namespace tvled_v8::p6;
using Fixture=tvled_v8::p6::mock::Fixture;

namespace {
unsigned checks=0;
void expect(bool v,const char*name) {
    ++checks;if(!v){std::cerr<<"FAIL "<<name<<"\n";std::exit(1);}
}
void failure(const Decision&d,const char*name) {
    expect(d.phase==Phase::manual&&d.intent==Intent::none&&!d.physical_output_enabled,name);
}
void begin(Fixture&f,P6TimingTransaction&t) {
    expect(f.open(t).phase==Phase::ready,"valid snapshots");
    expect(t.request_trial(f.request(1001),550).intent==Intent::mock_apply_trial,"one apply intent");
}
void before_reads(Fixture&f,P6TimingTransaction&t) {
    begin(f,t);
    expect(t.acknowledge(f.ack(Intent::mock_apply_trial,1001,560,580),590).phase==Phase::trial_reads,"owner apply receipt");
}
void owned(Fixture&f,P6TimingTransaction&t) {
    before_reads(f,t);
    expect(t.observe_trial(f.pair(f.trial,610,730),740).ownership==Ownership::verified_owned,"mock ownership");
}
void before_revoke_reads(Fixture&f,P6TimingTransaction&t) {
    owned(f,t);
    expect(t.request_revoke(f.request(1002),f.pair(f.trial,910,1030),1040).intent==Intent::mock_revoke_trial,"one revoke intent");
    expect(t.acknowledge(f.ack(Intent::mock_revoke_trial,1002,1050,1060),1070).phase==Phase::revoke_reads,"owner revoke receipt");
}
void released(Fixture&f,P6TimingTransaction&t) {
    before_revoke_reads(f,t);
    expect(t.observe_revoked(f.pair(f.prepared,1090,1210),1220).ownership==Ownership::released,"mock timing released");
}
void scenarios(){
    for(auto example:scenario_names){
        unsigned apply=0,revoke=0;bool manual=false;Decision last{};
        expect(run_scenario(example,[&](const ReplayEvent&e){
            expect(!e.state.physical_output_enabled&&e.binding.transaction==17&&e.binding.generation==5,"scenario bound mock");
            if(manual)expect(e.state.intent==Intent::none,"no intent after terminal fault");
            if(e.state.intent==Intent::mock_apply_trial){++apply;expect(e.state.op_id==1001,"apply identity");}
            if(e.state.intent==Intent::mock_revoke_trial){++revoke;expect(e.state.op_id==1002,"revoke identity");}
            manual|=e.state.phase==Phase::manual;last=e.state;
        }),"fixed scenario expected outcome");
        expect(apply==1&&revoke<=1,"no second apply/revoke");
        const bool success=example=="normal"||example=="sdr-normal"||example=="duplicate";
        expect(success?last.phase==Phase::software_observed:last.phase==Phase::manual,"truthful terminal scenario");
    }
    expect(!run_scenario("not-a-fixture",[](const ReplayEvent&){}),"unknown fixture rejected");
}
void snapshot_faults(){
    for(int i=0;i<11;++i){
        Fixture f;P6TimingTransaction t(f.lock);
        auto a=f.pair(f.orig,120,230),b=f.pair(f.prepared,410,530);
        switch(i){
        case 0:a.second.value.identity.status=-1;break;
        case 1:a.second.value.os_timing.status=-1;break;
        case 2:a.second.value.windows.value.reset();break;
        case 3:a.second.value.hdr.status=-1;break;
        case 4:a.second.value.output.status=-1;break;
        case 5:a.second.value.color.value.reset();break;
        case 6:a.second.value.timing.status=-1;break;
        case 7:a.second.value.vrr.status.reset();break;
        case 8:a.second.value.avi.value.reset();break;
        case 9:b.second.value.identity.value->target_id++;break;
        case 10:b.second.value.os_timing.value->desktop_x+=10;break;
        }
        failure(t.open(f.key,a,b,Recipe{1,f.trial},540),"incomplete or changed snapshots fail");
        expect(t.ownership()==Ownership::none,"no ownership from bad baseline");
        expect(t.request_trial(f.request(1001),550).intent==Intent::none,"no trial after failure");
    }
    for(int i=0;i<4;++i){
        Fixture f;P6TimingTransaction t(f.lock);
        switch(i){case 0:f.key.generation=0;break;case 1:f.key.lease=0;break;
            case 2:f.key.observer.pid=f.key.owner.pid;break;case 3:f.key.deadline_ms=20000;break;}
        failure(f.open(t),"invalid owner/birth/generation or lease deadline");
    }
    {Fixture f;P6TimingTransaction t(f.lock);auto a=f.pair(f.orig,120,230),b=f.pair(f.prepared,410,530);
        failure(t.open(f.key,a,b,Recipe{0,f.trial},540),"unregistered synthetic recipe");}
}
void profile_picture_and_expiry_faults() {
    for(int i=0;i<9;++i){
        Fixture f;P6TimingTransaction t(f.lock);auto a=f.pair(f.orig,120,230),b=f.pair(f.prepared,410,530);
        switch(i){
        case 0:f.trial.timing.value->flags=1;break;
        case 1:f.trial.timing.value->logical_rr=60;break;
        case 2:f.trial.timing.value->aspect=0;break;
        case 3:f.trial.timing.value->repetition=2;break;
        case 4:f.trial.avi.value->vic=1;break;
        case 5:f.trial.avi.value->colorimetry=2;break;
        case 6:f.trial.avi.value->it_content=1;break;
        case 7:b.first.value.timing.value->flags=b.second.value.timing.value->flags=3;break;
        case 8:f.trial.timing.value->name="unregistered-tag-name";break;
        }
        auto d=t.open(f.key,a,b,Recipe{1,f.trial},540);
        expect(d.phase==Phase::manual&&d.reason==Reason::invalid_recipe&&d.intent==Intent::none,"raw tag with arbitrary model signature rejected");
    }
    for(int i=0;i<5;++i){
        Fixture f;P6TimingTransaction t(f.lock);
        if(i<2){
            auto a=f.pair(f.orig,120,230),b=f.pair(f.prepared,410,530);
            (i==0?a.first:b.second).picture=Picture::simulated_no_signal;
            auto d=t.open(f.key,a,b,Recipe{1,f.trial},540);
            expect(d.reason==Reason::picture_lost&&d.intent==Intent::none,"explicit initial picture loss closes gate");
        }else if(i==2){
            before_reads(f,t);auto p=f.pair(f.trial,610,730);p.second.picture=Picture::simulated_no_signal;
            expect(t.observe_trial(p,740).reason==Reason::picture_lost,"trial picture loss no ownership");
        }else if(i==3){
            owned(f,t);auto p=f.pair(f.trial,910,1030);p.first.picture=Picture::simulated_no_signal;
            auto d=t.request_revoke(f.request(1002),p,1040);expect(d.reason==Reason::picture_lost&&d.intent==Intent::none,"picture loss cannot revoke");
        }else{
            released(f,t);auto p=f.pair(f.orig,1310,1430);p.first.picture=Picture::simulated_no_signal;
            expect(t.observe_restored(p,1440).reason==Reason::picture_lost,"bad restore picture no recovery observation");
        }
    }
    {Fixture f;P6TimingTransaction t(f.lock);begin(f,t);
     auto d=t.request_trial(f.request(1001),15000);expect(d.phase==Phase::manual&&d.reason==Reason::deadline,"expired duplicate trial terminal");}
    {Fixture f;P6TimingTransaction t(f.lock);before_reads(f,t);
     auto d=t.acknowledge(f.ack(Intent::mock_apply_trial,1001,560,580),15000);
     expect(d.phase==Phase::manual&&d.reason==Reason::deadline,"expired duplicate ack terminal");}
    {Fixture f;P6TimingTransaction t(f.lock);owned(f,t);auto p=f.pair(f.trial,910,1030);
     expect(t.request_revoke(f.request(1002),p,1040).intent==Intent::mock_revoke_trial,"revoke fixture");
     auto d=t.request_revoke(f.request(1002),p,15000);expect(d.phase==Phase::manual&&d.reason==Reason::deadline,"expired duplicate revoke terminal");}
}
void request_and_lock_faults() {
    {Fixture f;P6TimingTransaction t(f.lock),other(f.lock);
        expect(f.open(t).phase==Phase::ready,"first owner claims mode lease");
        Fixture f2;f2.key.transaction++;f2.key.lease++;
        auto a=f2.pair(f2.orig,120,230),b=f2.pair(f2.prepared,410,530);
        auto d=other.open(f2.key,a,b,Recipe{1,f2.trial},540);
        expect(d.phase==Phase::manual&&d.reason==Reason::lock_busy&&d.intent==Intent::none,"second transaction cannot claim same dispatcher lock");
        expect(t.request_trial(f.request(1001),550).intent==Intent::mock_apply_trial,"first owner unaffected");
    }
    for(int i=0;i<5;++i){
        Fixture f;P6TimingTransaction t(f.lock);
        expect(f.open(t).phase==Phase::ready,"request gate ready");
        auto r=f.request(1001);
        switch(i){case 0:r.key.generation++;break;case 1:r.caller.birth++;break;
            case 2:r.authenticated=false;break;case 3:r.owner_alive=false;break;case 4:r.sentinel_alive=false;break;}
        failure(t.request_trial(r,550),"foreign/dead request emits no mock setter");
        expect(t.ownership()==Ownership::none,"no possible lease on rejected request");
    }
    {Fixture f;P6TimingTransaction t(f.lock);owned(f,t);
        auto r=f.request(1002);r.caller.pid=f.key.renderer.pid;
        failure(t.request_revoke(r,f.pair(f.trial,910,1030),1040),"renderer cannot revoke owner lease");
        expect(t.ownership()==Ownership::uncertain,"no reownership after foreign revoke");
    }
}
void ack_faults(){
    for(int i=0;i<11;++i){
        Fixture f;P6TimingTransaction t(f.lock);begin(f,t);
        auto a=f.ack(Intent::mock_apply_trial,1001,560,580);
        switch(i){
        case 0:a.key.generation++;break;
        case 1:a.writer.birth++;break;
        case 2:a.op_id++;break;
        case 3:a.operation=Intent::mock_revoke_trial;break;
        case 4:a.authenticated=false;break;
        case 5:a.status.reset();break;
        case 6:a.driver_called=false;break;
        case 7:a.begin_ms=549;break;
        case 8:a.end_ms=591;break;
        case 9:a.owner_alive=false;break;
        case 10:a.sentinel_alive=false;break;
        }
        failure(t.acknowledge(a,590),"foreign/lost/failed/uncertain apply");
        expect(t.ownership()==Ownership::uncertain,"issued operation remains uncertain");
        expect(t.request_trial(f.request(2000),600).intent==Intent::none,"no retry");
        expect(t.observe_trial(f.pair(f.trial,610,730),740).ownership==Ownership::uncertain,"no raw GET creates ownership after failed apply");
    }
}
void trial_read_faults(){
    for(int i=0;i<18;++i){
        Fixture f;P6TimingTransaction t(f.lock);before_reads(f,t);
        auto r=f.pair(f.trial,610,730);
        switch(i){
        case 0:r.second.sequence=r.first.sequence;break;
        case 1:r.second.receipt_ms=700;break;
        case 2:r.second.value.begin_ms=r.first.receipt_ms-1;break;
        case 3:r.first.value.begin_ms=579;break;
        case 4:r.second.value.begin_ms=699;r.second.value.end_ms=r.second.receipt_ms=709;break;
        case 5:r.second.reader.birth++;break;
        case 6:r.second.key.lease++;break;
        case 7:r.second.independent=false;break;
        case 8:r.second.authenticated=false;break;
        case 9:r.second.owner_alive=false;break;
        case 10:r.second.sentinel_alive=false;break;
        case 11:r.second.renderer_quiesced=false;break;
        case 12:r.second.value.color.value->depth++;break;
        case 13:r.second.value.os_timing.value->desktop_x++;break;
        case 14:r.second.value.timing.value->flags++;break;
        case 15:r.second.value.vrr.value->indicator=true;break;
        case 16:r.second.value.avi.value->it_content++;break;
        case 17:r.second.value.windows.value->hdr_supported=false;break;
        }
        failure(t.observe_trial(r,740),"complete fresh independent pair required");
        expect(t.ownership()==Ownership::uncertain,"failed pair not owned");
    }
    {Fixture f;P6TimingTransaction t(f.lock);before_reads(f,t);
     auto p=f.pair(f.trial,610,730);failure(t.observe_trial(p,15000),"deadline before trial confirmation");}
}
void revoke_restore_faults(){
    {Fixture f;P6TimingTransaction t(f.lock);owned(f,t);
     auto p=f.pair(f.trial,910,1030);failure(t.request_revoke(f.request(1001),p,1040),"no operation nonce reuse");}
    {Fixture f;P6TimingTransaction t(f.lock);owned(f,t);
     auto p=f.pair(f.prepared,910,1030);failure(t.request_revoke(f.request(1002),p,1040),"ordinary before owned revoke is ambiguous");}
    {Fixture f;P6TimingTransaction t(f.lock);before_revoke_reads(f,t);
     auto p=f.pair(f.trial,1090,1210);failure(t.observe_revoked(p,1220),"tag remains after revoke");expect(t.ownership()==Ownership::uncertain,"no tag release");}
    {Fixture f;P6TimingTransaction t(f.lock);before_revoke_reads(f,t);
     auto p=f.pair(f.prepared,1090,1210);p.second.value.avi.value->extended_colorimetry++;
     failure(t.observe_revoked(p,1220),"ordinary raw tag insufficient");
     expect(t.ownership()==Ownership::uncertain,"no ownership release on changed AVI");}
    {Fixture f;P6TimingTransaction t(f.lock);owned(f,t);
     auto p=f.pair(f.orig,1090,1210);failure(t.observe_restored(p,1220),"no restore before revoke");}
    {Fixture f;P6TimingTransaction t(f.lock);released(f,t);
     auto p=f.pair(f.orig,1310,1430);p.second.value.color.value->depth++;failure(t.observe_restored(p,1440),"exact original color required");
     expect(t.ownership()==Ownership::released,"restore fault cannot reissue revoke");}
    {Fixture f;P6TimingTransaction t(f.lock);released(f,t);
     auto p=f.pair(f.orig,1310,1430);expect(t.observe_restored(p,1440).phase==Phase::observe_restore,"pass exact HDR restore");
     auto m=f.sample(f.orig,6430);m.value.vrr.value->requested=true;
     failure(t.monitor(m,6440),"delayed manual output change detected");}
    {Fixture f;P6TimingTransaction t(f.lock);begin(f,t);
     failure(t.tick(15000),"missing apply receipt expires");expect(t.ownership()==Ownership::uncertain,"expired unknown setter");}
    {Fixture f;P6TimingTransaction t(f.lock);owned(f,t);
     expect(t.request_revoke(f.request(1002),f.pair(f.trial,910,1030),1040).intent==Intent::mock_revoke_trial,"revoke once");
     failure(t.tick(15000),"missing revoke receipt expires");expect(t.ownership()==Ownership::uncertain,"expired unknown revoke");}
}
}
int main(int argc,char**argv){
    static_assert(!P6TimingTransaction::physical_output_enabled&&!Decision::physical_output_enabled,"mock-only");
    if(argc==2)return tvled_v8::p6::mock::scenario(argv[1],true)?0:2;
    if(argc!=1)return 2;
    scenarios();snapshot_faults();profile_picture_and_expiry_faults();request_and_lock_faults();ack_faults();trial_read_faults();revoke_restore_faults();
    std::cout<<"p6_timing_checks="<<checks<<" failed=0 physical_output_enabled=false\n";
}

