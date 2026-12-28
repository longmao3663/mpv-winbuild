// SPDX-License-Identifier: GPL-2.0-or-later
// Joins the actual V8 P3 evidence gate and P4 recovery engine in one synthetic
// transaction. This has no hardware/IPC backend, does not emit frames, and
// deliberately cannot assert physical picture recovery from a mock input.
#pragma once
#include "tvled-p61-session.h"

namespace tvled_v8::bridge {
using namespace recovery;
using namespace link;

// Compatibility entry point for historical P3/P4 fixtures only. New joined
// replays use P61Session with a dispatcher-owned MockModeLock.
class OfflineSession {
public:
    OfflineSession()=default;
    OfflineSession(const OfflineSession&)=delete;
    OfflineSession& operator=(const OfflineSession&)=delete;

    static constexpr bool physical_output_enabled=false;
    // The baseline is the original desktop, captured before P3 prepared its
    // ordinary SDR carrier. A valid P3 permit does not by itself prove that an
    // original desktop snapshot or recovery owner are known.
    bool admit(const HdmiLinkState& desktop,const HdmiLinkState& prepared,
               const HdmiLinkState& first,const HdmiLinkState& second,
               const FirstFrameProof& p,uint64_t sentinel,uint64_t lease_id,
               uint64_t restore_deadline) {
        if(state_!=State::idle)return false;
        if(!evaluate_first_frame(prepared,first,second,p).mock_admissible() ||
           !same_endpoint(desktop,prepared) || desktop.end_ms>prepared.begin_ms ||
           !sentinel || sentinel==p.grant.owner || sentinel==p.grant.renderer ||
           !lease_id || restore_deadline<=p.now_ms) {
            reject(Reason::bad_baseline);return false;
        }
        // Register the original desktop at its capture timestamp, before
        // display preparation. Rehearsal emits a synthetic STOP intent from
        // begin; that intent is delivered only at request_stop below.
        auto d=recovery_.begin(desktop,Tx{p.grant.transaction,p.grant.owner,sentinel,
                                          lease_id,restore_deadline},desktop.end_ms);
        if(d.phase!=Phase::stop || d.intent!=Intent::quiesce_renderer) {
            reject(d.reason);return false;
        }
        grant_=p.grant;lease_=p.trial;desktop_=desktop;last_sample_=second.end_ms;
        lease_id_=lease_id;state_=State::admitted;return true;
    }

    // Stop may be requested only once. No recovery observation can advance
    // until that STOP exists and an authenticated independent stopped-renderer
    // receipt has been passed to step.
    Decision request_stop() {
        if(state_==State::terminal || state_==State::rejected)return terminal_;
        if(state_!=State::admitted)
            return reject(Reason::stopped_unproven);
        state_=State::stopping;
        return {Phase::stop,Intent::quiesce_renderer,Reason::none};
    }
    Decision step(const HdmiLinkState& sample,const EvidenceBinding& binding,Proof p) {
        if(state_==State::terminal || state_==State::rejected)
            return terminal_;
        if(state_!=State::stopping)
            return reject(Reason::stopped_unproven);
        if(!bound_to(binding,grant_) || binding.observed_ms!=sample.end_ms ||
           p.nonce!=grant_.transaction)return reject(Reason::wrong_session);
        if(!same_endpoint(desktop_,sample))return reject(Reason::target_changed);
        if(!sample.end_ms || sample.begin_ms<last_sample_ || sample.end_ms<=last_sample_ ||
           sample.end_ms<sample.begin_ms)return reject(Reason::replayed_sample);
        last_sample_=sample.end_ms;
        if(!p.authenticated || !p.renderer_stopped || !p.independent)
            return reject(Reason::stopped_unproven);
        if(p.owned_lease!=lease_id_)return reject(Reason::bad_lease);
        // The admitted synthetic P3 transaction is the sole source of its SET7
        // intent. A user of the bridge cannot gain authority by passing a bool.
        p.set7_intent=true;
        // Mock assertions of visible picture must never become live recovery
        // verification. A synthetic no-signal fault can still exercise P4.
        if(p.physical==Picture::visible)p.physical=Picture::unknown;
        const auto l=classify_link(sample);
        if(l==LinkClass::ordinary0) {
            // An ordinary tag read is not proof that our active lease has
            // been revoked: require the joined P4 revoke intent first.
            if(lease_.stage()==MockTimingLease::Stage::tag_seen)
                return reject(Reason::bad_lease);
            if(lease_.stage()==MockTimingLease::Stage::revoking &&
               !lease_.observe_reverted(sample,grant_))
                return reject(Reason::bad_lease);
        }
        auto d=recovery_.step(sample,p);
        if(d.intent==Intent::revoke_owned_timing &&
           !lease_.request_mock_revoke(sample,grant_,p.renderer_stopped&&p.independent))
            return reject(Reason::bad_lease);
        if((d.intent==Intent::release_carrier || d.intent==Intent::restore_color ||
            d.intent==Intent::restore_original_advanced || d.phase==Phase::verify ||
            d.phase==Phase::observe || d.phase==Phase::software_observed) &&
           lease_.stage()!=MockTimingLease::Stage::released)
            return reject(Reason::bad_lease);
        if(d.phase==Phase::manual || d.phase==Phase::physical_failed ||
           d.phase==Phase::software_observed || d.phase==Phase::physical_confirmed) {
            state_=State::terminal;terminal_=d;
        }
        return d;
    }
    unsigned checkpoints()const{return recovery_.checkpoints();}
private:
    enum class State { idle,admitted,stopping,terminal,rejected };
    State state_=State::idle;
    Rehearsal recovery_{};
    MockTimingLease lease_{};
    HdmiLinkState desktop_{};
    EvidenceBinding grant_{};
    uint64_t lease_id_{},last_sample_{};
    Decision terminal_{Phase::idle,Intent::none,Reason::none};
    Decision reject(Reason reason) {
        // Never rearm a failed session, never attempt live cleanup.
        state_=State::rejected;lease_.abandon();
        terminal_={Phase::manual,Intent::none,reason};return terminal_;
    }
};
} // namespace tvled_v8::bridge
