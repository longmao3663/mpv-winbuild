// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <cstdint>
#include <utility>
namespace p1release {
enum class Step:unsigned char {
 fence, audio_stop_requested, owner_claim, stop_candidate, color_marker,
 leave_present, reset, original_hdr, rebind_swapchain, readback, drs_readback
};
enum class Result:unsigned char {unknown,owner_readback_matches};
// Single call in the actual owner thread only. "owner_readback_matches" cannot
// grant presentation or complete the watchdog: a recent independent raw
// restore receipt and the full saved baseline are still needed by Lease::finish.
// No retries or timers that may race an in-flight original driver call.
class Once final {
 bool used_{};
public:
 Once()=default; Once(const Once&)=delete; Once& operator=(const Once&)=delete;
 template<class Ops> Result run(Ops& o) noexcept {
   if(std::exchange(used_,true))return Result::unknown;
   try {
     o.fence();                          // irrevocable, no new movie submission
     o.request_audio_stop();             // nonblocking signal, never wait on WASAPI
     if(!o.same_owner_claim())return Result::unknown;
     const auto stage=[&](Step s){return o.still_same_owner_target()&&o.record_before(s);};
     if(!stage(Step::stop_candidate))return Result::unknown;
     o.set_inactive();
     if(!stage(Step::color_marker)||!o.mark_original_color_once())return Result::unknown;
     if(o.enter_attempted_with_swapchain()){
       if(!stage(Step::leave_present))return Result::unknown;
       o.original_leave_present();       // Kodi Present returns false on Leave by design
     }
     if(!stage(Step::reset))return Result::unknown;
     o.original_reset();                 // Leave/EndDriverDV/Revert/RestoreSwitchedColour
     if(!stage(Step::original_hdr)||!o.original_hdr_restore_same_owner())return Result::unknown;
     if(!stage(Step::rebind_swapchain)||!o.rebind_after_restore())return Result::unknown;
     if(!stage(Step::readback)||!o.complete_matches_origin())return Result::unknown;
     if(!stage(Step::drs_readback)||!o.fixed_drs_readback())return Result::unknown;
     return Result::owner_readback_matches;
   }catch(...){return Result::unknown;}
 }
};
} // namespace p1release
