// SPDX-License-Identifier: GPL-2.0-or-later
// P6 timing-only, data-only transaction contract. No display APIs.
#pragma once
#include "tvled-p6-timing-transaction.h"
#include <array>
#include <vector>

namespace tvled_v8::p6_native_timing {
enum class Profile { original_hdr, ordinary, tagged };
enum class Action { hdr_off, try_timing, revert_timing, restore_hdr };
enum class Phase { empty, original, ordinary, tagged, untagged_trial, ordinary_after, restored, pending, unresolved };
enum class Result { none, invalid_proof, deadline, action_order, duplicate, unknown_receipt, wrong_state, owner_lost };
struct Actor {uint64_t pid{},birth{},session{};
    bool valid()const{return pid&&birth;}
    bool operator==(const Actor&o)const{return pid==o.pid&&birth==o.birth&&session==o.session;}
};
struct Binding {
    uint64_t nonce_hi{},nonce_lo{},generation{},lease_until{},recovery_until{};
    Actor owner{},observer{},sentinel{};
    bool valid(uint64_t start)const {
        return (nonce_hi||nonce_lo)&&generation&&owner.valid()&&observer.valid()&&sentinel.valid()&&
            owner.session==observer.session&&owner.session==sentinel.session&&
            owner.pid!=observer.pid&&owner.pid!=sentinel.pid&&observer.pid!=sentinel.pid&&
            lease_until>start&&lease_until-start<=15000&&recovery_until>lease_until&&
            recovery_until-lease_until<=8000;
    }
};
struct Sample {
    uint64_t nonce_hi{},nonce_lo{},generation{},op_id{},sequence{};
    Actor reader{};
    HdmiLinkState value{};
    bool authenticated{},independent{};
};
struct Pair {Sample first{},second{};};
struct ActionRecord {
    Action action{};
    uint64_t id{},intent_flushed{},dispatched{},call_returned{},receipt_flushed{};
    Actor owner{};
    std::optional<int> status;
    bool durable_intent{},attempted{},durable_receipt{},observation_sealed{};
};
inline bool profile(const HdmiLinkState&s,Profile state){
    if(!p6::complete(s))return false;
    const bool hdr=state==Profile::original_hdr,tag=state==Profile::tagged;
    const auto&t=*s.timing.value;const auto&w=*s.windows.value;const auto&v=*s.vrr.value;
    const auto&a=*s.avi.value;const auto&c=*s.color.value;const auto&h=*s.hdr.value;
    return link::classify_timing(s)==(tag?link::TimingClass::tagged:link::TimingClass::ordinary)&&
        t.name==(tag?"CUST:3840x2160x23.976Hz":"HDMI EXT: 3840x2160x23.98/24hz")&&
        !t.flags&&t.logical_rr==24&&t.aspect==0x100009&&t.repetition==1&&
        w.hdr_supported&&w.wcg_supported&&!w.wcg_user&&w.hdr_user==hdr&&
        w.active_mode==(hdr?2u:0u)&&!w.encoding&&w.bpc==8&&*s.output.value==(hdr?1u:0u)&&
        !v.enabled&&!v.in_mode&&!v.requested&&!v.possible&&!v.indicator&&
        !a.vic&&!a.space&&a.colorimetry==(hdr?3u:0u)&&a.extended_colorimetry==(hdr?6u:0u)&&
        a.rgb_range==2&&a.ycc_range==2&&!a.pixel_repeat&&a.it_content==1&&!a.content_type&&
        !c.format&&!c.range&&c.bpc==2&&c.colorimetry==(hdr?8u:0u)&&!c.policy&&!c.depth&&
        !h.format&&!h.range&&h.bpc==2&&h.mode==(hdr?2u:0u);
}
inline bool same_target(const HdmiLinkState&a,const HdmiLinkState&b){
    return p6::complete(a)&&p6::complete(b)&&link::same_endpoint(a,b)&&*a.os_timing.value==*b.os_timing.value;
}
inline bool tagged_delta_only(const HdmiLinkState&ordinary,const HdmiLinkState&tagged){
    if(!profile(ordinary,Profile::ordinary)||!profile(tagged,Profile::tagged))return false;
    auto expected=ordinary;
    // Observation-only comparison of empirically recorded tag fields. These
    // values are never used to construct a native timing write.
    expected.timing.value->status_bits=tagged.timing.value->status_bits;
    expected.timing.value->name=tagged.timing.value->name;
    return p6::exact_snapshot(expected,tagged)&&!p6::exact_snapshot(ordinary,tagged);
}
inline bool trial_delta_only(const HdmiLinkState&before,const HdmiLinkState&after){
    if(!profile(before,Profile::ordinary)||!same_target(before,after))return false;
    auto expected=before;
    expected.timing.value->status_bits=after.timing.value->status_bits;
    expected.timing.value->name=after.timing.value->name;
    return p6::exact_snapshot(expected,after);
}
// Public SDK status codes for invalid arguments or unsupported operation.
// A generic error or timeout cannot establish a rejected trial.
inline bool rejected_try(int status){return status==-187||status==-104||status==-5;}
class Transaction {
    Binding bind{}; Phase phase_=Phase::empty;Result error_=Result::none;
    HdmiLinkState initial{},ordinary{},tagged{};
    std::array<ActionRecord,4> journal{};unsigned used{};
    uint64_t seq{},last_end{},last_op{},last_receipt{};
    bool stop_proven{},cancelled{};
    bool fail(Result e){phase_=Phase::unresolved;error_=e;return false;}
    bool bound(const Sample&s,uint64_t op)const{
        return s.authenticated&&s.independent&&s.nonce_hi==bind.nonce_hi&&s.nonce_lo==bind.nonce_lo&&
            s.generation==bind.generation&&s.op_id==op&&s.reader==bind.observer;
    }
    bool pair(const Pair&p,uint64_t op,uint64_t now,uint64_t until){
        const auto&a=p.first.value;const auto&b=p.second.value;
        if(now>=until||op<=last_op||!bound(p.first,op)||!bound(p.second,op)||
           p.first.sequence!=seq+1||p.second.sequence!=seq+2||
           a.begin_ms<last_end||a.begin_ms<last_receipt||a.end_ms<a.begin_ms||
           b.begin_ms<a.end_ms||b.begin_ms-a.end_ms<100||b.end_ms<b.begin_ms||
           b.end_ms>now||now-b.end_ms>250||!p6::exact_snapshot(a,b))return false;
        seq=p.second.sequence;last_end=b.end_ms;last_op=op;return true;
    }
    uint64_t until(Action a)const {
        return a==Action::hdr_off||a==Action::try_timing?bind.lease_until:bind.recovery_until;
    }
    bool permitted(Action a)const{
        if(a==Action::hdr_off)return !cancelled&&!stop_proven&&phase_==Phase::original;
        if(a==Action::try_timing)return phase_==Phase::ordinary&&!stop_proven&&!cancelled;
        if(a==Action::revert_timing)return (phase_==Phase::tagged||phase_==Phase::untagged_trial)&&stop_proven;
        return stop_proven&&(phase_==Phase::ordinary_after||
            (phase_==Phase::ordinary&&used==1&&journal[0].action==Action::hdr_off&&journal[0].observation_sealed));
    }
    const HdmiLinkState& expected(Action a)const{
        if(a==Action::hdr_off)return initial;
        if(a==Action::revert_timing)return tagged;
        return ordinary;
    }
public:
    static constexpr bool physical_authority=false;
    explicit Transaction(Binding b):bind(b){}
    Phase phase()const{return phase_;}
    Result error()const{return error_;}
    unsigned count()const{return used;}
    bool stop(const Actor&sentinel,bool authentic,uint64_t now){
        if(phase_==Phase::unresolved||phase_==Phase::restored||!authentic||!(sentinel==bind.sentinel)||
            now>=bind.recovery_until)return fail(Result::invalid_proof);
        stop_proven=true;return true;
    }
    bool begin(const Pair&p,uint64_t op,uint64_t now){
        if(stop_proven||phase_!=Phase::empty||!bind.valid(p.first.value.begin_ms)||
            !pair(p,op,now,bind.lease_until)||!profile(p.second.value,Profile::original_hdr))
            return fail(Result::invalid_proof);
        initial=p.second.value;phase_=Phase::original;return true;
    }
    // Grant an action only after another independent exact fresh pair and a
    // flushed intent. The caller binds the real backend separately; no proof
    // in this data-only class can sign a native device authorization.
    bool issue(Action a,const Pair&pre,uint64_t op,uint64_t observed_now,
               Actor writer,bool owner_alive,bool sentinel_alive,uint64_t intent_flushed,uint64_t dispatch_now,const Pair* refreshed=nullptr){
        if(phase_==Phase::unresolved||phase_==Phase::restored)return false;
        if(!owner_alive||!sentinel_alive||!(writer==bind.owner))return fail(Result::owner_lost);
        if(!permitted(a)||used>=journal.size())return fail(Result::action_order);
        for(unsigned i=0;i<used;++i)if(journal[i].action==a)return fail(Result::duplicate);
        const auto end=until(a);
        if(intent_flushed<observed_now||dispatch_now<intent_flushed||dispatch_now>=end)
            return fail(Result::deadline);
        if(!pair(pre,op,observed_now,end)||!p6::exact_snapshot(expected(a),pre.second.value))
            return fail(Result::invalid_proof);
        // Time spent persisting an intent cannot bypass its absolute expiry.
        if(refreshed){
            if(refreshed->first.value.begin_ms<intent_flushed||
               !pair(*refreshed,refreshed->first.op_id,dispatch_now,end)||
               !p6::exact_snapshot(pre.second.value,refreshed->second.value))
                return fail(Result::invalid_proof);
        }
        if(dispatch_now-last_end>250)return fail(Result::deadline);
        journal[used++]={a,op,intent_flushed,dispatch_now,0,0,writer,std::nullopt,true,true,false,false};
        phase_=Phase::pending;return true;
    }
    // The final atomic entry gate lost to STOP before native dispatch.
    // Keep consumed GET sequence, remove only the undispatched reservation.
    bool cancel_reservation(uint64_t op){
        if(phase_!=Phase::pending||!used)return false;
        auto&r=journal[used-1];
        if(r.id!=op||r.status||(r.action!=Action::try_timing&&r.action!=Action::hdr_off))return false;
        phase_=r.action==Action::hdr_off?Phase::original:Phase::ordinary;
        cancelled=true;r={};--used;return true;
    }
    bool receipt(uint64_t action_id,Actor writer,std::optional<int> status,
                 uint64_t returned,uint64_t flushed,bool durable,bool owner_alive){
        if(phase_!=Phase::pending||!used)return false;
        auto&r=journal[used-1];
        if(!owner_alive||!(writer==bind.owner)||r.id!=action_id||r.status.has_value())
            return fail(Result::unknown_receipt);
        r.status=status;r.call_returned=returned;r.receipt_flushed=flushed;r.durable_receipt=durable;
        if(!status||(*status&&(r.action!=Action::try_timing||!rejected_try(*status)))||!durable||returned<r.dispatched||flushed<returned||flushed>=until(r.action))
            return fail(Result::unknown_receipt);
        last_receipt=flushed;return true;
    }
    bool settle(const Pair&post,uint64_t op,uint64_t now){
        if(phase_!=Phase::pending||!used)return false;
        auto&r=journal[used-1];
        if(!r.status||!r.durable_receipt||!pair(post,op,now,bind.recovery_until))
            return fail(Result::invalid_proof);
        const auto&s=post.second.value;
        if(!same_target(initial,s))return fail(Result::wrong_state);
        switch(r.action){
        case Action::hdr_off:
            if(!profile(s,Profile::ordinary))return fail(Result::wrong_state);
            ordinary=s;phase_=Phase::ordinary;break;
        case Action::try_timing:
            if(*r.status){
                if(!rejected_try(*r.status)||!p6::exact_snapshot(ordinary,s))return fail(Result::wrong_state);
                phase_=Phase::ordinary_after;break; // no successful trial to revert
            }
            // Known successful same-owner Try can leave CURRENT unchanged,
            // or change only the opaque name/status. No other drift is owned.
            if(!trial_delta_only(ordinary,s))return fail(Result::wrong_state);
            tagged=s;phase_=tagged_delta_only(ordinary,s)?Phase::tagged:Phase::untagged_trial;break;
        case Action::revert_timing:
            if(!profile(s,Profile::ordinary)||!p6::exact_snapshot(ordinary,s))
                return fail(Result::wrong_state);
            phase_=Phase::ordinary_after;break;
        case Action::restore_hdr:
            if(!profile(s,Profile::original_hdr)||!p6::exact_snapshot(initial,s))
                return fail(Result::wrong_state);
            phase_=Phase::restored;break;
        }
        r.observation_sealed=true;return true;
    }
};
}
