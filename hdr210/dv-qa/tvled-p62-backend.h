// SPDX-License-Identifier: GPL-2.0-or-later
// Closed data-only backend protocol. No native handles, dispatch hooks or setters.
#pragma once
#include "tvled-p61-session.h"

namespace tvled_v8::p62 {
enum class Operation { none, trial, off, revoke, release, color, advanced };
enum class Fault { none, contract, order, authority, timeout, receipt, status, stale,
                   sdr_loss, delayed_loss };
inline constexpr uint64_t receipt_limit_ms=250;
struct Command {
    Operation operation{};
    p6::Key key{};
    LinkIdentity target{};
    uint64_t id{},issued_ms{};
};
struct Receipt {
    Command command{};
    p6::Actor writer{};
    uint64_t begin_ms{},end_ms{};
    bool authenticated{},owner_alive{},sentinel_alive{},attempted{};
    std::optional<int> status;
};
struct Record {
    Command command{};
    std::optional<Receipt> received;
    bool accepted{};
    // Exact independent GETs are kept separately from the command return.
    std::optional<p6::Pair> evidence;
};
// Independent synthetic sink channel. It contains no OS/driver readback.
struct SignalReport {
    p6::Key key{};
    LinkIdentity target{};
    p6::Actor reader{};
    uint64_t sequence{},observed_ms{};
    bool authenticated{},independent{};
    p6::Picture picture{};
};
struct Report {
    p6::Decision timing{};
    Fault fault{};
    Operation pending{};
    unsigned count{},checkpoints{};
    p6::Picture simulated_picture{};
    bool ordinary_sdr{},software_window_completed{},signal_lost{};
    static constexpr bool physical_output_enabled=false,physical_confirmed=false;
};

class OfflineBackend final {
    using T=p6::Phase;
    using A=p6::Intent;
    using I=recovery::Intent;
    using O=Operation;
    using D=bridge::SessionDecision;
    using Request=p6::OwnerRequest;
    using Obs=p6::Observation;
    using Pair=p6::Pair;
    bridge::P61Session session;
    p6::Key key{};
    LinkIdentity target{};
    std::array<Record,6> records{};
    unsigned used{};
    Report state{};
    uint64_t now_{},fence{},signal_seq{},signal_time{},ordinary_at{};
    bool opened{},trial_seen{},admitted{},stopped{},neutral_seen{},released{},restoring{};
    bool halted()const{return state.fault!=Fault::none;}
    void update(D d) {
        state.timing=d.timing;
        state.timing.intent=A::none; // only the journal exposes commands
        state.checkpoints=session.checkpoints();
        if(d.timing.phase==T::manual){
            state.fault=Fault::contract;
            state.pending=O::none;
        }
        if(d.timing.phase==T::software_observed)state.software_window_completed=true;
    }
    Report fail(Fault why) {
        if(!halted()){
            update(session.abort_uncertain());
            state.fault=why;state.pending=O::none;
        }
        return state;
    }
    bool advance(uint64_t now,bool allow_pending=false){
        if(halted()||state.software_window_completed)return false;
        if(now<now_){fail(Fault::stale);return false;}
        now_=now;
        if(state.pending!=O::none&&now-records[used-1].command.issued_ms>=receipt_limit_ms){
            fail(Fault::timeout);return false;
        }
        update(session.tick(now));
        if(halted())return false;
        if(!allow_pending&&state.pending!=O::none){fail(Fault::order);return false;}
        return true;
    }
    bool owner(const Request&r){
        if(r.key!=key||r.caller!=key.owner||!r.authenticated||!r.owner_alive||
           !r.sentinel_alive||!r.op_id){fail(Fault::authority);return false;}
        return true;
    }
    Report issue(O op,const Request&r) {
        if(halted())return state;
        if(!owner(r))return state;
        if(used>=records.size()||state.pending!=O::none)return fail(Fault::order);
        for(unsigned i=0;i<used;++i)
            if(records[i].command.operation==op||records[i].command.id==r.op_id)return fail(Fault::order);
        records[used++].command={op,key,target,r.op_id,now_};
        state.count=used;state.pending=op;
        return state;
    }
    bool fresh(const Obs&o){
        if(o.value.begin_ms<fence){fail(Fault::stale);return false;}
        return true;
    }
    bool last(O op)const{return used&&records[used-1].accepted&&records[used-1].command.operation==op;}
public:
    explicit OfflineBackend(p6::MockModeLock&lock):session(lock){}
    static constexpr bool physical_output_enabled=false;
    Report report()const{return state;}
    const Record* record(unsigned i)const{return i<used?&records[i]:nullptr;}
    const Command* pending()const{return state.pending==O::none?nullptr:&records[used-1].command;}
    Report tick(uint64_t now){
        if(state.software_window_completed&&now>now_)now_=now;
        advance(now,true);return state;
    }
    Report open(const p6::Key&k,const Pair&original,const Pair&prepared,const p6::Recipe&recipe,uint64_t now){
        if(!advance(now))return state;
        if(opened)return fail(Fault::order);
        update(session.open(k,original,prepared,recipe,now));
        if(!halted()){key=k;target=*prepared.second.value.identity.value;opened=true;}
        return state;
    }
    Report trial(const Request&r,uint64_t now){
        if(!advance(now)||!owner(r))return state;
        if(!opened||used)return fail(Fault::order);
        auto d=session.request_trial(r,now);update(d);
        return d.timing.intent==A::mock_apply_trial?issue(O::trial,r):fail(Fault::contract);
    }
    Report receive(const Receipt&a,uint64_t now){
        if(!advance(now,true))return state;
        if(!pending())return fail(Fault::order);
        auto&entry=records[used-1];
        entry.received=a;
        const auto&c=entry.command;
        if(a.command.operation!=c.operation||a.command.id!=c.id||a.command.issued_ms!=c.issued_ms||
           a.command.key!=key||!(a.command.target==target)||a.writer!=key.owner||!a.authenticated||
           !a.owner_alive||!a.sentinel_alive)return fail(Fault::receipt);
        if(a.begin_ms<c.issued_ms||a.end_ms<a.begin_ms||a.end_ms>now)return fail(Fault::stale);
        if(!a.attempted||!a.status||*a.status!=0)return fail(Fault::status);
        if(c.operation==O::trial||c.operation==O::revoke){
            const auto op=c.operation==O::trial?A::mock_apply_trial:A::mock_revoke_trial;
            update(session.acknowledge({key,a.writer,op,c.id,a.begin_ms,a.end_ms,true,true,true,true,a.status},now));
            if(halted())return state;
        }
        entry.accepted=true;fence=a.end_ms;state.pending=O::none;
        return state;
    }
    Report observe_trial(const Pair&p,uint64_t now){
        if(!advance(now)||!fresh(p.first))return state;
        if(!last(O::trial)||trial_seen)return fail(Fault::order);
        records[used-1].evidence=p;
        update(session.observe_trial(p,now));trial_seen=state.timing.phase==T::owned;
        return state;
    }
    Report admit(const Request&r,const Pair&p,const link::FirstFrameEvidence&proof,uint64_t now){
        if(!advance(now)||!owner(r))return state;
        if(!trial_seen||admitted)return fail(Fault::order);
        auto d=session.admit(r,p,proof,now);update(d);admitted=d.admitted;
        return state;
    }
    Report stop(const Request&r,uint64_t now){
        if(!advance(now)||!owner(r))return state;
        if(!admitted||stopped)return fail(Fault::order);
        auto d=session.request_stop(r,now);update(d);stopped=d.recovery_state.intent==I::quiesce_renderer;
        return state;
    }
    Report off(const Request&r,const Obs&o,uint64_t now){
        if(!advance(now)||!owner(r)||!fresh(o))return state;
        if(!stopped||!last(O::trial))return fail(Fault::order);
        auto d=session.off(r,o,now);update(d);
        return d.recovery_state.intent==I::end_dv_once?issue(O::off,r):fail(Fault::contract);
    }
    // A residual NV7 or CC8 read can only wait; it cannot issue another OFF.
    Report residual(const Request&r,const Obs&o,uint64_t now){
        if(!advance(now)||!owner(r)||!fresh(o))return state;
        if(!last(O::off))return fail(Fault::order);
        auto d=session.off(r,o,now);update(d);
        if(d.recovery_state.intent!=I::none)return fail(Fault::order);
        return state;
    }
    Report revoke(const Request&r,const Pair&p,uint64_t now){
        if(!advance(now)||!owner(r)||!fresh(p.first))return state;
        if(!last(O::off))return fail(Fault::order);
        records[used-1].evidence=p;
        auto d=session.request_revoke(r,p,now);update(d);
        return d.timing.intent==A::mock_revoke_trial?issue(O::revoke,r):fail(Fault::contract);
    }
    Report ordinary(const Request&r,const Pair&p,uint64_t now){
        if(!advance(now)||!owner(r)||!fresh(p.first))return state;
        if(!last(O::revoke))return fail(Fault::order);
        records[used-1].evidence=p;
        auto d=session.observe_revoked(r,p,now);update(d);
        if(d.recovery_state.intent!=I::release_carrier)return fail(Fault::contract);
        neutral_seen=true;ordinary_at=now;
        return issue(O::release,r);
    }
    // A second, post-release pair proves only the ordinary SDR software state.
    Report resync(const Pair&p,uint64_t now){
        if(!advance(now)||!fresh(p.first))return state;
        if(!neutral_seen||!last(O::release)||released)return fail(Fault::order);
        records[used-1].evidence=p;
        update(session.observe_sdr(p,now));
        if(state.timing.reason==p6::Reason::picture_lost){
            state.simulated_picture=p6::Picture::simulated_no_signal;
            state.signal_lost=true;state.fault=Fault::sdr_loss;
        }
        released=state.ordinary_sdr=!halted();
        return state;
    }
    Report restore(const Request&r,const Obs&o,uint64_t now){
        if(!advance(now)||!owner(r)||!fresh(o))return state;
        if(!released||restoring)return fail(Fault::order);
        auto d=session.restore(r,o,true,now);update(d);
        if(d.recovery_state.intent==I::restore_color)return issue(O::color,r);
        if(d.recovery_state.intent==I::restore_original_advanced){
            restoring=true;return issue(O::advanced,r);
        }
        restoring=d.recovery_state.phase==recovery::Phase::verify;
        return state;
    }
    Report restored(const Pair&p,uint64_t now){
        if(!advance(now)||!fresh(p.first))return state;
        if(!restoring)return fail(Fault::order);
        update(session.observe_restored(p,now));return state;
    }
    Report signal(const SignalReport&s,uint64_t now){
        // Unbound or replayed reports carry no evidence. They cannot release
        // a pending operation or suppress a later authenticated loss.
        if(halted()||!neutral_seen||now<now_||s.key!=key||!(s.target==target)||
           s.reader!=key.observer||!s.authenticated||!s.independent||s.sequence<=signal_seq||
           s.observed_ms<=signal_time||s.observed_ms<ordinary_at||
           s.observed_ms>now||now-s.observed_ms>250)return state;
        signal_seq=s.sequence;signal_time=s.observed_ms;
        state.simulated_picture=s.picture;
        if(s.picture!=p6::Picture::simulated_no_signal)return tick(now);
        const bool delayed=state.timing.phase==T::observe_restore||state.software_window_completed;
        update(session.notify_signal_loss(key));
        state.fault=delayed?Fault::delayed_loss:Fault::sdr_loss;
        state.signal_lost=true;
        return state;
    }
    Report monitor(const Obs&o,uint64_t now){
        if(halted())return state;
        if(state.software_window_completed){
            if(now<now_||o.picture!=p6::Picture::simulated_no_signal)return state;
        }else if(!advance(now))return state;
        const bool in_window=!state.software_window_completed;
        update(session.monitor(o,now));
        if(!halted()&&in_window)state.simulated_picture=o.picture;
        if(state.timing.reason==p6::Reason::delayed_failure&&o.picture==p6::Picture::simulated_no_signal){
            state.simulated_picture=p6::Picture::simulated_no_signal;
            state.signal_lost=true;state.fault=Fault::delayed_loss;
        }
        return state;
    }
};
} // namespace tvled_v8::p62
