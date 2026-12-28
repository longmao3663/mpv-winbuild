// Offline V8 contracts. Evidence of an observed reference signature, never of VSIF.
#pragma once
#include "tvled-hdmi-state.h"
#include <cstdint>

namespace tvled_v8::link {
enum class TimingClass { unknown, other, ordinary, tagged };
// These signatures are scoped to the December 2026 Sony 2160p23.976 capture.
// Require full matching timings too. A matching low word on another mode is NOT a tag.
inline TimingClass classify_timing(const HdmiLinkState& s) {
    if (!s.timing.known()) return TimingClass::unknown;
    const auto& t=*s.timing.value;
    if (t.width!=3840 || t.height!=2160 || t.total_width!=5500 || t.total_height!=2250 ||
        t.hfront!=1276 || t.vfront!=8 || t.hsync!=88 || t.vsync!=10 ||
        t.hborder!=0 || t.vborder!=0 || t.hpol!=0 || t.vpol!=0 || t.interlaced!=0 || t.pclk_10khz!=29670 ||
        t.rr_millihz!=23976) return TimingClass::other;
    // Not an NVIDIA API definition. Unknown flag combinations remain unclassified.
    if (t.status_bits==0x57401b00u) return TimingClass::tagged;
    if (t.status_bits==0x17401b03u) return TimingClass::ordinary;
    return TimingClass::other;
}
inline bool same_endpoint(const HdmiLinkState& a,const HdmiLinkState& b) {
    if (!a.stable_target || !b.stable_target || !a.identity.known() || !b.identity.known()) return false;
    const auto& x=*a.identity.value; const auto& y=*b.identity.value;
    return x.hdmi && y.hdmi && x.nv_id!=0 && !x.path.empty() && !x.gdi.empty() &&
        x.adapter_hi==y.adapter_hi && x.adapter_lo==y.adapter_lo && x.source_id==y.source_id &&
        x.target_id==y.target_id && x.nv_id==y.nv_id && x.path==y.path && x.gdi==y.gdi;
}
inline bool os_signal_matches(const HdmiLinkState& s) {
    if (!s.os_timing.known()) return false;
    const auto& t=*s.os_timing.value;
    if (!t.path_num || !t.path_den || t.path_technology!=5 || t.rotation!=1 || t.scaling!=1 ||
        t.scanline!=1 || t.desktop_pixel_format!=4 || t.desktop_width!=3840 || t.desktop_height!=2160 ||
        !t.hfreq_num || !t.hfreq_den || uint64_t(t.hfreq_num)*5500ull != 296700000ull*t.hfreq_den ||
        uint64_t(t.path_num)*1000ull < 23975ull*t.path_den || uint64_t(t.path_num)*1000ull>23977ull*t.path_den ||
        !t.refresh_den || !t.refresh_num || t.width!=3840 || t.height!=2160 ||
        t.total_width!=5500 || t.total_height!=2250 || t.pclk_hz!=296700000) return false;
    // DisplayConfig may expose 24000/1001 or 23976/1000. No floating point, 24/1 rejected.
    const auto numerator=uint64_t(t.refresh_num)*1000ull;
    return numerator>=uint64_t(t.refresh_den)*23975ull && numerator<=uint64_t(t.refresh_den)*23977ull;
}
} // namespace tvled_v8::link
