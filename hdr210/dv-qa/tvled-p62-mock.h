// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "tvled-p62-backend.h"
#include "tvled-p61-mock.h"

namespace tvled_v8::p62 {
inline constexpr std::array<std::string_view,26> scenario_names{{
    "normal","sdr-normal","unknown","trial-failed","trial-no-tag","trial-foreign",
    "off-stuck","off-timeout","off-lost","off-failed","off-late-neutral","off-cc8",
    "revoke-lost","revoke-still-tagged","release-lost","sdr-no-signal","sdr-drift",
    "sdr-stale","late-no-signal","post-window-no-signal","late-monitor","manual-change",
    "owner-lost","foreign-receipt","sdr-sink-loss","post-window-sink-loss"
}};
struct MockBackend : p61::Inputs {
    OfflineBackend port{lock};
    explicit MockBackend(bool sdr=false):Inputs(sdr){}
    Report begin(){
        auto x=pair(orig,120,230);auto y=pair(prepared,410,530);
        return port.open(key,x,y,{1,trial},540);
    }
    SignalReport loss(uint64_t when)const{
        return {key,*orig.identity.value,key.observer,1,when,true,true,p6::Picture::simulated_no_signal};
    }
    Receipt receipt()const{
        const auto*c=port.pending();
        if(!c)return {};
        return {*c,key.owner,c->issued_ms+1,c->issued_ms+10,true,true,true,true,0};
    }
};
inline const char* label(Operation op){
    switch(op){
    case Operation::none:return "none";case Operation::trial:return "mock-apply-trial";
    case Operation::off:return "end-dv-once";case Operation::revoke:return "mock-revoke-trial";
    case Operation::release:return "release-carrier";case Operation::color:return "restore-color";
    case Operation::advanced:return "restore-hdr-wcg";
    }return "invalid";
}
inline const char* label(Fault e){
    switch(e){
    case Fault::none:return "none";case Fault::contract:return "contract";case Fault::order:return "order";
    case Fault::authority:return "authority";case Fault::timeout:return "timeout";case Fault::receipt:return "receipt";
    case Fault::status:return "status";case Fault::stale:return "stale";case Fault::sdr_loss:return "sdr-loss";
    case Fault::delayed_loss:return "delayed-loss";
    }return "invalid";
}
template<class Sink> bool run_scenario(std::string_view name,Sink&&sink){
    bool found=false;for(auto n:scenario_names)found|=name==n;
    if(!found)return false;
    using O=Operation;using T=p6::Phase;
    const bool sdr=name=="sdr-normal";
    MockBackend f(sdr);auto&b=f.port;
    Report d;
    auto emit=[&](uint64_t now,const char*event,Report r){
        d=r;sink(now,event,d,static_cast<const OfflineBackend&>(b),f.key);
    };
    auto failed=[&](Fault fault,unsigned count){
        return d.fault==fault&&d.count==count&&d.pending==O::none&&d.timing.phase==T::manual;
    };
    auto receive=[&](uint64_t now){emit(now,"receipt",b.receive(f.receipt(),now));};
    emit(540,"open",f.begin());
    emit(550,"issue",b.trial(f.request(1),550));
    if(d.pending!=O::trial)return false;
    auto a=f.receipt();
    if(name=="trial-failed")a.status=-1;
    if(name=="trial-foreign")a.command.key.lease++;
    emit(580,"receipt",b.receive(a,580));
    if(name=="trial-failed")return failed(Fault::status,1);
    if(name=="trial-foreign")return failed(Fault::receipt,1);
    emit(740,"trial-pair",b.observe_trial(f.pair(name=="trial-no-tag"?f.prepared:f.trial,610,730),740));
    if(name=="trial-no-tag")return failed(Fault::contract,1);
    if(d.timing.phase!=T::owned)return false;
    emit(910,"admit",b.admit(f.request(2),f.pair(f.active,780,900,false),f.frame,910));
    emit(920,"stop",b.stop(f.request(3),920));
    emit(960,"issue",b.off(f.request(4),f.sample(f.active,950),960));
    if(d.pending!=O::off)return false;
    if(name=="off-timeout"||name=="off-lost"){
        auto late=f.receipt();
        emit(1210,"receipt-timeout",b.tick(1210));
        if(name=="off-lost")emit(1220,"late-receipt",b.receive(late,1220));
        return failed(Fault::timeout,2);
    }
    auto response=f.receipt();
    if(name=="off-failed")response.status=-1;
    if(name=="foreign-receipt")response.writer.birth++;
    emit(980,"receipt",b.receive(response,980));
    if(name=="off-failed")return failed(Fault::status,2);
    if(name=="foreign-receipt")return failed(Fault::receipt,2);
    emit(1020,"nv7",b.residual(f.request(4),f.sample(f.active,1010),1020));
    if(d.count!=2||d.fault!=Fault::none)return false;
    if(name=="off-stuck"){
        emit(1960,"nv7-deadline",b.tick(1960));
        return failed(Fault::contract,2)&&d.timing.reason==p6::Reason::deadline;
    }
    if(name=="off-late-neutral"){
        emit(12960,"late-neutral",b.revoke(f.request(5),f.pair(f.trial,12820,12950),12960));
        return failed(Fault::contract,2)&&d.timing.reason==p6::Reason::deadline;
    }
    auto tail=f.active;tail.hdr.value->mode=0;
    emit(1060,"cc8",b.residual(f.request(4),f.sample(tail,1050),1060));
    auto neutral=f.pair(name=="off-cc8"?tail:f.trial,1100,1220);
    if(name=="manual-change")neutral.second.value.color.value->policy++;
    auto request=f.request(5);
    if(name=="owner-lost")request.owner_alive=false;
    emit(1230,"neutral-pair",b.revoke(request,neutral,1230));
    if(name=="owner-lost")return failed(Fault::authority,2);
    if(name=="manual-change"||name=="off-cc8")return failed(Fault::contract,2);
    if(d.pending!=O::revoke)return false;
    if(name=="revoke-lost"){emit(1480,"receipt-timeout",b.tick(1480));return failed(Fault::timeout,3);}
    receive(1250);
    emit(1410,"ordinary-pair",b.ordinary(f.request(6),f.pair(name=="revoke-still-tagged"?f.trial:f.prepared,1280,1400),1410));
    if(name=="revoke-still-tagged")return failed(Fault::contract,3);
    if(d.pending!=O::release)return false;
    if(name=="release-lost"){emit(1660,"receipt-timeout",b.tick(1660));return failed(Fault::timeout,4);}
    receive(1430);
    auto ordinary=f.pair(f.prepared,1460,1580);
    if(name=="sdr-no-signal")ordinary.second.picture=p6::Picture::simulated_no_signal;
    if(name=="sdr-drift")ordinary.second.value.avi.value->vic++;
    if(name=="sdr-stale")ordinary.first.value.begin_ms=1419;
    emit(1590,"sdr-resync",b.resync(ordinary,1590));
    if(name=="sdr-no-signal")return failed(Fault::sdr_loss,4)&&d.signal_lost;
    if(name=="sdr-drift")return failed(Fault::contract,4);
    if(name=="sdr-stale")return failed(Fault::stale,4);
    if(!d.ordinary_sdr)return false;
    if(name=="sdr-sink-loss"){
        emit(1620,"sink-loss",b.signal(f.loss(1610),1620));
        return failed(Fault::sdr_loss,4)&&d.ordinary_sdr&&d.signal_lost;
    }
    emit(1640,"carrier-released",b.restore(f.request(7),f.sample(f.prepared,1630),1640));
    if(!sdr){
        if(d.pending!=O::color)return false;
        receive(1660);
        auto color=f.prepared;color.color=f.orig.color;color.windows.value->encoding=2;color.windows.value->bpc=12;
        emit(1710,"color",b.restore(f.request(8),f.sample(color,1700),1710));
        if(d.pending!=O::advanced)return false;
        receive(1730);
    }
    emit(1900,"restored",b.restored(f.pair(f.orig,1770,1890),1900));
    if(d.timing.phase!=T::observe_restore)return false;
    for(auto dt:{5000u,30000u,120000u,300000u,600000u}){
        auto end=1890+dt;
        if(name=="late-monitor"&&dt==30000)end+=2001;
        auto o=f.sample(f.orig,end);
        if(name!="unknown")o.picture=p6::Picture::simulated_visible;
        if(name=="late-no-signal"&&dt==300000)o.picture=p6::Picture::simulated_no_signal;
        emit(end+10,"monitor",b.monitor(o,end+10));
        if(name=="late-no-signal"&&dt==300000)return failed(Fault::delayed_loss,6)&&d.checkpoints==3;
        if(name=="late-monitor"&&dt==30000)return failed(Fault::contract,6)&&d.checkpoints==1;
    }
    if(name=="post-window-sink-loss"){
        emit(602230,"sink-loss",b.signal(f.loss(602220),602230));
        return failed(Fault::delayed_loss,6)&&d.software_window_completed&&d.signal_lost;
    }
    if(name=="post-window-no-signal"){
        auto o=f.sample(f.orig,602220);o.picture=p6::Picture::simulated_no_signal;
        emit(602230,"post-window",b.monitor(o,602230));
        return failed(Fault::delayed_loss,6)&&d.software_window_completed&&d.signal_lost;
    }
    return d.timing.phase==T::software_observed&&d.software_window_completed&&d.checkpoints==5&&
           d.count==(sdr?4u:6u)&&!d.physical_confirmed;
}
inline bool scenario(const char*name,bool print){
    return name&&run_scenario(name,[&](uint64_t now,const char*event,Report d,const OfflineBackend&b,const p6::Key&k){
        if(!print)return;
        const auto*r=b.record(d.count-1);
        const auto*ack=r&&r->received?&*r->received:nullptr;
        const auto*previous=d.count>1?b.record(d.count-2):nullptr;
        const auto*pair=r&&r->evidence?&*r->evidence:previous&&previous->evidence?&*previous->evidence:nullptr;
        const auto*evidence=r&&r->evidence?r:previous&&previous->evidence?previous:nullptr;
        const auto*picture=d.simulated_picture==p6::Picture::simulated_visible?"simulated-visible":
            d.simulated_picture==p6::Picture::simulated_no_signal?"simulated-no-signal":"unknown";
        auto yes=[](bool x){return x?"true":"false";};
        std::printf("{\"mock\":true,\"now_ms\":%llu,\"event\":\"%s\",\"transaction\":%llu,\"generation\":%llu,"
            "\"lease\":%llu,\"op_id\":%llu,\"intent\":\"%s\",\"commands\":%u,\"phase\":\"%s\","
            "\"ownership\":\"%s\",\"reason\":\"%s\",\"fault\":\"%s\",\"receipt_accepted\":%s,"
            "\"operation\":\"%s\",\"issued_ms\":%llu,\"receipt_end_ms\":%llu,\"evidence_op_id\":%llu,"
            "\"simulated_picture\":\"%s\",\"pair_first_ms\":%llu,\"pair_second_ms\":%llu,\"ordinary_sdr\":%s,\"checkpoints\":%u,"
            "\"software_window_completed\":%s,\"signal_lost\":%s,\"physical_evidence\":\"unknown\","
            "\"physical_confirmed\":false,\"physical_output_enabled\":false,\"writes_display\":false,\"status\":",
            (unsigned long long)now,event,(unsigned long long)k.transaction,(unsigned long long)k.generation,
            (unsigned long long)k.lease,(unsigned long long)(r?r->command.id:0),label(d.pending),d.count,
            p6::phase_name(d.timing.phase),p6::ownership_name(d.timing.ownership),p6::reason_name(d.timing.reason),
            label(d.fault),yes(r&&r->accepted),label(r?r->command.operation:Operation::none),
            (unsigned long long)(r?r->command.issued_ms:0),(unsigned long long)(ack?ack->end_ms:0),
            (unsigned long long)(evidence?evidence->command.id:0),picture,(unsigned long long)(pair?pair->first.receipt_ms:0),
            (unsigned long long)(pair?pair->second.receipt_ms:0),yes(d.ordinary_sdr),d.checkpoints,
            yes(d.software_window_completed),yes(d.signal_lost));
        if(ack&&ack->status)std::printf("%d",*ack->status);else std::printf("null");
        std::puts("}");
    });
}
} // namespace tvled_v8::p62
