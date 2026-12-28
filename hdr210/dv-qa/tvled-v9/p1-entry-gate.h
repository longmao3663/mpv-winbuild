// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <cstdint>
namespace p1entry {
enum class Phase:uint8_t{idle,preparing,ready_sdr,await_tag,active,stopping};
enum class Proof:uint8_t{origin,ready_sdr,tagged,unknown,expired_ready};
enum class Edge:uint8_t{intent,prepare,ready,enable_attempt,tagged,stop};
// The physical implementation of Ops must convert only role-authenticated,
// target-bound, fresh hardware samples to Proof. No callback can issue consent;
// the one-shot must be external, bound to this immutable session before entry.
class Gate {
 Phase state_=Phase::idle;uint64_t deadline_{},last_{};
 template<class O>bool ok(O&o)noexcept {
  auto n=o.now();if(!n||n<last_||n>=deadline_||!o.live_private_grant()||!o.clean_exact_target())return false;
  last_=n;return true;
 }
 template<class O> bool fail(O&o)noexcept {
  if(state_!=Phase::stopping){state_=Phase::stopping;o.post_priority_stop();}return false;
 }
public:
 Gate()=default;Gate(const Gate&)=delete;Gate& operator=(const Gate&)=delete;
 Phase phase()const noexcept{return state_;}
 template<class O> bool arm(O&o)noexcept {
  if(state_!=Phase::idle)return false;
  state_=Phase::preparing;
  try{
   auto n=o.now();if(!n||n>UINT64_MAX-15000)return fail(o);
   // Entry budget only. This is not a replacement/extension of the independent
   // short renewable driver lease; its earlier expiry is always honored.
   last_=n;deadline_=n+15000;
   if(!ok(o)||!o.consume_one_trial()||!o.unique_clean_journal()
      ||!o.source_device_audio_preflight()||o.confirmed_pair()!=Proof::origin
      ||!o.record(Edge::intent))return fail(o);
   return true;
  }catch(...){return fail(o);}
 }
 // Non-mutating preflight and already decoded first FEL texture before any Kodi
 // SET. We allow original Kodi internal BLACK presents, no movie Present1 yet.
 template<class O,class T>bool begin(O&o,T*first)noexcept{
  if(state_!=Phase::preparing)return false;
  try{
   if(!ok(o)||!first||!o.same_device_valid_frame(first)||!o.record(Edge::prepare)||
      !o.original_prepare_to_sdr()||!ok(o))return fail(o);
   // A previous still-valid independently paired origin grant may remain
   // while both observers report the new state. Only a fresh READY pair
   // permits the next mutation.
   bool ready=false;
   for(unsigned probe=0;probe<1500&&ok(o);++probe){
    const auto proof=o.confirmed_pair();if(proof==Proof::ready_sdr){ready=true;break;}
    // A driver call can outlast sample freshness. Wait without presenting
    // while the independently committed grant and exact target are live.
    if((proof!=Proof::origin&&proof!=Proof::unknown)||!o.wait_for_next_sample())return fail(o);
   }
   if(!ready||!ok(o)||!o.record(Edge::ready))return fail(o);
   state_=Phase::ready_sdr;
   if(!ok(o)||!o.record(Edge::enable_attempt))return fail(o);
   state_=Phase::await_tag;
   if(!o.original_prime_without_movie_flip(first)||!ok(o))return fail(o);
   return true;
  }catch(...){return fail(o);}
 }
 template<class O>bool await_tag(O&o)noexcept {
  if(state_!=Phase::await_tag)return false;
  try{
   for(unsigned probe=0;probe<1500&&ok(o);++probe){
    auto proof=o.confirmed_pair();
    if(proof==Proof::tagged){if(!ok(o)||!o.record(Edge::tagged))return fail(o);state_=Phase::active;return true;}
    // ready_sdr may persist during the short driver transition. Unknown,
    // identity loss, mode7 on ordinary timing or an SDR-only report never work.
    if((proof!=Proof::ready_sdr&&proof!=Proof::expired_ready)||!o.wait_for_next_sample())return fail(o);
   }return fail(o);
  }catch(...){return fail(o);}
 }
 template<class O>bool permit_movie(O&o)noexcept{
  if(state_!=Phase::active)return false;
  // The 15s *entry* budget ends only AFTER verified activation; now use
  // current effective authenticated lease and latest independently confirmed
  // active samples, not a movie-length lease or a per-frame hardware GET.
  try{auto n=o.now();if(n<last_||!o.live_private_grant()||
     !o.clean_exact_target()||o.confirmed_pair()!=Proof::tagged)return fail(o);last_=n;return true;}
  catch(...){return fail(o);}
 }
 template<class O> void stop(O&o)noexcept{if(state_!=Phase::idle)fail(o);}
};
}
