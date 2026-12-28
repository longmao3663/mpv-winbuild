// SPDX-License-Identifier: GPL-2.0-or-later
// First physical P6 milestone is intentionally narrower than V8 HDR->SDR->HDR.
// The operator establishes an ordinary SDR carrier manually. We never issue an
// HDR/WCG/color/mode7 or compositor/renderer command in this transaction.
// A returned successful Trial creates a recovery obligation, not a tag pass.
#pragma once
#include "tvled-v8-p6-native-timing.h"
namespace tvled_v8::p6_trial {
using p6_native_timing::Actor;
using p6_native_timing::Binding;
using p6_native_timing::Pair;
using p6_native_timing::Profile;
using enum_dummy = unsigned;
enum class State { initial, baseline, intent, trial_returned, recovery_required,
                   trial_failed, revert_intent, revert_returned, observed_restored, manual };
enum class Outcome { none, denied, trial_failed, no_tag, tagged, ambiguous };
class Contract {
    Binding key;
    HdmiLinkState baseline_, post_;
    State state_=State::initial;
    Outcome outcome_=Outcome::none;
    uint64_t last_op{},last_seq{},last_end{},last_flush{},try_id{},revert_id{};
    bool stop_{},trial_ok_{};
    bool failure(){state_=State::manual;outcome_=Outcome::ambiguous;return false;}
    bool bound(const p6_native_timing::Sample&s,uint64_t op)const{
        return s.authenticated&&s.independent&&s.reader==key.observer&&s.op_id==op&&
            s.nonce_hi==key.nonce_hi&&s.nonce_lo==key.nonce_lo&&s.generation==key.generation;
    }
    bool pair(const Pair&p,uint64_t op,uint64_t now,uint64_t until){
        const auto&a=p.first.value;const auto&b=p.second.value;
        if(now>=until||op<=last_op||!bound(p.first,op)||!bound(p.second,op)||
           p.first.sequence!=last_seq+1||p.second.sequence!=last_seq+2||
           a.begin_ms<last_end||a.begin_ms<last_flush||a.end_ms<a.begin_ms||
           b.begin_ms<a.end_ms||b.begin_ms-a.end_ms<100||b.end_ms<b.begin_ms||
           b.end_ms>now||now-b.end_ms>250||!p6::exact_snapshot(a,b))return false;
        last_seq=p.second.sequence;last_end=b.end_ms;last_op=op;return true;
    }
    bool aligned(uint64_t observed,uint64_t flushed,uint64_t now,uint64_t allowed)const{
        return observed<=flushed&&flushed<=now&&now<allowed&&
               now>=last_end&&now-last_end<=250;
    }
public:
    explicit Contract(Binding b):key(b){}
    State state()const{return state_;}
    Outcome outcome()const{return outcome_;}
    bool recovery_required()const{return trial_ok_&&state_!=State::observed_restored;}
    const HdmiLinkState& baseline()const{return baseline_;}
    bool begin(const Pair&p,uint64_t op,uint64_t now){
        if(stop_||state_!=State::initial||!key.valid(p.first.value.begin_ms)||
           !pair(p,op,now,key.lease_until)||
           !p6_native_timing::profile(p.second.value,Profile::ordinary))return false;
        baseline_=p.second.value;state_=State::baseline;return true;
    }
    // Authenticated proof is consumed only once; dispatch follows immediately
    // in the same owner process. Journal append precedes this call.
    bool allow_trial(const Pair&p,uint64_t op,uint64_t observed,uint64_t flushed,
                     uint64_t now,const Actor&writer,bool owner_live,bool sentinel_live){
        if(state_!=State::baseline||stop_||!owner_live||!sentinel_live||
           !(writer==key.owner)||!pair(p,op,observed,key.lease_until)||
           !p6::exact_snapshot(baseline_,p.second.value)||
           !aligned(observed,flushed,now,key.lease_until))return false;
        try_id=op;last_flush=flushed;state_=State::intent;return true;
    }
    bool record_trial(uint64_t op,const Actor&writer,int result,uint64_t returned,
                      uint64_t flushed,bool journal_ok){
        if(state_!=State::intent||op!=try_id||!(writer==key.owner))return failure();
        // Even a late/failed journal must not erase a known same-owner
        // successful return. It does prevent claiming a sealed result.
        trial_ok_=result==0;
        if(!journal_ok||returned<last_flush||flushed<returned||flushed>=key.recovery_until){
            outcome_=Outcome::ambiguous;state_=State::manual;return false;
        }
        last_flush=flushed;state_=trial_ok_?State::trial_returned:State::trial_failed;
        outcome_=trial_ok_?Outcome::none:Outcome::trial_failed;return true;
    }
    bool observe_after_trial(const Pair&p,uint64_t op,uint64_t now){
        if(state_!=State::trial_returned&&state_!=State::trial_failed)return false;
        if(!pair(p,op,now,key.recovery_until)||
           !p6_native_timing::same_target(baseline_,p.second.value))return failure();
        post_=p.second.value;
        if(!trial_ok_){
            if(!p6::exact_snapshot(baseline_,post_))return failure();
            state_=State::observed_restored;return true; // trial was unsuccessful and no change is observed
        }
        if(!p6_native_timing::trial_delta_only(baseline_,post_))return failure();
        outcome_=p6_native_timing::tagged_delta_only(baseline_,post_)?
            Outcome::tagged:Outcome::no_tag;
        state_=State::recovery_required;return true;
    }
    bool stop(const Actor&sentinel,bool authentic,uint64_t now){
        if(!(sentinel==key.sentinel)||!authentic||now>=key.recovery_until)return false;
        stop_=true;return true;
    }
    bool allow_revert(const Pair&p,uint64_t op,uint64_t observed,uint64_t flushed,
                      uint64_t now,const Actor&writer,bool owner_live,bool sentinel_live){
        // We do not require a successful tag. If the successful Trial changed
        // no signature at all it still needs the documented same-owner Revert.
        if(state_!=State::recovery_required||!trial_ok_||!stop_||!owner_live||!sentinel_live||
           !(writer==key.owner)||!pair(p,op,observed,key.recovery_until)||
           !p6::exact_snapshot(post_,p.second.value)||
           !aligned(observed,flushed,now,key.recovery_until))return failure();
        revert_id=op;last_flush=flushed;state_=State::revert_intent;return true;
    }
    bool record_revert(uint64_t op,const Actor&writer,int result,uint64_t returned,
                       uint64_t flushed,bool journal_ok){
        if(state_!=State::revert_intent||op!=revert_id||!(writer==key.owner)||result||
           !journal_ok||returned<last_flush||flushed<returned||flushed>=key.recovery_until)return failure();
        last_flush=flushed;state_=State::revert_returned;return true;
    }
    bool restore_observed(const Pair&p,uint64_t op,uint64_t now){
        if(state_!=State::revert_returned||!pair(p,op,now,key.recovery_until)||
           !p6::exact_snapshot(baseline_,p.second.value))return failure();
        state_=State::observed_restored;return true;
    }
};
}