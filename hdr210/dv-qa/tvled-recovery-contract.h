// SPDX-License-Identifier: GPL-2.0-or-later
// V8 phase one: side-effect-free transaction rehearsal. No driver or OS calls,
// handles, function pointers, or real authority. Emitted intents are NOT grants.
#pragma once
#include "tvled-link-contract.h"
#include <array>
#include <tuple>
namespace tvled_v8::recovery {
enum class Actor { owner, sentinel };
enum class Picture { unknown, visible, no_signal };
enum class Phase { idle, stop, end_dv, timing, neutral, color, advanced, verify,
    observe, software_observed, physical_confirmed, physical_failed, manual };
enum class Intent { none, quiesce_renderer, end_dv_once, revoke_owned_timing,
    release_carrier, restore_color, restore_original_advanced };
enum class Reason { none, bad_baseline, bad_owner, wrong_session, bad_clock,
    deadline, target_changed, unavailable, inconsistent, bad_lease, unexpected_mode,
    replayed_sample, stopped_unproven, command_unacknowledged, late_monitor, picture_lost };
struct Tx {
    uint64_t nonce{},owner{},sentinel{},timing_lease{},deadline{};
};
struct Proof {
    uint64_t nonce{},actor_id{},owned_lease{},now{};
    Actor actor=Actor::owner;
    // Caller acquired both endpoint identity and process birth/session proof.
    bool authenticated{},owner_alive{},sentinel_alive{},transferred{};
    bool renderer_stopped{}, independent{}, set7_intent{}, carrier_released{};
    Picture physical=Picture::unknown;
};
struct Decision {
    Phase phase; Intent intent; Reason reason;
    static constexpr bool physical_output_enabled=false;
};
inline bool canonical(const HdmiLinkState& s) {
    return s.stable_target && s.identity.known() && link::os_signal_matches(s) &&
        s.hdr.known() && s.output.known() && s.color.known() && s.windows.known() &&
        s.timing.known() && s.avi.known() && s.vrr.known() && !s.windows.value->limited_by_policy;
}
inline bool ref_sdr(const HdmiLinkState& s) {
    return canonical(s) && link::classify_link(s)==link::LinkClass::ordinary0 &&
        *s.output.value==0 && !s.windows.value->hdr_user && !s.windows.value->wcg_user &&
        s.windows.value->active_mode==0;
}
inline bool neutral_wire(const HdmiLinkState& s) {
    if(!ref_sdr(s))return false;
    const auto& c=*s.color.value; const auto& w=*s.windows.value;
    const auto& h=*s.hdr.value;
    return c.format==0&&c.range==0&&c.bpc==2&&c.colorimetry==0&&w.encoding==0&&w.bpc==8&&
        h.format==c.format&&h.range==c.range&&h.bpc==c.bpc;
}
inline bool hdr_baseline(const HdmiLinkState& s) {
    return canonical(s) && link::classify_link(s)==link::LinkClass::hdr2 &&
        *s.output.value==1 && s.windows.value->hdr_user && s.windows.value->active_mode==2;
}
inline bool same_color(const HdmiLinkState&a,const HdmiLinkState& b) {
    if(!a.color.known()||!b.color.known())return false;
    auto key=[](const ColorRead&c){return std::tie(c.format,c.range,c.bpc,c.colorimetry,c.policy,c.depth);};
    return key(*a.color.value)==key(*b.color.value);
}
inline bool same_restore(const HdmiLinkState&a,const HdmiLinkState&b) {
    if(!canonical(a)||!canonical(b)||!link::same_endpoint(a,b)||!same_color(a,b)||
        link::classify_timing(a)!=link::TimingClass::ordinary||
        link::classify_timing(b)!=link::TimingClass::ordinary)return false;
    auto wk=[](const WindowsLink&w){return std::tie(w.hdr_user,w.wcg_user,w.hdr_supported,w.wcg_supported,w.limited_by_policy,w.active_mode,w.encoding,w.bpc);};
    auto hk=[](const HdrRead&h){return std::tie(h.mode,h.format,h.range,h.bpc);};
    auto tk=[](const LinkTiming&t){return std::tie(t.width,t.height,t.total_width,t.total_height,t.hborder,
        t.vborder,t.hfront,t.vfront,t.hsync,t.vsync,t.hpol,t.vpol,t.interlaced,t.pclk_10khz,t.rr_millihz,
        t.status_bits,t.flags,t.logical_rr,t.aspect,t.repetition,t.name);};
    auto ok=[](const OsTiming&t){return std::tie(t.width,t.height,t.total_width,t.total_height,t.refresh_num,
        t.refresh_den,t.desktop_width,t.desktop_height,t.path_num,t.path_den,t.rotation,t.scaling,t.scanline,
        t.hfreq_num,t.hfreq_den,t.desktop_pixel_format,t.path_technology,t.desktop_x,t.desktop_y,t.pclk_hz);};
    auto avi=[](const AviRead&a){return std::tie(a.vic,a.space,a.colorimetry,a.extended_colorimetry,
        a.rgb_range,a.ycc_range,a.pixel_repeat,a.it_content,a.content_type);};
    auto vrr=[](const VrrRead&v){return std::tie(v.enabled,v.in_mode,v.possible,v.requested,v.indicator);};
    return avi(*a.avi.value)==avi(*b.avi.value)&&vrr(*a.vrr.value)==vrr(*b.vrr.value)&&
        wk(*a.windows.value)==wk(*b.windows.value)&&hk(*a.hdr.value)==hk(*b.hdr.value)&&
        *a.output.value==*b.output.value&&tk(*a.timing.value)==tk(*b.timing.value)&&
        ok(*a.os_timing.value)==ok(*b.os_timing.value);
}
inline constexpr uint64_t cc8_wait_ms=1000;
class Rehearsal {
    Tx tx{}; HdmiLinkState desktop{}; Phase phase_=Phase::idle; Reason why=Reason::none;
    uint64_t last_sample{},stable_since{},restored_at{},cc8_since{};
    bool stable_armed{},off_claimed{},revoke_claimed{},color_claimed{},adv_claimed{};
    unsigned checkpoint_=0;
    static constexpr std::array<uint64_t,5> observe_at{{5000,30000,120000,300000,600000}};
    Decision result(Intent i=Intent::none)const{return {phase_,i,why};}
    Decision fail(Reason r){phase_=Phase::manual;why=r;return result();}
    bool stable(uint64_t t){if(!stable_armed){stable_armed=true;stable_since=t;return false;}return t-stable_since>=100;}
public:
    Rehearsal()=default;
    Rehearsal(const Rehearsal&)=delete;
    Rehearsal& operator=(const Rehearsal&)=delete;
    Decision begin(const HdmiLinkState& snapshot,const Tx& t,uint64_t now) {
        if(phase_!=Phase::idle)return result(); // no reset on re-entry, including terminal faults.
        if(!t.nonce||!t.owner||!t.sentinel||t.owner==t.sentinel||t.deadline<=now)
            return fail(Reason::bad_owner);
        if(!link::same_endpoint(snapshot,snapshot)||(!ref_sdr(snapshot)&&!hdr_baseline(snapshot))||
           !snapshot.end_ms||snapshot.begin_ms>snapshot.end_ms||snapshot.end_ms>now||now-snapshot.end_ms>250)
            return fail(Reason::bad_baseline);
        desktop=snapshot;tx=t;last_sample=snapshot.end_ms;phase_=Phase::stop;
        return result(Intent::quiesce_renderer);
    }
    unsigned checkpoints()const{return checkpoint_;}
    bool waiting_cc8()const{return cc8_since!=0;}
    bool cc8_expired(uint64_t now)const {
        return waiting_cc8() && (now<cc8_since || now-cc8_since>=cc8_wait_ms);
    }
    Phase phase()const{return phase_;}
    Decision step(const HdmiLinkState&s,const Proof&p,bool separate_verify_pair=false) {
        if(phase_==Phase::idle||phase_==Phase::manual||phase_==Phase::physical_failed||
           phase_==Phase::physical_confirmed||phase_==Phase::software_observed)return result();
        if(!p.authenticated||!p.sentinel_alive||p.nonce!=tx.nonce)return fail(Reason::wrong_session);
        // Only passive monitoring can survive owner loss. Transfer never grants writes.
        if(p.actor==Actor::owner){
            if(!p.owner_alive||p.actor_id!=tx.owner)return fail(Reason::bad_owner);
        }else if(p.actor!=Actor::sentinel||p.actor_id!=tx.sentinel||phase_!=Phase::observe)
            return fail(Reason::bad_owner);
        if(phase_!=Phase::observe&&tx.timing_lease&&p.owned_lease!=tx.timing_lease)
            return fail(Reason::bad_lease);
        if(p.physical==Picture::no_signal){phase_=Phase::physical_failed;why=Reason::picture_lost;return result();}
        if(phase_!=Phase::observe && p.now>=tx.deadline)return fail(Reason::deadline);
        if(!s.end_ms||s.end_ms<s.begin_ms||s.end_ms>p.now||p.now-s.end_ms>250||
           s.begin_ms<last_sample||s.end_ms<=last_sample)return fail(Reason::replayed_sample);
        last_sample=s.end_ms;
        if(!s.identity.known()||!s.stable_target)return fail(Reason::unavailable);
        if(!link::same_endpoint(desktop,s))return fail(Reason::target_changed);
        if(!canonical(s))return fail(Reason::unavailable);
        auto l=link::classify_link(s);
        if(l==link::LinkClass::unknown || l==link::LinkClass::disagreement)
            return fail(Reason::inconsistent);
        if(!p.renderer_stopped || !p.independent) return fail(Reason::stopped_unproven);
        if(cc8_expired(p.now))return fail(Reason::deadline);
        if(waiting_cc8()&&l!=link::LinkClass::tagged0)return fail(Reason::unexpected_mode);
        if(phase_==Phase::stop){
            // No DV/timing ownership and no changes to undo: verify/read-only rather than altering a correct desktop.
            phase_=(!p.set7_intent&&!tx.timing_lease&&same_restore(desktop,s))?Phase::verify:Phase::end_dv;
        }
        if(phase_==Phase::end_dv){
            if(l==link::LinkClass::tagged7 || l==link::LinkClass::residual7){
                if(!p.set7_intent)return fail(Reason::bad_owner);
                if(!off_claimed){
                    off_claimed=true;return result(Intent::end_dv_once);
                }
                return result();
            }
            if(l!=link::LinkClass::ordinary0&&l!=link::LinkClass::tagged0)
                return fail(Reason::unexpected_mode);
            phase_=Phase::timing;
        }
        if(phase_==Phase::timing){
            if(l==link::LinkClass::tagged0){
                if(!tx.timing_lease||p.owned_lease!=tx.timing_lease)
                    return fail(Reason::bad_lease);
                if(s.color.value->colorimetry==8 && !revoke_claimed){
                    if(!cc8_since)cc8_since=s.end_ms;
                    return result();
                }
                if(s.color.value->colorimetry!=0||s.avi.value->extended_colorimetry!=0)return fail(Reason::inconsistent);
                cc8_since=0;
                if(!revoke_claimed){revoke_claimed=true;return result(Intent::revoke_owned_timing);}
                return result();
            }
            if(l!=link::LinkClass::ordinary0)return fail(Reason::unexpected_mode);
            phase_=Phase::neutral;
        }
        if(phase_==Phase::neutral){
            if(!neutral_wire(s))return fail(Reason::inconsistent);
            if(!stable(s.end_ms))return result();
            stable_armed=false;phase_=Phase::color;return result(Intent::release_carrier);
        }
        if(phase_==Phase::color){
            if(!ref_sdr(s))return fail(Reason::unexpected_mode);
            if(!p.carrier_released)return result(); // require actual release receipt before advancing
            if(!same_color(desktop,s)){
                if(!color_claimed){color_claimed=true;return result(Intent::restore_color);}
                return result();
            }
            phase_=Phase::advanced;
        }
        if(phase_==Phase::advanced){
            if(same_restore(desktop,s)){phase_=Phase::verify;if(separate_verify_pair)return result();}
            else if(ref_sdr(s)&&same_color(desktop,s)&&hdr_baseline(desktop)){
                if(!adv_claimed){adv_claimed=true;return result(Intent::restore_original_advanced);}
                return result();
            }else return fail(Reason::unexpected_mode);
        }
        if(phase_==Phase::verify){
            if(!same_restore(desktop,s))return fail(Reason::inconsistent);
            if(stable(s.end_ms)){restored_at=s.end_ms;phase_=Phase::observe;}
            return result();
        }
        // This phase is entirely passive; observe even after the write lease expires.
        if(!same_restore(desktop,s))return fail(Reason::inconsistent);
        const auto elapsed=s.end_ms-restored_at;
        const auto target=observe_at[checkpoint_];
        if(elapsed>target+2000)return fail(Reason::late_monitor);
        if(elapsed>=target){
            if(++checkpoint_==observe_at.size())
                phase_=Phase::software_observed;
        }
        return result();
    }
};
} // namespace tvled_v8::recovery
