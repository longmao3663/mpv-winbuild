// SPDX-License-Identifier: GPL-2.0-or-later
// V7 recovery-only contract. No Windows, NVAPI, display writes or physical proof.
// Caller owns the authenticated stopped holder, atomic journal and original target.
#pragma once
#include "tvled-mode-contract.h"
namespace tvled_v7 {
using tvled_mode::Observation;
using tvled_mode::Ops;
using tvled_mode::PollResult;
constexpr uint32_t incomplete_observation = 1u << 20;
constexpr uint32_t observed_target_changed = 1u << 21;
constexpr uint32_t observed_timing_changed = 1u << 22;
constexpr uint64_t settle_ms=100, poll_limit_ms=2000, proof_age_ms=500;

inline bool complete_timing(const Observation& s){
    // Adapter LUID, NV display ID, single active path and full signal timing.
    // Source and target indices legitimately start at zero.
    return (s.adapter_hi||s.adapter_lo)&&s.nv_display&&s.path_count==1&&
        s.source_w&&s.source_h&&s.source_fmt&&
        s.signal_w==s.source_w&&s.signal_h==s.source_h&&
        s.total_w>=s.signal_w&&s.total_h>=s.signal_h&&s.pixel_rate&&
        s.refresh_num&&s.refresh_den&&s.hsync_num&&s.hsync_den&&
        s.vsync_num&&s.vsync_den&&s.rotation&&s.scaling&&s.scan&&s.signal_scan;
}
inline bool known_apis(const Observation& s){
    return s.captured&&s.identity_known&&s.dc==0&&s.adv==0&&s.nv_hdr==0&&s.nv_color==0;
}
inline bool same_target(const Observation& a,const Observation& b){
    return a.identity_known&&b.identity_known&&
        a.adapter_hi==b.adapter_hi&&a.adapter_lo==b.adapter_lo&&
        a.source_id==b.source_id&&a.target_id==b.target_id&&a.nv_display==b.nv_display;
}
inline bool same_rate(uint32_t a,uint32_t b,uint32_t c,uint32_t d){
    return a&&b&&c&&d&&uint64_t(a)*d==uint64_t(c)*b;
}
inline bool same_timing(const Observation& a,const Observation& b){
    return complete_timing(a)&&complete_timing(b)&&
        a.source_w==b.source_w&&a.source_h==b.source_h&&a.source_fmt==b.source_fmt&&
        a.source_x==b.source_x&&a.source_y==b.source_y&&
        a.signal_w==b.signal_w&&a.signal_h==b.signal_h&&
        a.total_w==b.total_w&&a.total_h==b.total_h&&a.pixel_rate==b.pixel_rate&&
        same_rate(a.refresh_num,a.refresh_den,b.refresh_num,b.refresh_den)&&
        same_rate(a.hsync_num,a.hsync_den,b.hsync_num,b.hsync_den)&&
        same_rate(a.vsync_num,a.vsync_den,b.vsync_num,b.vsync_den)&&
        a.rotation==b.rotation&&a.scaling==b.scaling&&a.scan==b.scan&&a.signal_scan==b.signal_scan;
}
inline uint32_t sdr_mask(const Observation& s){
    return tvled_mode::evaluate(s,0)|(complete_timing(s)?0u:incomplete_observation);
}
inline bool neutral_sdr(const Observation& s){return sdr_mask(s)==0;}
inline bool is_exit_sdr(const Observation& s){return neutral_sdr(s);}
inline bool competing_change(const Observation& s){
    // Failed reads may settle; positive evidence of changed identity, timing,
    // external HDR or WCG must not authorize any subsequent mutation.
    return (s.identity_known&&(!s.identity_match||!s.target_qualifies))||
        (s.captured&&s.identity_known&&(!s.timing_match||s.timing_diff))||
        (s.adv==0&&(s.limited_policy||s.hdr_user||s.hdr_active||
                    s.wcg_user||s.current_advanced_mode==2))||
        (s.nv_hdr==0&&s.current_mode!=0&&s.current_mode!=7);
}
struct NeutralProof:PollResult {
    uint64_t completed_at=0,stable_since=0;
};
inline NeutralProof await_neutral_sdr(Ops& o,uint64_t deadline,const Observation* initial=nullptr){
    NeutralProof r;const auto start=o.now();
    const auto budget=deadline>start?std::min(deadline-start,poll_limit_ms):0;
    const auto until=start+budget;
    Observation anchor{};bool anchored=false;
    while(o.now()<until){
        // Do not discard evidence of target drift from the pre-poll GET.
        auto s=initial && !r.reads ? *initial : o.read();
        auto mask=sdr_mask(s);
        // Anchor actual complete identity/timing, not merely timing_match.
        // A transient GET error resets the stable-read sequence.
        const bool complete=known_apis(s)&&complete_timing(s);
        if(complete){
            if(!anchored){anchor=s;anchored=true;}
            else {
                if(!same_target(anchor,s))mask|=observed_target_changed;
                if(!same_timing(anchor,s))mask|=observed_timing_changed;
            }
        }else if(anchored&&s.identity_known&&s.nv_display&&!same_target(anchor,s))
            mask|=observed_target_changed;
        if(!r.reads){r.first=s;r.first_mask=mask;}
        ++r.reads;r.last=s;r.last_mask=mask;r.ever_mask|=mask;
        const auto now=o.now();
        if(now>=until)break;
        if(competing_change(s)||(mask&(observed_target_changed|observed_timing_changed))){
            r.fatal=true;break;
        }
        if(mask==0){
            if(!r.stable)r.stable_since=now;
            ++r.stable;
            if(r.stable>=2&&now-r.stable_since>=settle_ms){r.exact=true;break;}
        }else{r.stable=0;r.stable_since=0;}
        o.sleep(uint32_t(std::min(uint64_t(50),until-now)));
    }
    r.completed_at=o.now();r.elapsed=r.completed_at-start;
    r.timed_out=!r.exact&&!r.fatal;return r;
}
inline PollResult await_sdr(Ops& o,uint64_t deadline){return await_neutral_sdr(o,deadline);}
struct ExitFacts {
    bool authority_current=false,quiesced=false,mode7_intent=false,off_attempted=false;
};
enum class ExitAction { reject,wait_read,issue_off_once,verify_neutral_sdr };
// issue_off_once is permission to ATTEMPT the atomic journal claim. If the
// claimant died after claiming or the driver ignored OFF, never repeat SET.
inline ExitAction exit_action(const Observation& s,const ExitFacts& f){
    if(!f.authority_current||!f.quiesced||competing_change(s))return ExitAction::reject;
    if(!known_apis(s)||!complete_timing(s))return ExitAction::wait_read;
    if(s.current_mode==7){
        if(!f.mode7_intent)return ExitAction::reject;
        return f.off_attempted?ExitAction::wait_read:ExitAction::issue_off_once;
    }
    return s.current_mode==0?ExitAction::verify_neutral_sdr:ExitAction::reject;
}
enum class Baseline { unqualified,initial_sdr,initial_hdr };
inline Baseline classify_baseline(const Observation& s){
    // Native additionally qualifies EDID, monitor identity, path and whitelist.
    if(neutral_sdr(s))return Baseline::initial_sdr;
    if(!known_apis(s)||!complete_timing(s)||!s.identity_match||!s.target_qualifies||
       !s.timing_match||s.timing_diff||s.limited_policy||!s.hdr_user||!s.hdr_active||
       s.current_advanced_mode!=2||s.current_mode!=2)return Baseline::unqualified;
    const bool hdr_rgb8=!s.wcg_user&&s.os_encoding==0&&s.os_bpc==8&&
        s.color_format==0&&s.colorimetry==8&&s.color_range==0&&s.color_bpc==2;
    const bool hdr_42212=s.wcg_user&&s.os_encoding==2&&s.os_bpc==12&&
        s.color_format==1&&s.colorimetry==9&&s.color_range==1&&s.color_bpc==4;
    return hdr_rgb8||hdr_42212?Baseline::initial_hdr:Baseline::unqualified;
}
enum class RestoreAction { reject,no_writes,restore_original_hdr };
// Gate authorizes BEGINNING the owner-scoped original-HDR restoration only.
// Exact original-state verification and physical picture proof remain separate.
inline RestoreAction restore_action(const Observation& original,const NeutralProof& r,
    const Observation& fresh,uint64_t now,bool authority_current,bool exact_original){
    if(!authority_current||!r.exact||r.fatal||r.timed_out||r.last_mask||
       r.stable<2||r.reads<2||r.elapsed<settle_ms||
       r.completed_at<r.stable_since||r.completed_at-r.stable_since<settle_ms||
       now<r.completed_at||now-r.completed_at>proof_age_ms||
       !neutral_sdr(r.last)||!neutral_sdr(fresh)||
       !same_target(original,r.last)||!same_timing(original,r.last)||
       !same_target(r.last,fresh)||!same_timing(r.last,fresh))
        return RestoreAction::reject;
    const auto baseline=classify_baseline(original);
    if(baseline==Baseline::initial_sdr)
        return exact_original?RestoreAction::no_writes:RestoreAction::reject;
    if(baseline==Baseline::initial_hdr)return RestoreAction::restore_original_hdr;
    return RestoreAction::reject;
}
}

