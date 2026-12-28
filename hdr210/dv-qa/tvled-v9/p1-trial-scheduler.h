// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "p1-native-observer-bridge.h"
namespace p1trial {
enum class Next {cycle,wait_without_renew,stop};
class Settle final{
 p1kodi_get::Observed last_=p1kodi_get::Observed::origin; unsigned order_{};
 uint64_t first_{},enable_wait_{};bool stopped_{};
public:
 Next observe(uint64_t now,uint64_t effective,bool durable_prep,bool other_stop,p1kodi_get::Observed state,p1kodi_get::PrepTransient trans,bool durable_enable=false,bool prepare_grant=false)noexcept{
  using S=p1kodi_get::Observed;using I=p1kodi_get::PrepTransient;
  const uint64_t prepare_limit=prepare_grant?10000:2000;
  auto fail=[&]{stopped_=true;return Next::stop;};
  if(stopped_||!now||other_stop||now>=effective|| (first_&&now<first_))return fail();
    if(durable_enable&&!durable_prep)return fail();
  // Once the original owner's durable intent exists, don't launch a renewal
  // for the old class while original Kodi may be issuing its next SET.
  // Only an existing unexpired grant can cover this short interval.
  if(durable_prep&&last_==S::origin&&state==S::origin){
   if(order_||durable_enable)return fail();if(!first_)first_=now;
   return now-first_<prepare_limit?Next::wait_without_renew:fail();}
  if(durable_enable&&last_==S::ready_sdr&&state==S::ready_sdr){
   if(!enable_wait_)enable_wait_=now;return now-enable_wait_<2000?Next::wait_without_renew:fail();}
  if(state!=S::unknown){
   auto rank=[](S v){return unsigned(v);};
   if(rank(state)<rank(last_)||rank(state)>rank(last_)+1||(order_&&state==S::origin))return fail();
   if(state!=S::origin&&!durable_prep)return fail();last_=state;return Next::cycle;
  }
  if(!durable_prep||last_!=S::origin||trans==I::unknown)return fail();
  unsigned n=trans==I::hdr_rgb8?1:2;if(n<order_)return fail();order_=n;
  if(!first_)first_=now;
  // A known intermediate may consume only the already committed time.
  // No grant during a transient and no movie output from this class.
  if(now-first_>=prepare_limit)return fail();return Next::wait_without_renew;
 }
};
}
