// SPDX-License-Identifier: GPL-2.0-or-later
#include "tvled-p62-mock.h"
#include <cstdlib>
#include <type_traits>
using namespace tvled_v8;
using namespace tvled_v8::p62;
namespace {
using O=Operation;
using T=p6::Phase;
unsigned checks{};
void check(bool ok,const char*message){
    ++checks;
    if(!ok){std::fprintf(stderr,"FAIL %s\n",message);std::exit(1);}
}
void start(MockBackend&f){
    auto&b=f.port;
    check(f.begin().timing.phase==T::ready,"open");
    check(b.trial(f.request(1),550).pending==O::trial,"trial");
    check(b.receive(f.receipt(),580).timing.phase==T::trial_reads,"wait GET");
    check(b.observe_trial(f.pair(f.trial,610,730),740).timing.phase==T::owned,"trial verified");
    b.admit(f.request(2),f.pair(f.active,780,900,false),f.frame,910);
    b.stop(f.request(3),920);
    check(b.off(f.request(4),f.sample(f.active,950),960).pending==O::off,"OFF");
}
void released(MockBackend&f){
    start(f);auto&b=f.port;
    b.receive(f.receipt(),980);
    check(b.revoke(f.request(5),f.pair(f.trial,1100,1220),1230).pending==O::revoke,"neutral");
    check(b.receive(f.receipt(),1250).timing.phase==T::revoke_reads,"no release on ack alone");
    check(b.ordinary(f.request(6),f.pair(f.prepared,1280,1400),1410).pending==O::release,"release");
    b.receive(f.receipt(),1430);
}
}
int main(){
    static_assert(!OfflineBackend::physical_output_enabled&&!Report::physical_confirmed);
    static_assert(!std::is_copy_constructible_v<OfflineBackend>);
    for(auto name:scenario_names){
        unsigned prior=0;
        auto ok=run_scenario(name,[&](uint64_t now,const char*,Report d,const OfflineBackend&b,const p6::Key&k){
            check(!d.physical_confirmed&&!d.physical_output_enabled,"software only");
            check(d.count>=prior&&d.count<=prior+1&&d.count<=6,"bounded journal");
            if(d.count>prior){
                auto c=b.pending();
                check(c&&c->issued_ms==now&&c->key==k&&c->operation==d.pending,"bound command");
                for(unsigned j=0;j<prior;++j){
                    const auto&r=*b.record(j);
                    check(r.accepted&&r.received&&r.command.id!=c->id&&r.command.operation!=c->operation,"one shot");
                }
                if(prior==1||prior==2||prior==3||prior==4){
                    const auto&r=*b.record(prior-1);
                    check(r.evidence&&r.evidence->first.value.begin_ms>=r.received->end_ms&&
                          r.evidence->second.receipt_ms>=r.evidence->first.receipt_ms+100,"pair after receipt");
                }
            }
            prior=d.count;
            if(d.fault!=Fault::none)check(!b.pending()&&d.timing.phase==T::manual,"terminal");
            if(d.software_window_completed)check(d.ordinary_sdr&&d.checkpoints==5,"all checks");
        });
        check(ok,name.data());
    }
    for(int fault=0;fault<17;++fault){
        MockBackend f;start(f);auto&b=f.port;
        auto a=f.receipt();
        switch(fault){
        case 0:a.command.key.generation++;break;
        case 1:a.command.target.target_id++;break;
        case 2:a.command.id++;break;
        case 3:a.command.issued_ms++;break;
        case 4:a.command.operation=O::revoke;break;
        case 5:a.writer=f.key.sentinel;break;
        case 6:a.authenticated=false;break;
        case 7:a.owner_alive=false;break;
        case 8:a.sentinel_alive=false;break;
        case 9:a.attempted=false;break;
        case 10:a.status.reset();break;
        case 11:a.status=-1;break;
        case 12:a.begin_ms=959;break;
        case 13:a.end_ms=959;break;
        case 14:a.end_ms=981;break;
        case 15:b.tick(1210);break;
        case 16:b.off(f.request(4),f.sample(f.active,970),980);break;
        }
        auto d=b.receive(a,fault==15?1220:980);
        check(d.fault!=Fault::none&&d.count==2&&!b.pending(),"uncertain OFF");
        check(b.off(f.request(9),f.sample(f.active,1300),1310).count==2,"no retry");
        check(b.revoke(f.request(5),f.pair(f.trial,1400,1520),1530).count==2,"no revoke");
    }
    for(int i=0;i<5;++i){
        MockBackend f;start(f);auto&b=f.port;
        auto a=f.receipt();b.receive(a,980);
        if(i==0)b.receive(a,981);
        if(i==1)b.off(f.request(4),f.sample(f.active,1000),1010);
        auto p=f.pair(f.trial,1800,1930);
        if(i==2)p.first.value.begin_ms=969;
        auto d=b.revoke(f.request(5),p,i==4?1960:1959);
        if(i==2)check(d.fault==Fault::stale,"read began before OFF receipt");
        check(i==3?d.pending==O::revoke:d.fault!=Fault::none&&d.count==2,"OFF absolute bound");
    }
    for(int i=0;i<9;++i){
        MockBackend f;released(f);auto&b=f.port;
        auto loss=f.loss(1500);
        switch(i){
        case 0:loss.key.lease++;break;
        case 1:loss.target.path+="x";break;
        case 2:loss.reader=f.key.sentinel;break;
        case 3:loss.sequence=0;break;
        case 4:loss.observed_ms=1400;break;
        case 5:loss.observed_ms=1511;break;
        case 6:loss.authenticated=false;break;
        case 7:loss.independent=false;break;
        case 8:loss.picture=p6::Picture::simulated_visible;break;
        }
        check(!b.signal(loss,1510).signal_lost,"foreign evidence ignored");
        auto valid=f.loss(1520);valid.sequence=2;
        check(b.signal(valid,1530).fault==Fault::sdr_loss,"independent sink loss");
        check(b.restore(f.request(7),f.sample(f.prepared,1600),1610).count==4,"loss blocks further commands");
    }
    MockBackend f;released(f);
    check(f.port.restore(f.request(7),f.sample(f.prepared,1600),1610).fault==Fault::order,"resync mandatory");
    check(!scenario(nullptr,false)&&!scenario("unlisted",false),"allowlist");
    std::printf("p62_checks=%u physical_output_enabled=false\n",checks);
}
