// SPDX-License-Identifier: GPL-2.0-or-later
// Offline P3/P4 bridge backed by one sealed P6 transaction. No driver backend.
#pragma once
#include "tvled-p6-timing-transaction.h"

namespace tvled_v8::bridge {
struct SessionDecision {
    p6::Decision timing{};
    recovery::Decision recovery_state{recovery::Phase::idle,recovery::Intent::none,recovery::Reason::none};
    bool admitted{};
    static constexpr bool physical_output_enabled=false;
};

inline constexpr uint64_t off_wait_ms=1000;
class P61Session {
    using T=p6::Phase;
    using R=p6::Reason;
    using I=recovery::Intent;
    using P=recovery::Phase;
    using Obs=p6::Observation;
    using Request=p6::OwnerRequest;
    p6::P6TimingTransaction tx;
    recovery::Rehearsal engine;
    HdmiLinkState active{},colored{};
    uint64_t clock{},stop_at{},off_at{};
    bool admitted_{},color_requested{},advanced_requested{},carrier_released{};
    recovery::Reason error=recovery::Reason::none;

    SessionDecision result(I i=I::none)const {
        return {tx.status(),{tx.phase()==T::manual?P::manual:engine.phase(),i,error},admitted_&&!stop_at&&!tx.terminal()};
    }
    SessionDecision timing(p6::Decision d)const {
        auto out=result();out.timing=d;return out;
    }
    SessionDecision fail(R r) {
        if(!tx.terminal())tx.fail(r);
        return result();
    }
    bool advance(uint64_t now) {
        if(tx.terminal())return false;
        if(now<clock){fail(R::stale_get);return false;}
        clock=now;
        tx.tick(now);
        if(engine.cc8_expired(now)||(off_at&&tx.phase()==T::owned&&now-off_at>=off_wait_ms))
            fail(R::deadline);
        return !tx.terminal();
    }
    bool owner(const Request&r,uint64_t now) {
        if(!advance(now))return false;
        auto why=tx.validate_request(r);
        if(why!=R::none){fail(why);return false;}
        return true;
    }
    bool sample(const Obs&o,const HdmiLinkState&expected,uint64_t earliest) {
        auto why=tx.check_sample(o,expected,clock,tx.last_seq_,earliest,250,true,true);
        if(why!=R::none){
            fail(why==R::inconsistent_snapshot?R::manual_change:why);return false;
        }
        tx.accept(o);return true;
    }
    // All inputs have already passed P6 key, actor, sequence and STOP checks.
    // P4's revoke stays internal. Only P6 can emit the timing operation.
    recovery::Decision feed(const Obs&o,bool separate_verify_pair=false) {
        recovery::Proof p{};
        p.nonce=tx.key_.transaction;p.actor_id=tx.key_.owner.pid;p.owned_lease=tx.key_.lease;
        p.now=clock;p.authenticated=o.authenticated;p.owner_alive=o.owner_alive;
        p.sentinel_alive=o.sentinel_alive;p.renderer_stopped=o.renderer_quiesced;
        p.independent=o.independent;p.set7_intent=admitted_;p.carrier_released=carrier_released;
        if(!p.owner_alive){p.actor=recovery::Actor::sentinel;p.actor_id=tx.key_.sentinel.pid;}
        auto d=engine.step(o.value,p,separate_verify_pair);
        if(d.reason!=recovery::Reason::none){
            error=d.reason;
            fail(error==recovery::Reason::late_monitor?R::late_monitor:R::unexpected_phase);
        }
        return d;
    }
public:
    explicit P61Session(p6::MockModeLock&lock):tx(lock){}
    static constexpr bool physical_output_enabled=false;
    unsigned checkpoints()const{return tx.checkpoints();}
    SessionDecision tick(uint64_t now){advance(now);return result();}
    SessionDecision notify_signal_loss(const p6::Key&k){
        if(k!=tx.key_||tx.phase()==T::manual)return result();
        const bool delayed=tx.phase()==T::observe_restore||tx.phase()==T::software_observed;
        return timing(tx.fail(delayed?R::delayed_failure:R::picture_lost));
    }
    SessionDecision abort_uncertain(){return fail(R::apply_uncertain);}
    SessionDecision notify_manual_change(const p6::Key&k){return timing(tx.notify_manual_change(k));}
    SessionDecision notify_owner_lost(const p6::Key&k){return timing(tx.notify_owner_lost(k));}
    SessionDecision open(const p6::Key&k,const p6::Pair&original,const p6::Pair&prepared,
                         const p6::Recipe&recipe,uint64_t now) {
        if(!advance(now)||tx.phase()!=T::idle)return result();
        return timing(tx.open(k,original,prepared,recipe,now));
    }
    SessionDecision request_trial(const Request&r,uint64_t now) {
        if(!advance(now))return result();
        return timing(tx.request_trial(r,now));
    }
    SessionDecision acknowledge(const p6::ApplyReceipt&a,uint64_t now) {
        if(!advance(now))return result();
        return timing(tx.acknowledge(a,now));
    }
    SessionDecision observe_trial(const p6::Pair&reads,uint64_t now) {
        if(!advance(now))return result();
        return timing(tx.observe_trial(reads,now));
    }
    SessionDecision admit(const Request&r,const p6::Pair&frames,const link::FirstFrameEvidence&p,uint64_t now) {
        if(!owner(r,now))return result();
        if(tx.phase()!=T::owned||admitted_)return fail(R::unexpected_phase);
        const auto&k=tx.key_;
        const auto&g=p.grant;
        if(g.transaction!=k.transaction||g.generation!=k.generation||g.owner!=k.owner.pid||
           g.renderer!=k.renderer.pid||g.observed_ms<tx.last_end_||p.now_ms!=now||
           p.lease_expires_ms!=k.deadline_ms)return fail(R::foreign_receipt);
        active=tx.trial_;
        active.hdr.value->mode=7;
        if(g.cc==8){active.color.value->colorimetry=8;active.avi.value->extended_colorimetry=6;}
        auto why=tx.check_pair(frames,active,now,g.observed_ms,250,false,true);
        if(why!=R::none)return fail(why);
        if(!link::evaluate_frame_evidence(tx.prepared_,frames.first.value,frames.second.value,p).mock_admissible())
            return fail(R::inconsistent_snapshot);
        tx.accept_pair(frames);admitted_=true;
        return result();
    }
    SessionDecision request_stop(const Request&r,uint64_t now) {
        if(!owner(r,now))return result();
        if(!admitted_||stop_at)return fail(R::unexpected_phase);
        stop_at=now;
        const auto&k=tx.key_;
        auto d=engine.begin(tx.original_,{k.transaction,k.owner.pid,k.sentinel.pid,k.lease,k.deadline_ms},
                            tx.original_.end_ms);
        if(d.intent!=I::quiesce_renderer){error=d.reason;return fail(R::unexpected_phase);}
        return result(d.intent);
    }
    // Only the admitted mode7 signature, or its exact CC8 tail, can wait.
    // Ordinary/residual tags and unplanned fields forfeit ownership.
    SessionDecision off(const Request&r,const Obs&o,uint64_t now) {
        if(!owner(r,now))return result();
        if(!stop_at||tx.phase()!=T::owned)return fail(R::unexpected_phase);
        auto expected=active;
        const bool tail=link::classify_link(o.value)==link::LinkClass::tagged0;
        if(tail){
            if(!off_at||active.color.value->colorimetry!=8)return fail(R::manual_change);
            expected.hdr.value->mode=0;
        }else if(engine.waiting_cc8())return fail(R::manual_change);
        if(!sample(o,expected,off_at?(tx.last_end_>off_at?tx.last_end_:off_at):stop_at))return result();
        auto d=feed(o);
        if(tx.terminal())return result();
        if(!off_at&&d.intent==I::end_dv_once){off_at=now;return result(d.intent);}
        if(d.intent!=I::none)return fail(R::unexpected_phase);
        return result();
    }
    SessionDecision request_revoke(const Request&r,const p6::Pair&neutral,uint64_t now) {
        if(!owner(r,now))return result();
        if(!off_at||neutral.first.value.begin_ms<off_at)return fail(R::unexpected_phase);
        auto d=tx.request_revoke(r,neutral,now);
        if(d.intent!=p6::Intent::mock_revoke_trial)return timing(d);
        if(feed(neutral.first).intent!=I::revoke_owned_timing||
           feed(neutral.second).intent!=I::none||tx.terminal())return fail(R::unexpected_phase);
        return timing(d);
    }
    SessionDecision observe_revoked(const Request&r,const p6::Pair&reads,uint64_t now) {
        if(!owner(r,now))return result();
        auto d=tx.observe_revoked(reads,now);
        if(d.phase!=T::timing_released)return result();
        if(feed(reads.first).intent!=I::none||feed(reads.second).intent!=I::release_carrier||
           tx.terminal())return fail(R::unexpected_phase);
        return result(I::release_carrier);
    }
    // Optional additional paired ordinary-SDR observations after carrier release.
    SessionDecision observe_sdr(const p6::Pair&reads,uint64_t now) {
        if(!advance(now))return result();
        if(tx.phase()!=T::timing_released||engine.phase()!=P::color||carrier_released)
            return fail(R::unexpected_phase);
        auto why=tx.check_pair(reads,tx.prepared_,now,tx.last_end_,250,true,true);
        if(why!=R::none)return fail(why);
        tx.accept_pair(reads);
        return result();
    }
    SessionDecision restore(const Request&r,const Obs&o,bool released,uint64_t now) {
        if(!owner(r,now))return result();
        if(tx.phase()!=T::timing_released||advanced_requested||engine.phase()==P::verify||
           (carrier_released&&!released))return fail(R::unexpected_phase);
        if(!sample(o,color_requested?colored:tx.prepared_,tx.last_end_))return result();
        carrier_released=released;
        auto d=feed(o,true);
        if(tx.terminal())return result();
        if(d.intent==I::restore_color){
            color_requested=true;colored=tx.prepared_;colored.color=tx.original_.color;
            colored.windows.value->encoding=tx.original_.windows.value->encoding;
            colored.windows.value->bpc=tx.original_.windows.value->bpc;
        }
        if(d.intent==I::restore_original_advanced)advanced_requested=true;
        return result(d.intent);
    }
    SessionDecision observe_restored(const p6::Pair&reads,uint64_t now) {
        if(!advance(now))return result();
        if(!carrier_released||(!advanced_requested&&engine.phase()!=P::verify))return fail(R::unexpected_phase);
        if(tx.observe_restored(reads,now).phase!=T::observe_restore)return result();
        if(feed(reads.first).intent!=I::none||feed(reads.second).phase!=P::observe||
           tx.terminal())return fail(R::unexpected_phase);
        return result();
    }
    SessionDecision monitor(const Obs&o,uint64_t now) {
        // Success closes the scheduled software window, never the loss channel.
        // A delayed negative must still be fresh, ordered and bound to this target.
        if(tx.phase()==T::software_observed&&o.picture==p6::Picture::simulated_no_signal&&now>=clock){
            auto checked=o;checked.picture=p6::Picture::unknown;
            if(tx.check_sample(checked,tx.original_,now,tx.last_seq_,tx.last_end_,250,true,false)==R::none){
                clock=now;tx.accept(o);
                return timing(tx.fail(R::delayed_failure));
            }
        }
        if(!advance(now))return result();
        if(tx.phase()!=T::observe_restore)return fail(R::unexpected_phase);
        // Keep the final P6 success conditional on the passive P4 observation.
        auto why=tx.check_sample(o,tx.original_,now,tx.last_seq_,tx.last_end_,250,true,false);
        if(why!=R::none)return fail(why==R::inconsistent_snapshot?R::delayed_failure:why);
        auto d=feed(o);
        if(tx.terminal())return result();
        if(d.phase!=P::observe&&d.phase!=P::software_observed)return fail(R::unexpected_phase);
        tx.monitor(o,now);
        return result();
    }
};
} // namespace tvled_v8::bridge
