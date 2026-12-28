// Platform-neutral: this API only evaluates evidence. No mode setting, PLAY, or OS resources.
#pragma once
#include "tvled-timing-contract.h"
#include <cstdint>
#include <limits>

namespace tvled_v8::link {
enum class LinkClass { unknown, residual7, tagged7, ordinary0, tagged0, hdr2, disagreement };
inline LinkClass classify_link(const HdmiLinkState& s) {
    if (!s.hdr.known()) return LinkClass::unknown; // Even if raw payload defaulted to 0.
    const auto mode=s.hdr.value->mode;
    const auto t=classify_timing(s);
    if (t==TimingClass::unknown || t==TimingClass::other) return LinkClass::unknown;
    if (mode==7) return t==TimingClass::tagged ? LinkClass::tagged7 : LinkClass::residual7;
    if (mode==0) return t==TimingClass::ordinary ? LinkClass::ordinary0 : LinkClass::tagged0;
    if (mode==2 && t==TimingClass::ordinary) return LinkClass::hdr2;
    return LinkClass::disagreement;
}
enum Deny : uint32_t {
    bad_target=1u, bad_baseline=2u, bad_timing=4u, bad_hdr=8u, bad_color=16u,
    bad_os=32u, bad_output=64u, bad_vrr=128u, bad_avi=256u, bad_epoch=512u,
    bad_owner=1024u, bad_ready=2048u, bad_frame=4096u, bad_stop=8192u,
    bad_age=16384u, bad_sample=32768u, bad_binding=65536u
};
// The producer must re-attest the transaction identities, handles and source-frame association.
// Historical/foreign logs MUST NOT populate these fields from inference.
struct EvidenceBinding {
    uint64_t transaction=0, generation=0, owner=0, renderer=0;
    uint64_t observed_ms=0; // monotonic in one boot
    int cc=-1;
};
// Describes a SIMULATED trial resource, never calls a SET. A tag observed on
// an already-tagged or foreign target gives no ownership and no right to revert.
class MockTimingLease {
public:
    enum class Stage { empty, planned, tag_seen, revoking, released, blocked };
    Stage stage() const {return phase_;}
    bool plan(const HdmiLinkState& ordinary,const EvidenceBinding& key,bool qualified) {
        if(phase_!=Stage::empty || !qualified || !key.transaction || !key.owner || !key.renderer ||
           key.owner==key.renderer || (key.cc!=0 && key.cc!=8) || !key.observed_ms || !ordinary.begin_ms || ordinary.end_ms<ordinary.begin_ms ||
           key.observed_ms<ordinary.end_ms || key.observed_ms-ordinary.end_ms>1500 || !same_endpoint(ordinary,ordinary) ||
           classify_link(ordinary)!=LinkClass::ordinary0 || !os_signal_matches(ordinary)) return false;
        target_=ordinary; key_=key; phase_=Stage::planned; return true;
    }
    bool observe_trial(const HdmiLinkState& now,const EvidenceBinding& key) {
        if (phase_!=Stage::planned || !matches(now,key) || now.begin_ms<key_.observed_ms ||
            now.end_ms<now.begin_ms || now.end_ms-key_.observed_ms>1500 || !os_signal_matches(now) ||
            classify_timing(now)!=TimingClass::tagged) return false;
        phase_=Stage::tag_seen; last_seen_=now.end_ms; return true;
    }
    bool same_baseline(const HdmiLinkState& s,const EvidenceBinding& k) const {
        return phase_!=Stage::empty && phase_!=Stage::blocked && matches(s,k) &&
            s.begin_ms==target_.begin_ms && s.end_ms==target_.end_ms;
    }
    bool permits_mock_play(const HdmiLinkState& now,const EvidenceBinding& key) const {
        return phase_==Stage::tag_seen && now.end_ms>=last_seen_ && matches(now,key);
    }
    bool request_mock_revoke(const HdmiLinkState& now,const EvidenceBinding& key,bool quiesced) {
        if(phase_!=Stage::tag_seen || now.begin_ms<last_seen_ || now.end_ms<now.begin_ms || !matches(now,key) || !quiesced || !now.hdr.known() ||
           now.hdr.value->mode!=0 || !now.color.known() || now.color.value->colorimetry!=0 ||
           !now.avi.known() || now.avi.value->extended_colorimetry!=0 || !os_signal_matches(now) || classify_timing(now)!=TimingClass::tagged) return false;
        phase_=Stage::revoking; last_seen_=now.end_ms; return true;
    }
    bool observe_reverted(const HdmiLinkState& now,const EvidenceBinding& key) {
        if(phase_!=Stage::revoking || now.begin_ms<last_seen_ || now.end_ms<now.begin_ms || !matches(now,key) || !os_signal_matches(now) ||
           classify_link(now)!=LinkClass::ordinary0) return false;
        phase_=Stage::released; return true;
    }
    void abandon(){phase_=Stage::blocked;} // owner lost; do not clean unknown resources
private:
    bool matches(const HdmiLinkState& s,const EvidenceBinding& k) const {
        return same_endpoint(target_,s) && k.transaction==key_.transaction &&
            k.generation==key_.generation && k.owner==key_.owner && k.renderer==key_.renderer &&
            k.cc==key_.cc && k.observed_ms==key_.observed_ms;
    }
    Stage phase_=Stage::empty;
    uint64_t last_seen_=0;
    HdmiLinkState target_{};
    EvidenceBinding key_{};
};
struct FirstFrameEvidence {
    EvidenceBinding grant{}, first{}, second{};
    uint64_t now_ms=0, lease_expires_ms=0;
    bool reference_target_qualified=false;
    bool guardian_alive=false, owner_alive=false, ready_authenticated=false;
    bool same_adapter_fse=false, exact_coverage=false, clean_carrier=false;
    bool locked_stop_clear=false, same_frame_rpu=false, el_pair_confirmed=false;
    bool bl_present=false, el_present=false, gpu_ready=false;
    // Require identified frame times in one normalized timebase/epoch; zero is a valid PTS.
    bool pts_known=false;
    int64_t bl_pts=0,el_pts=0,rpu_pts=0;
};
struct FirstFrameProof : FirstFrameEvidence {
    MockTimingLease trial{};
    bool timing_lease_owned=false;
};
struct FirstFrameDecision {
    uint32_t reasons=0;
    bool mock_admissible() const {return reasons==0;}
    static constexpr bool physical_output_enabled=false;
};
inline bool bound_to(const EvidenceBinding& s,const EvidenceBinding& g) {
    return s.transaction==g.transaction && s.generation==g.generation && s.owner==g.owner &&
        s.renderer==g.renderer && s.cc==g.cc;
}
// READY gate for this narrow, documented experiment. AVI is telemetry for RGB carrier only,
// never a Dolby VSIF substitute. Do NOT use this function as a live hardware permission.
inline uint32_t sample_reasons(const HdmiLinkState& s,int locked_cc) {
    uint32_t r=0;
    if(classify_timing(s)!=TimingClass::tagged || !os_signal_matches(s) ||
        (s.timing.known() && (s.timing.value->flags!=0 || s.timing.value->logical_rr!=24 ||
         s.timing.value->aspect!=0x100009u || s.timing.value->repetition!=1))) r|=bad_timing;
    if (!s.hdr.known() || s.hdr.value->mode!=7 || s.hdr.value->format!=0 ||
        s.hdr.value->range!=0 || s.hdr.value->bpc!=2) r|=bad_hdr;
    if ((locked_cc!=0 && locked_cc!=8) || !s.color.known() || s.color.value->format!=0 ||
        s.color.value->range!=0 || s.color.value->bpc!=2 || int(s.color.value->colorimetry)!=locked_cc) r|=bad_color;
    if (!s.windows.known() || s.windows.value->limited_by_policy || s.windows.value->hdr_user || s.windows.value->wcg_user ||
        s.windows.value->active_mode!=0 || s.windows.value->encoding!=0 || s.windows.value->bpc!=8) r|=bad_os;
    if (!s.output.known() || *s.output.value!=0) r|=bad_output;
    if (!s.vrr.known() || s.vrr.value->enabled || s.vrr.value->in_mode || s.vrr.value->requested) r|=bad_vrr;
    const auto ext=locked_cc==8 ? 6u : 0u;
    if (!s.avi.known() || s.avi.value->vic!=0 || s.avi.value->space!=0 || s.avi.value->rgb_range!=2 || s.avi.value->pixel_repeat!=0 ||
        s.avi.value->colorimetry!=3 || s.avi.value->extended_colorimetry!=ext) r|=bad_avi;
    return r;
}
inline FirstFrameDecision evaluate_frame_evidence(const HdmiLinkState& baseline,const HdmiLinkState& a,
                                              const HdmiLinkState& b,const FirstFrameEvidence& p) {
    FirstFrameDecision d;
    if (!p.reference_target_qualified || !same_endpoint(baseline,a) || !same_endpoint(a,b)) d.reasons|=bad_target;
    // Baseline is the verified pre-tag carrier preparation (ordinary SDR), not the desktop HDR snapshot.
    if (classify_link(baseline)!=LinkClass::ordinary0 || !os_signal_matches(baseline) ||
        !baseline.windows.known() || baseline.windows.value->active_mode!=0 || baseline.windows.value->limited_by_policy ||
        !baseline.color.known() || baseline.color.value->format!=0 || baseline.color.value->range!=0 ||
        baseline.color.value->bpc!=2 || baseline.color.value->colorimetry!=0 ||
        baseline.hdr.value->format!=0 || baseline.hdr.value->range!=0 || baseline.hdr.value->bpc!=2 ||
        baseline.windows.value->encoding!=0 || baseline.windows.value->bpc!=8 ||
        baseline.windows.value->hdr_user || baseline.windows.value->wcg_user ||
        !baseline.output.known() || *baseline.output.value!=0) d.reasons|=bad_baseline;
    d.reasons|=sample_reasons(a,p.grant.cc) | sample_reasons(b,p.grant.cc);
    if (!p.grant.transaction) d.reasons|=bad_epoch;
    if (!p.grant.owner || !p.grant.renderer || p.grant.owner==p.grant.renderer || !p.owner_alive ||
        !p.guardian_alive) d.reasons|=bad_owner;
    if (!bound_to(p.first,p.grant) || !bound_to(p.second,p.grant)) d.reasons|=bad_binding;
    if (!p.ready_authenticated || !p.same_adapter_fse || !p.exact_coverage || !p.clean_carrier) d.reasons|=bad_ready;
    if (!p.bl_present || !p.el_present || !p.el_pair_confirmed || !p.same_frame_rpu || !p.gpu_ready ||
        !p.pts_known || p.bl_pts!=p.el_pts || p.bl_pts!=p.rpu_pts) d.reasons|=bad_frame;
    if (!p.locked_stop_clear) d.reasons|=bad_stop;
    if (!a.begin_ms || !b.begin_ms || a.end_ms<a.begin_ms || b.end_ms<b.begin_ms ||
        a.begin_ms<p.grant.observed_ms || b.begin_ms<a.end_ms ||
        p.first.observed_ms!=a.end_ms || p.second.observed_ms!=b.end_ms ||
        !p.first.observed_ms || p.first.observed_ms<p.grant.observed_ms || p.second.observed_ms<p.first.observed_ms ||
        p.second.observed_ms-p.first.observed_ms<100) d.reasons|=bad_sample;
    if (!p.grant.observed_ms || p.now_ms<p.second.observed_ms || p.now_ms<p.grant.observed_ms ||
        p.now_ms-p.grant.observed_ms>1500 || p.now_ms-p.second.observed_ms>250 ||
        p.now_ms>=p.lease_expires_ms) d.reasons|=bad_age;
    return d;
}
// Legacy P3 adapter. P6.1 checks the live transaction directly instead.
inline FirstFrameDecision evaluate_first_frame(const HdmiLinkState& baseline,const HdmiLinkState& a,
                                               const HdmiLinkState& b,const FirstFrameProof& p) {
    auto d=evaluate_frame_evidence(baseline,a,b,p);
    if(!p.trial.same_baseline(baseline,p.grant))d.reasons|=bad_baseline;
    if(!p.timing_lease_owned||!p.trial.permits_mock_play(a,p.grant)||!p.trial.permits_mock_play(b,p.grant))d.reasons|=bad_owner;
    return d;
}
} // namespace tvled_v8::link
