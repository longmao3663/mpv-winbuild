// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "p1-supervisor-native-transport.h"
#include "p1-entry-gate.h"
#include "p1-native-observer-bridge.h"
#include <memory>
// Copies *only* from an authenticated owner RELEASE, not a command line or a
// local raw read. The media thread must additionally obey the native stop
// and target/coverage gates; this read is never physical authority itself.
namespace p1receipt {
namespace n=tvled_p1::supervision::native;namespace s=tvled_p1::supervision;
inline n::DisplayPhase phase(p1kodi_get::Observed o)noexcept {
 switch(o){case p1kodi_get::Observed::origin:return n::DisplayPhase::origin;
 case p1kodi_get::Observed::ready_sdr:return n::DisplayPhase::ready_sdr;
 case p1kodi_get::Observed::tagged_carrier:return n::DisplayPhase::tagged_live;default:return n::DisplayPhase::unknown;}
}
inline p1entry::Proof to_entry(n::DisplayPhase v)noexcept{
 switch(v){case n::DisplayPhase::origin:return p1entry::Proof::origin;case n::DisplayPhase::ready_sdr:return p1entry::Proof::ready_sdr;
 case n::DisplayPhase::tagged_live:return p1entry::Proof::tagged;default:return p1entry::Proof::unknown;}
}
// Only used for a previously authenticated RELEASE. A 10s display sample
// cache is never a 10s hardware grant; expiry/STOP and fresh updates remain
// independently enforced. Start/preparation may use only the original 1s.
struct ReadInfo {
 const char* reason="no-proof";uint64_t local_age{},owner_age{},observer_age{},until{},seq{};
 n::DisplayPhase phase=n::DisplayPhase::unknown;
};
inline p1entry::Proof read_released(const n::PhaseProof& proof,const s::Key& key,const s::Digest& local,
                                    uint64_t begin,uint64_t now,bool after_first,ReadInfo* info=nullptr)noexcept{
 ReadInfo d{};auto done=[&](p1entry::Proof v,const char* why){d.reason=why;if(info)*info=d;return v;};
 const auto& owner=proof.owner.receipt;const auto& observer=proof.observer.receipt;
 d.phase=proof.owner.phase.phase;d.until=owner.ack_until;d.seq=owner.seq;
 if(!begin||now<begin||!owner.sample_ms||!observer.sample_ms||owner.sample_ms>now||observer.sample_ms>now)
   return done(p1entry::Proof::unknown,"sample-clock");
 d.local_age=now-begin;d.owner_age=now-owner.sample_ms;d.observer_age=now-observer.sample_ms;
 if(!d.until||now>=d.until)return done(p1entry::Proof::unknown,"lease-expired");
 if(owner.key!=key||observer.key!=key)return done(p1entry::Proof::unknown,"scope");
 const bool playback=after_first&&d.phase==n::DisplayPhase::tagged_live;
 const uint64_t age_limit=playback?n::playback_tagged_cache_ms:s::max_sample_age_ms;
 if(d.local_age>age_limit||d.owner_age>age_limit||d.observer_age>age_limit){
   // An expired READY is a wait-only transition status, never permission.
   if(!after_first&&d.phase==n::DisplayPhase::ready_sdr)return done(p1entry::Proof::expired_ready,"ready-wait");
   return done(p1entry::Proof::unknown,"sample-age");
 }
 const bool valid=playback?proof.matches_cached_tagged(now,key.target,local):
   proof.matches(now,d.phase,uint64_t(d.phase),key.target,local);
 return valid?done(to_entry(d.phase),"ok"):done(p1entry::Proof::unknown,"proof-mismatch");
}
class Current final {
 struct Value {n::PhaseProof proof;s::Key key;s::Digest local;uint64_t begin;};
 std::atomic<std::shared_ptr<const Value>> value_{};
 std::atomic<bool> stopped_{false};
public:
 void stop()noexcept{stopped_.store(true);}
 // One writer, the authenticated owner role's committed() callback only. Its
 // own latest fresh independent hardware observation must agree with the
 // owner's signed proposal and the observer's distinct signed sample.
 bool adopt(const n::Context& c,const p1kodi_get::Observation& local)noexcept{try{
  const auto* p=c.phase_proof();const auto now=GetTickCount64();auto ph=phase(local.phase);auto& l=local.reading;
  auto reject=[&]{stop();return false;};
  if(stopped_||c.index||c.cancelled()||!p||c.self!=p->owner.receipt.actor||p->owner.receipt.key!=c.key||
     ph==n::DisplayPhase::unknown||c.key.target!=l.target||!l.begin||l.end<l.begin||l.end>now||
     now-l.begin>s::max_sample_age_ms||!p->matches(now,ph,uint64_t(ph),l.target,l.state))return reject();
  auto prev=value_.load();if(prev&&(prev->key!=c.key||prev->proof.owner.receipt.seq+1!=p->owner.receipt.seq))return reject();
  value_.store(std::make_shared<const Value>(Value{*p,c.key,l.state,l.begin}));return !stopped_;
 }catch(...){stop();return false;}}
 bool preparation_granted(uint64_t now)const noexcept {
   auto v=value_.load();
   return v&&v->proof.owner.receipt.ack_until>now+s::ttl_ms&&read(now)==p1entry::Proof::origin;
 }
 p1entry::Proof read(uint64_t now,bool after_first=false,ReadInfo* info=nullptr)const noexcept {
  auto v=value_.load();if(stopped_||!v){if(info){*info={};info->reason=stopped_?"stopped":"no-proof";}return p1entry::Proof::unknown;}
  auto result=read_released(v->proof,v->key,v->local,v->begin,now,after_first,info);
  if(stopped_){if(info)info->reason="stopped";return p1entry::Proof::unknown;}
  return result;
 }
};
}
