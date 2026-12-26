// Exact lab-only HDR baselines. No generic SDR, auto-format or arbitrary timing.
// This is eligibility/ownership logic, NOT permission for physical output.
#pragma once
#include <cstdint>
namespace tvled_lab {
enum class Baseline { blocked, hdr_42212_wcg_on, hdr_rgb8_wcg_off };
struct Profile {
    bool identity=false, qualified=false, hdr_active=false, hdr_user=false, wcg_supported=false, wcg_user=false;
    bool fixed_4k24=false, hdr_mode_2=false;
    bool bt2020_422_limited_12=false, bt2020_rgb_full_8=false;
};
inline Baseline classify(const Profile& p){
    if(!p.identity||!p.qualified||!p.hdr_active||!p.hdr_user||!p.wcg_supported||!p.fixed_4k24||!p.hdr_mode_2)
        return Baseline::blocked;
    if(p.wcg_user&&p.bt2020_422_limited_12&&!p.bt2020_rgb_full_8)return Baseline::hdr_42212_wcg_on;
    if(!p.wcg_user&&p.bt2020_rgb_full_8&&!p.bt2020_422_limited_12)return Baseline::hdr_rgb8_wcg_off;
    return Baseline::blocked;
}
inline const char* name(Baseline b){
    switch(b){case Baseline::hdr_42212_wcg_on:return "HDR10_422_LIMITED_12_WCG_ON";
    case Baseline::hdr_rgb8_wcg_off:return "HDR10_RGB_FULL_8_WCG_OFF";default:return "BLOCKED";}
}
enum class WireAction { wait, restore, blocked };
inline WireAction wire_action(Baseline base,bool same_output_and_timing,bool hdr2,
                              bool known_lease_carrier,bool wire_equal,bool touched_hdr,bool touched_color){
    if(base==Baseline::blocked||!same_output_and_timing||!hdr2)return WireAction::blocked;
    if(wire_equal)return WireAction::wait; // e.g. only HDR packet metadata lags: never replay ColorControl
    // A known side-effect of our own HDR/ColorControl transition is recoverable;
    // an arbitrary format or unowned settings change is not.
    if(known_lease_carrier&&(touched_hdr||touched_color))return WireAction::restore;
    return WireAction::blocked;
}
}
