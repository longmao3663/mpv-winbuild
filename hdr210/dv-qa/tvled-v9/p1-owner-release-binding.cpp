// SPDX-License-Identifier: GPL-2.0-or-later
#if !defined(KODI_EXACT_SAMPLE_LIVE) || KODI_EXACT_SAMPLE_LIVE
#error No physical dispatcher
#endif
#include "../tvled-v8-p6-owner-session.h"
#include "controller.h"
namespace ow=tvled_v8::p6_owner_session;
#include "prepared-stream.h"
#include "candidate-pin.h"
#define wmain dormant_release_audit_only
#include "realowner-stream-fixed-drs.inc"
#undef wmain
#include "p1-owner-release.h"
#include "p1-owner-kodi-release.inc"
template p1release::Result p1release::Once::run(p1release::KodiRelease&) noexcept;
// Compiled only, no physical entry even when the mock runs in this repository.

#include "p1-owner-lifetime.h"
#include "p1-supervisor-lease.h"
namespace p1_owner_binding {
// Same owner, same initial target, non-copyable contained Kodi object. This
// compile-only boundary CANNOT claim that the original hardware was restored.
// wait_observer must be independently scheduled and strictly bounded; only the
// authenticating native supervisor may transition to Phase::exact.
bool finish_exact_lifecycle(p1owner::Contained<DX::CDolbyVisionOutput>& contained,
 const p1owner::EmergencyChannel& emergency,p1release::Once& once,
 p1release::KodiRelease& target,tvled_p1::supervision::Lease& coordinator,
 const std::function<bool()>& wait_observer){
 if(once.run(target)!=p1release::Result::owner_readback_matches)
    emergency.abandon(p1owner::Unknown::driver_failure);
 bool acknowledged=false;
 try{acknowledged=wait_observer&&wait_observer();}catch(...){}
 return contained.destroy_verified([&]{return target.still_same_owner_target();},
  [&]{return acknowledged&&coordinator.phase()==tvled_p1::supervision::Phase::exact
    &&target.complete_matches_origin();});
}
}
