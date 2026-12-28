// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "p1-native-observer-bridge.h"
namespace p1trial {
enum class Next {cycle,wait_without_renew,stop};
// Pace from completion of the durable owner release, including initial arm.
inline Next renewal_due(uint64_t completed,uint64_t now,uint64_t until)noexcept{
 if(now<completed||now>=until)return Next::stop;
 return now-completed<tvled_p1::supervision::min_renew_ms?Next::wait_without_renew:Next::cycle;
}
class Settle final{
 bool saw_tag_only_{};
 p1kodi_get::Observed last_=p1kodi_get::Observed::origin; unsigned order_{};
 uint64_t first_{},enable_wait_{};bool stopped_{};
 const char* reason_="ok";
public:
 const char* reason()const noexcept{return reason_;}
 Next observe(uint64_t now,uint64_t effective,bool durable_prep,bool other_stop,p1kodi_get::Observed state,p1kodi_get::PrepTransient trans,bool durable_enable=false,bool prepare_grant=false,p1kodi_get::SampleQuality quality=p1kodi_get::SampleQuality::stable)noexcept{
   using S=p1kodi_get::Observed;using I=p1kodi_get::PrepTransient;using Q=p1kodi_get::SampleQuality;
   const uint64_t prepare_limit=prepare_grant?tvled_p1::supervision::prepare_ms:2000;
   const uint64_t enable_limit=prepare_grant?tvled_p1::supervision::prepare_ms:2000;
   auto fail=[&](const char* why){reason_=why;stopped_=true;return Next::stop;};
   auto wait_prep=[&]{if(!first_)first_=now;return now-first_<prepare_limit?Next::wait_without_renew:fail("prepare-timeout");};
   auto wait_enable=[&]{if(!enable_wait_)enable_wait_=now;return now-enable_wait_<enable_limit?Next::wait_without_renew:fail("enable-timeout");};
   if(stopped_)return Next::stop;
   if(other_stop)return fail("cancelled");
   if(!now||(first_&&now<first_)||(enable_wait_&&now<enable_wait_))return fail("clock");
   if(now>=effective)return fail("lease-expired");
   if(durable_enable&&!durable_prep)return fail("enable-without-prepare");
   if(last_==S::origin&&first_&&now-first_>=prepare_limit)return fail("prepare-timeout");
   if(last_==S::ready_sdr&&enable_wait_&&now-enable_wait_>=enable_limit)return fail("enable-timeout");
   if(quality==Q::invalid)return fail("confirmed-invalid");
   // Missing/inconsistent/stale double sample during an already authorized
   // transition may spend current grant time; never renew or release a frame.
   if(quality==Q::unavailable){
     if(durable_enable&&last_==S::ready_sdr)return wait_enable();
     if(durable_prep&&prepare_grant&&!durable_enable&&last_==S::origin)return wait_prep();
     return fail("sample-unavailable");
   }
   if(durable_prep&&last_==S::origin&&state==S::origin){
     if(order_||durable_enable)return fail("origin-regressed");return wait_prep();}
   const bool tag_only=state==S::unknown&&trans==I::tagged_sdr;
   if(tag_only&&(!durable_enable||last_!=S::ready_sdr))return fail("tag-out-of-order");
   if(saw_tag_only_&&state!=S::tagged_carrier&&!tag_only)return fail("tag-regressed");
   if(tag_only)saw_tag_only_=true;
   if(durable_enable&&last_==S::ready_sdr&&(state==S::ready_sdr||tag_only))return wait_enable();
   if(state!=S::unknown){
     auto rank=[](S v){return unsigned(v);};
     if(rank(state)<rank(last_)||rank(state)>rank(last_)+1||(order_&&state==S::origin))return fail("phase-order");
     if(state!=S::origin&&!durable_prep)return fail("phase-without-intent");
     last_=state;return Next::cycle;
   }
   if(!durable_prep||last_!=S::origin||trans==I::unknown)return fail("unexpected-transient");
   unsigned n=trans==I::hdr_rgb8?1:2;if(n<order_)return fail("prepare-regressed");order_=n;
   return wait_prep();
 }
};
}
