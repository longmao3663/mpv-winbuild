// SPDX-License-Identifier: GPL-2.0-or-later
// V8 P6: software-only trial-timing ownership rehearsal. A Decision is a
// synthetic intent, NOT an instruction for a driver or display setter.
// No hardware APIs, no handles, no physical-output or PLAY authority.
#pragma once
#include "tvled-recovery-contract.h"
#include <array>
#include <tuple>
#include <optional>
#include <cstdint>
#include <cstddef>
#include <utility>
#include <mutex>

namespace tvled_v8::bridge { class P61Session; }
namespace tvled_v8::p6 {
using link::LinkClass;
using link::classify_link;
using link::same_endpoint;

enum class Phase { idle, ready, trial_ack, trial_reads, owned, revoke_ack,
    revoke_reads, timing_released, observe_restore, software_observed, manual };
enum class Intent { none, mock_apply_trial, mock_revoke_trial };
enum class Ownership { none, possible, verified_owned, revoke_pending, released, uncertain };
enum class Reason { none, invalid_key, lock_busy, unknown_snapshot, inconsistent_snapshot,
    stale_get, foreign_receipt, target_changed, owner_lost, stop_unproven,
    deadline, invalid_recipe, duplicate_request, conflicting_request,
    apply_uncertain, unexpected_phase, manual_change, picture_lost, delayed_failure, late_monitor };
enum class Picture { unknown, simulated_visible, simulated_no_signal };

struct Actor {
    uint64_t pid{},birth{}; // process birth token, not just PID.
    bool valid() const {return pid && birth;}
    bool operator==(const Actor &o) const {return pid==o.pid && birth==o.birth;}
    bool operator!=(const Actor &o) const {return !(*this==o);}
};
struct Key {
    uint64_t transaction{},generation{},lease{},start_ms{},deadline_ms{};
    Actor owner{},observer{},sentinel{},renderer{};
    bool operator==(const Key&o)const {
        return std::tie(transaction,generation,lease,start_ms,deadline_ms,owner,observer,sentinel,renderer)
            ==std::tie(o.transaction,o.generation,o.lease,o.start_ms,o.deadline_ms,o.owner,o.observer,o.sentinel,o.renderer);
    }
    bool operator!=(const Key&o)const{return !(*this==o);}
};
inline bool valid_key(const Key&k) {
    if(!k.transaction||!k.generation||!k.lease||!k.start_ms||
       k.deadline_ms<=k.start_ms||k.deadline_ms-k.start_ms>15000)return false;
    const std::array<Actor,4>a{{k.owner,k.observer,k.sentinel,k.renderer}};
    for(size_t i=0;i<a.size();++i) {
        if(!a[i].valid())return false;
        for(size_t j=0;j<i;++j)if(a[i].pid==a[j].pid)return false;
    }
    return true;
}
// One dispatcher-owned mock arbiter per target scope. A claimed lock is
// sealed for its lifetime, even after a successful mock release. It is not an
// OS/display lock and makes no claim about other processes.
class MockModeLock {
public:
    bool claim(const Key&k,const LinkIdentity&t) {
        std::lock_guard<std::mutex> g(mutex_);
        if(key_)return false;
        key_=k;target_=t;return true;
    }
    bool holds(const Key&k,const LinkIdentity&t)const {
        std::lock_guard<std::mutex> g(mutex_);
        return key_&&target_&&*key_==k&&*target_==t;
    }
private:
    mutable std::mutex mutex_;
    std::optional<Key>key_;
    std::optional<LinkIdentity>target_;
};
struct OwnerRequest {
    Key key{};Actor caller{};uint64_t op_id{};
    bool authenticated{},owner_alive{},sentinel_alive{};
};
struct Observation {
    Key key{}; Actor reader{};
    uint64_t sequence{}, receipt_ms{}, stop_generation{};
    bool authenticated{},independent{},owner_alive{},sentinel_alive{},renderer_quiesced{};
    Picture picture=Picture::unknown;
    HdmiLinkState value{};
};
struct Pair { Observation first{},second{}; };
struct ApplyReceipt {
    Key key{};Actor writer{};
    Intent operation=Intent::none;
    uint64_t op_id{},begin_ms{},end_ms{};
    bool authenticated{},driver_called{},owner_alive{},sentinel_alive{};
    std::optional<int> status;
    bool operator==(const ApplyReceipt&o)const {
        return std::tie(key,writer,operation,op_id,begin_ms,end_ms,authenticated,driver_called,owner_alive,sentinel_alive,status)
            ==std::tie(o.key,o.writer,o.operation,o.op_id,o.begin_ms,o.end_ms,o.authenticated,o.driver_called,o.owner_alive,o.sentinel_alive,o.status);
    }
};
struct Recipe {
    // Explicit SYNTHETIC profile ID. Never inferred from a raw status bit.
    // ID 1 is a mock reference signature only, not a supported driver mode.
    uint64_t model_id{};
    HdmiLinkState expected_tagged_neutral{};
};
struct Decision {
    Phase phase=Phase::idle;Intent intent=Intent::none;Reason reason=Reason::none;
    Ownership ownership=Ownership::none;uint64_t op_id{};
    static constexpr bool physical_output_enabled=false;
};

inline const char* phase_name(Phase p) {
    switch(p){case Phase::idle:return "idle";case Phase::ready:return "ready";
    case Phase::trial_ack:return "trial-ack";case Phase::trial_reads:return "trial-reads";
    case Phase::owned:return "mock-owned";case Phase::revoke_ack:return "revoke-ack";
    case Phase::revoke_reads:return "revoke-reads";case Phase::timing_released:return "mock-timing-released";
    case Phase::observe_restore:return "observe-restore";case Phase::software_observed:return "software-observed";
    case Phase::manual:return "manual";}return "invalid";
}
inline const char* intent_name(Intent i) {
    switch(i){case Intent::none:return "none";case Intent::mock_apply_trial:return "mock-apply-trial";
    case Intent::mock_revoke_trial:return "mock-revoke-trial";}return "invalid";
}
inline const char* ownership_name(Ownership o) {
    switch(o){case Ownership::none:return "none";case Ownership::possible:return "possible";
    case Ownership::verified_owned:return "mock-owned";case Ownership::revoke_pending:return "revoke-pending";
    case Ownership::released:return "mock-released";case Ownership::uncertain:return "uncertain";}return "invalid";
}
inline const char* reason_name(Reason r) {
    switch(r){case Reason::none:return "none";case Reason::invalid_key:return "invalid-key";
    case Reason::lock_busy:return "lock-busy";
    case Reason::unknown_snapshot:return "unknown-snapshot";case Reason::inconsistent_snapshot:return "inconsistent-snapshot";
    case Reason::stale_get:return "stale-get";case Reason::foreign_receipt:return "foreign-receipt";
    case Reason::target_changed:return "target-changed";case Reason::owner_lost:return "owner-lost";
    case Reason::stop_unproven:return "stop-unproven";case Reason::deadline:return "deadline";
    case Reason::invalid_recipe:return "invalid-recipe";case Reason::duplicate_request:return "duplicate-request";
    case Reason::conflicting_request:return "conflicting-request";case Reason::apply_uncertain:return "apply-uncertain";
    case Reason::unexpected_phase:return "unexpected-phase";case Reason::manual_change:return "manual-change";
    case Reason::picture_lost:return "picture-lost";
    case Reason::delayed_failure:return "delayed-failure";case Reason::late_monitor:return "late-monitor";}return "invalid";
}

inline bool complete(const HdmiLinkState&s) {
    return s.begin_ms&&s.end_ms>=s.begin_ms&&s.stable_target&&s.identity.known()&&
        s.os_timing.known()&&s.windows.known()&&s.hdr.known()&&s.output.known()&&
        s.color.known()&&s.timing.known()&&s.vrr.known()&&s.avi.known()&&
        same_endpoint(s,s)&&link::os_signal_matches(s)&&
        s.windows.value->bpc>0&&!s.windows.value->limited_by_policy;
}
inline auto timing_fields(const LinkTiming&t) {
    return std::tie(t.width,t.height,t.total_width,t.total_height,t.hborder,t.vborder,t.hfront,t.vfront,
        t.hsync,t.vsync,t.hpol,t.vpol,t.interlaced,t.pclk_10khz,t.rr_millihz,t.status_bits,
        t.flags,t.logical_rr,t.aspect,t.repetition,t.name);
}
inline auto windows_fields(const WindowsLink&w) {
    return std::tie(w.hdr_user,w.wcg_user,w.hdr_supported,w.wcg_supported,w.limited_by_policy,
        w.active_mode,w.encoding,w.bpc);
}
inline auto hdr_fields(const HdrRead&h){return std::tie(h.mode,h.format,h.range,h.bpc);}
inline auto color_fields(const ColorRead&c){return std::tie(c.format,c.range,c.colorimetry,c.bpc,c.policy,c.depth);}
inline auto vrr_fields(const VrrRead&v){return std::tie(v.enabled,v.in_mode,v.possible,v.requested,v.indicator);}
inline auto avi_fields(const AviRead&a){return std::tie(a.vic,a.space,a.colorimetry,a.extended_colorimetry,
    a.rgb_range,a.ycc_range,a.pixel_repeat,a.it_content,a.content_type);}
inline bool exact_snapshot(const HdmiLinkState&a,const HdmiLinkState&b) {
    return complete(a)&&complete(b)&&same_endpoint(a,b)&&*a.os_timing.value==*b.os_timing.value&&
        timing_fields(*a.timing.value)==timing_fields(*b.timing.value)&&
        windows_fields(*a.windows.value)==windows_fields(*b.windows.value)&&
        hdr_fields(*a.hdr.value)==hdr_fields(*b.hdr.value)&&
        color_fields(*a.color.value)==color_fields(*b.color.value)&&*a.output.value==*b.output.value&&
        vrr_fields(*a.vrr.value)==vrr_fields(*b.vrr.value)&&avi_fields(*a.avi.value)==avi_fields(*b.avi.value);
}
inline bool neutral_carrier(const HdmiLinkState&s) {
    if(!complete(s))return false;
    const auto&w=*s.windows.value;const auto&c=*s.color.value;const auto&h=*s.hdr.value;const auto&v=*s.vrr.value;
    return !w.hdr_user&&!w.wcg_user&&w.active_mode==0&&w.encoding==0&&w.bpc==8&&
        *s.output.value==0&&c.format==0&&c.range==0&&c.bpc==2&&c.colorimetry==0&&
        h.mode==0&&h.format==c.format&&h.range==c.range&&h.bpc==c.bpc&&
        !v.enabled&&!v.in_mode&&!v.requested&&!s.avi.value->pixel_repeat;
}
inline bool model1_fields(const HdmiLinkState&s,bool trial) {
    if(!complete(s))return false;
    const auto&t=*s.timing.value;const auto&a=*s.avi.value;
    // The synthetic profile has a predeclared complete signature. Unobserved
    // undocumented flags or caller-invented VIC/AVI changes are NOT admitted.
    return t.flags==0&&t.logical_rr==24&&t.aspect==0x100009u&&t.repetition==1&&
        t.name==(trial?"synthetic-trial-timing":"fixture-ordinary")&&
        a.vic==0&&a.space==0&&a.colorimetry==3&&a.extended_colorimetry==0&&
        a.rgb_range==2&&a.ycc_range==0&&a.pixel_repeat==0&&a.it_content==0&&a.content_type==0;
}
inline bool valid_recipe(const HdmiLinkState&prepared,const Recipe&r) {
    const auto&trial=r.expected_tagged_neutral;
    if(r.model_id!=1||!neutral_carrier(prepared)||!neutral_carrier(trial)||
       !model1_fields(prepared,false)||!model1_fields(trial,true)||
       classify_link(prepared)!=LinkClass::ordinary0||classify_link(trial)!=LinkClass::tagged0)
        return false;
    // Only a predeclared synthetic timing tag/name delta is admitted in
    // model 1. All other fields including AVI, path, actual OS signal and
    // color remain exact. No claim about undocumented driver operations.
    auto transformed=prepared;
    transformed.timing.value->status_bits=trial.timing.value->status_bits;
    transformed.timing.value->name=trial.timing.value->name;
    return exact_snapshot(transformed,trial)&&!exact_snapshot(prepared,trial);
}
class P6TimingTransaction {
    friend class tvled_v8::bridge::P61Session;
public:
    explicit P6TimingTransaction(MockModeLock&lock):mode_lock_(lock){}
    P6TimingTransaction(const P6TimingTransaction&)=delete;
    P6TimingTransaction&operator=(const P6TimingTransaction&)=delete;
    static constexpr bool physical_output_enabled=false;
    Phase phase()const{return phase_;}
    Ownership ownership()const{return own_;}
    unsigned checkpoints()const{return checkpoint_;}
    Decision status()const{return result();}
    Decision open(const Key&k,const Pair&original,const Pair&prepared,const Recipe&recipe,uint64_t now) {
        if(phase_!=Phase::idle)return result();
        if(!valid_key(k)||now>=k.deadline_ms)return fail(Reason::invalid_key);
        key_=k;
        // Earlier original snapshot is allowed to precede carrier preparation,
        // but both are complete independently observed paired receipts.
        if(auto r=check_pair(original,original.first.value,now,key_.start_ms,6000,false,true);r!=Reason::none)
            return fail(r);
        const auto&o=original.second.value;
        if(!recovery::ref_sdr(o)&&!recovery::hdr_baseline(o))return fail(Reason::unknown_snapshot);
        accept_pair(original);
        if(auto r=check_pair(prepared,prepared.first.value,now,original.second.receipt_ms,250,true,true);r!=Reason::none)
            return fail(r);
        if(!same_endpoint(o,prepared.second.value))return fail(Reason::target_changed);
        if(!valid_recipe(prepared.second.value,recipe))return fail(Reason::invalid_recipe);
        if(!mode_lock_.claim(key_,*prepared.second.value.identity.value))
            return fail(Reason::lock_busy);
        original_=o;prepared_=prepared.second.value;trial_=recipe.expected_tagged_neutral;
        accept_pair(prepared);phase_=Phase::ready;
        return result();
    }
    Decision request_trial(const OwnerRequest&r,uint64_t now) {
        if(terminal())return result();
        if(auto why=validate_request(r);why!=Reason::none)return fail(why);
        if(now>=key_.deadline_ms)return fail(Reason::deadline);
        const uint64_t op_id=r.op_id;
        if(phase_!=Phase::ready) {
            if(op_id&&op_id==trial_op_)return duplicate();
            return fail(Reason::conflicting_request);
        }
        if(!op_id||now<last_end_||now-last_end_>250)return fail(Reason::stale_get);
        trial_op_=op_id;issued_at_=now;phase_=Phase::trial_ack;own_=Ownership::possible;
        return result(Intent::mock_apply_trial,op_id);
    }
    Decision acknowledge(const ApplyReceipt& a,uint64_t now) {
        if(terminal())return result();
        if(now>=key_.deadline_ms)return fail(Reason::deadline);
        if(ack_&&*ack_==a)return duplicate();
        const bool trial=phase_==Phase::trial_ack;
        if(!trial&&phase_!=Phase::revoke_ack)return fail(Reason::unexpected_phase);
        const Intent want=trial?Intent::mock_apply_trial:Intent::mock_revoke_trial;
        const uint64_t wanted=trial?trial_op_:revoke_op_;
        if(a.key!=key_||a.writer!=key_.owner||!a.authenticated||a.operation!=want||a.op_id!=wanted)
            return fail(Reason::foreign_receipt);
        if(!a.owner_alive||!a.sentinel_alive)return fail(Reason::owner_lost);
        if(a.begin_ms<issued_at_||a.end_ms<a.begin_ms||a.end_ms>now||now-a.end_ms>250)
            return fail(Reason::apply_uncertain);
        // Even status failure or no status may mean SET actually changed the
        // driver. Never retry or revoke an unproved/foreign resource.
        if(!a.driver_called||!a.status||*a.status!=0)return fail(Reason::apply_uncertain);
        ack_=a;phase_=trial?Phase::trial_reads:Phase::revoke_reads;
        return result();
    }
    Decision observe_trial(const Pair&reads,uint64_t now) {
        if(terminal())return result();
        if(phase_!=Phase::trial_reads||!ack_)return fail(Reason::unexpected_phase);
        if(now>=key_.deadline_ms)return fail(Reason::deadline);
        if(auto r=check_pair(reads,trial_,now,ack_->end_ms,250,true,true);r!=Reason::none)
            return fail(r);
        accept_pair(reads);own_=Ownership::verified_owned;phase_=Phase::owned;
        return result();
    }
    // Optional passive check while the scoped carrier is still neutral.
    // A foreign/manual timing/path/color change forfeits mock ownership.
    // Actual non-neutral carrier transitions require a separate P3/P4 contract.
    Decision check_owned(const Observation&o,uint64_t now) {
        if(terminal())return result();
        if(phase_!=Phase::owned)return fail(Reason::unexpected_phase);
        if(now>=key_.deadline_ms)return fail(Reason::deadline);
        if(auto r=check_sample(o,trial_,now,last_seq_,last_end_,250,true,true);r!=Reason::none)
            return fail(r==Reason::inconsistent_snapshot?Reason::manual_change:r);
        accept(o);return result();
    }
    Decision request_revoke(const OwnerRequest&r,const Pair&stopped,uint64_t now) {
        if(terminal())return result();
        if(auto why=validate_request(r);why!=Reason::none)return fail(why);
        if(now>=key_.deadline_ms)return fail(Reason::deadline);
        const uint64_t op_id=r.op_id;
        if(phase_!=Phase::owned) {
            if(op_id&&op_id==revoke_op_)return duplicate();
            return fail(Reason::conflicting_request);
        }
        if(own_!=Ownership::verified_owned||!op_id||op_id==trial_op_)return fail(Reason::conflicting_request);
        // Independent STOP and already-neutral legacy HDR must be seen.
        // No attempt to revoke residual mode7 or an already foreign tag.
        if(auto why=check_pair(stopped,trial_,now,last_end_,250,true,true);why!=Reason::none)
            return fail(why==Reason::inconsistent_snapshot?Reason::manual_change:why);
        accept_pair(stopped);revoke_op_=op_id;issued_at_=now;
        phase_=Phase::revoke_ack;own_=Ownership::revoke_pending;
        return result(Intent::mock_revoke_trial,op_id);
    }
    Decision observe_revoked(const Pair&reads,uint64_t now) {
        if(terminal())return result();
        if(phase_!=Phase::revoke_reads||!ack_)return fail(Reason::unexpected_phase);
        if(now>=key_.deadline_ms)return fail(Reason::deadline);
        if(auto r=check_pair(reads,prepared_,now,ack_->end_ms,250,true,true);r!=Reason::none)
            return fail(r);
        accept_pair(reads);phase_=Phase::timing_released;own_=Ownership::released;
        return result();
    }
    // Restoration of original color/HDR is a separate software rehearsal.
    // This contract only reads the resulting exact full original snapshot.
    Decision observe_restored(const Pair&reads,uint64_t now) {
        if(terminal())return result();
        if(phase_!=Phase::timing_released||own_!=Ownership::released)return fail(Reason::unexpected_phase);
        if(now>=key_.deadline_ms)return fail(Reason::deadline);
        if(auto r=check_pair(reads,original_,now,last_end_,250,true,true);r!=Reason::none)
            return fail(r);
        accept_pair(reads);restored_at_=last_end_;phase_=Phase::observe_restore;
        return result();
    }
    Decision monitor(const Observation&o,uint64_t now) {
        if(terminal())return result();
        if(phase_!=Phase::observe_restore)return fail(Reason::unexpected_phase);
        if(auto r=check_sample(o,original_,now,last_seq_,last_end_,250,true,false);r!=Reason::none)
            return fail(r==Reason::inconsistent_snapshot?Reason::delayed_failure:r);
        if(o.picture==Picture::simulated_no_signal)return fail(Reason::delayed_failure);
        const auto elapsed=o.receipt_ms-restored_at_;
        constexpr std::array<uint64_t,5> schedule{{5000,30000,120000,300000,600000}};
        if(elapsed>schedule[checkpoint_]+2000)return fail(Reason::late_monitor);
        accept(o);
        if(elapsed>=schedule[checkpoint_]&&++checkpoint_==schedule.size())
            phase_=Phase::software_observed;
        // Even a fabricated visible picture cannot give physical evidence.
        return result();
    }
    Decision tick(uint64_t now) {
        if(terminal()||phase_==Phase::idle)return result();
        if(phase_!=Phase::observe_restore&&now>=key_.deadline_ms)return fail(Reason::deadline);
        if(phase_==Phase::observe_restore&&now>=restored_at_) {
            constexpr std::array<uint64_t,5> sch{{5000,30000,120000,300000,600000}};
            if(now-restored_at_>sch[checkpoint_]+2250)return fail(Reason::late_monitor);
        }
        return result();
    }
    Decision notify_owner_lost(const Key&k) {
        if(terminal())return result();
        return fail(k==key_?Reason::owner_lost:Reason::foreign_receipt);
    }
    Decision notify_manual_change(const Key&k) {
        if(terminal())return result();
        return fail(k==key_?Reason::manual_change:Reason::foreign_receipt);
    }
private:
    MockModeLock&mode_lock_;
    Key key_{};
    Phase phase_=Phase::idle;Ownership own_=Ownership::none;Reason why_=Reason::none;
    HdmiLinkState original_{},prepared_{},trial_{};
    uint64_t last_seq_{},last_end_{},issued_at_{},trial_op_{},revoke_op_{},restored_at_{};
    unsigned checkpoint_{};
    std::optional<ApplyReceipt>ack_;
    bool terminal()const{return phase_==Phase::manual||phase_==Phase::software_observed;}
    Decision result(Intent intent=Intent::none,uint64_t op=0)const{return {phase_,intent,why_,own_,op};}
    Decision duplicate()const{return {phase_,Intent::none,Reason::duplicate_request,own_,0};}
    Decision fail(Reason r) {
        // No cleanup commands for uncertain ownership; no retry or lease reuse.
        if(own_==Ownership::possible||own_==Ownership::verified_owned||own_==Ownership::revoke_pending)
            own_=Ownership::uncertain;
        phase_=Phase::manual;why_=r;return result();
    }
    Reason validate_request(const OwnerRequest&r)const {
        if(r.key!=key_||r.caller!=key_.owner||!r.authenticated)return Reason::foreign_receipt;
        if(!r.owner_alive||!r.sentinel_alive)return Reason::owner_lost;
        if(!prepared_.identity.known()||!mode_lock_.holds(key_,*prepared_.identity.value))return Reason::lock_busy;
        return r.op_id?Reason::none:Reason::conflicting_request;
    }
    Reason check_sample(const Observation&o,const HdmiLinkState&expected,uint64_t now,
                        uint64_t prior_seq,uint64_t earliest,uint64_t age,bool stop,bool owner_required)const {
        if(o.key!=key_||o.reader!=key_.observer||!o.authenticated||!o.independent)return Reason::foreign_receipt;
        if(!o.sentinel_alive||(owner_required&&!o.owner_alive))return Reason::owner_lost;
        if(o.picture==Picture::simulated_no_signal)return owner_required?Reason::picture_lost:Reason::delayed_failure;
        if(!complete(o.value))return Reason::unknown_snapshot;
        if(!same_endpoint(expected,o.value))return Reason::target_changed;
        if(!o.sequence||o.sequence<=prior_seq||o.value.begin_ms<earliest||
           o.receipt_ms!=o.value.end_ms||o.receipt_ms<=earliest||o.receipt_ms>now||now-o.receipt_ms>age)
            return Reason::stale_get;
        if(stop&&(!o.renderer_quiesced||o.stop_generation!=key_.generation))return Reason::stop_unproven;
        return exact_snapshot(expected,o.value)?Reason::none:Reason::inconsistent_snapshot;
    }
    Reason check_pair(const Pair&p,const HdmiLinkState&expected,uint64_t now,uint64_t earliest,
                      uint64_t age,bool stop,bool owner_required)const {
        if(auto r=check_sample(p.first,expected,now,last_seq_,earliest,age,stop,owner_required);r!=Reason::none)return r;
        if(auto r=check_sample(p.second,expected,now,p.first.sequence,p.first.receipt_ms,age,stop,owner_required);r!=Reason::none)return r;
        if(p.second.receipt_ms-p.first.receipt_ms<100)return Reason::stale_get;
        return Reason::none;
    }
    void accept(const Observation&o){last_seq_=o.sequence;last_end_=o.receipt_ms;}
    void accept_pair(const Pair&p){accept(p.second);}
};
} // namespace tvled_v8::p6

