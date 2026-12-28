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
  if(stopped_||c.index||c.cancelled()||!p||c.self!=p->owner.receipt.actor||p->owner.receipt.key!=c.key||
     ph==n::DisplayPhase::unknown||c.key.target!=l.target||!l.begin||l.end<l.begin||l.end>now||
     now-l.begin>s::max_sample_age_ms||!p->matches(now,ph,uint64_t(ph),l.target,l.state))return false;
  auto prev=value_.load();if(prev&&(prev->key!=c.key||prev->proof.owner.receipt.seq+1!=p->owner.receipt.seq))return false;
  value_.store(std::make_shared<const Value>(Value{*p,c.key,l.state,l.begin}));return !stopped_;
 }catch(...){return false;}}
 bool preparation_granted(uint64_t now)const noexcept {
   auto v=value_.load();
   return v&&v->proof.owner.receipt.ack_until>now+s::ttl_ms&&read(now)==p1entry::Proof::origin;
 }
 p1entry::Proof read(uint64_t now)const noexcept {
  auto v=value_.load();if(stopped_||!v||now<v->begin)return p1entry::Proof::unknown;
  // A blocking Kodi Enable can outlast the SDR sample. Waiting is permitted
  // only while its actual lease remains live. This cannot authorize a frame.
  if(now-v->begin>s::max_sample_age_ms){
   if(v->proof.owner.phase.phase==n::DisplayPhase::ready_sdr&&now<v->proof.owner.receipt.ack_until)
    return p1entry::Proof::expired_ready;
   return p1entry::Proof::unknown;
  }
  const auto ph=v->proof.owner.phase.phase;return v->proof.matches(now,ph,uint64_t(ph),v->key.target,v->local)?
   to_entry(ph):p1entry::Proof::unknown;
 }
};
}
