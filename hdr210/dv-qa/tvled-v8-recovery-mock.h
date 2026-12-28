// SPDX-License-Identifier: GPL-2.0-or-later
// Declared *synthetic* examples for the pure V8 transaction engine. Not host snapshots.
// Real trace imports are separate: never fill missing capture fields from these examples.
#pragma once
#include "tvled-recovery-contract.h"
#include <cstring>
#include <cstdio>
namespace tvled_v8::mock {
using namespace recovery;
template<class T> inline Reading<T> known(T t){return {0,t};}
inline HdmiLinkState neutral(uint64_t when){
    HdmiLinkState s{};s.stable_target=true;s.begin_ms=s.end_ms=when;
    s.identity=known(LinkIdentity{1,3,0,0,43,true,"fixture-monitor","fixture-target"});
    OsTiming os{};os.width=os.desktop_width=3840;os.height=os.desktop_height=2160;
    os.total_width=5500;os.total_height=2250;os.pclk_hz=296700000;os.refresh_num=24000;os.refresh_den=1001;
    os.desktop_pixel_format=4;os.path_technology=5;os.rotation=os.scaling=os.scanline=1;os.path_num=23976;os.path_den=1000;os.hfreq_num=296700000;os.hfreq_den=5500; s.os_timing=known(os);LinkTiming t{};t.width=3840;t.height=2160;t.total_width=5500;t.total_height=2250;
    t.hfront=1276;t.vfront=8;t.hsync=88;t.vsync=10;t.pclk_10khz=29670;t.rr_millihz=23976;
    t.status_bits=0x17401b03;t.name="fixture-ordinary";s.timing=known(t);
    WindowsLink w{};w.bpc=8;w.hdr_supported=w.wcg_supported=true;s.windows=known(w);
    s.hdr=known(HdrRead{0,0,0,2});s.color=known(ColorRead{0,0,0,2,0,0});s.output=known(0u);
    s.avi=known(AviRead{});s.vrr=known(VrrRead{});return s;
}
inline HdmiLinkState hdr(uint64_t when){auto s=neutral(when);auto&w=*s.windows.value;
    w.hdr_user=w.wcg_user=true;w.active_mode=2;w.encoding=2;w.bpc=12;
    s.color=known(ColorRead{1,1,9,4,0,0});s.hdr=known(HdrRead{2,1,1,4});s.output=known(1u);return s;}
inline HdmiLinkState dv(uint64_t when,unsigned mode,bool tag){auto s=neutral(when);s.hdr.value->mode=mode;
    if(tag){s.timing.value->status_bits=0x57401b00;s.timing.value->name="fixture-owned-timing";}
    return s;}
inline const char* label(Phase p){switch(p){
    case Phase::idle:return "idle"; case Phase::stop:return "stop"; case Phase::end_dv:return "end-dv";
    case Phase::timing:return "timing"; case Phase::neutral:return "neutral";case Phase::color:return "color";
    case Phase::advanced:return "advanced";case Phase::verify:return "verify";case Phase::observe:return "observe";
    case Phase::software_observed:return "software-observed";case Phase::physical_confirmed:return "physical-confirmed";
    case Phase::physical_failed:return "physical-failed";case Phase::manual:return "manual";}return "invalid";}
inline const char* label(Intent i){switch(i){
    case Intent::none:return "none";case Intent::quiesce_renderer:return "stop-renderer";
    case Intent::end_dv_once:return "end-dv-once";case Intent::revoke_owned_timing:return "revoke-owned-timing";
    case Intent::release_carrier:return "release-carrier";case Intent::restore_color:return "restore-color";
    case Intent::restore_original_advanced:return "restore-hdr-wcg";}return "invalid";}
inline bool scenario(const char* name,bool print) {
    const auto eq=[&](const char*x){return std::strcmp(x,name)==0;};
    if(!eq("hdr")&&!eq("sdr")&&!eq("residual-mode7")&&!eq("unknown-get")&&!eq("foreign-lease")&&
       !eq("late-no-signal")&&!eq("lost-owner")&&!eq("unknown-then-visible"))return false;
    Rehearsal txn; Tx tx{31,101,102,33,15000};auto original=eq("sdr")?neutral(100):hdr(100);
    Proof proof{};proof.nonce=31;proof.actor_id=101;proof.owned_lease=33;proof.now=100;
    proof.authenticated=proof.owner_alive=proof.sentinel_alive=proof.independent=proof.renderer_stopped=proof.set7_intent=true;
    auto d=txn.begin(original,tx,100);
    auto emit=[&](){if(print)std::printf("{\"mock\":true,\"t_ms\":%llu,\"phase\":\"%s\",\"intent\":\"%s\",\"reason\":%d}\n",
        (unsigned long long)proof.now,label(d.phase),label(d.intent),int(d.reason));};emit();
    auto next=[&](HdmiLinkState s){proof.now=s.end_ms;d=txn.step(s,proof);emit();return d;};
    if(eq("lost-owner")){proof.actor=Actor::sentinel;proof.actor_id=102;proof.owner_alive=false;proof.transferred=true;}
    next(dv(200,7,true));if(eq("lost-owner"))return d.phase==Phase::manual&&d.intent==Intent::none;
    if(d.intent!=Intent::end_dv_once)return false;
    if(eq("residual-mode7")){next(dv(305,7,false));if(d.intent!=Intent::none||d.phase!=Phase::end_dv)return false;
        next(dv(15000,7,false));return d.phase==Phase::manual&&d.reason==Reason::deadline;}
    if(eq("unknown-get")){auto s=dv(300,0,false);s.hdr.status=-1;next(s);return d.phase==Phase::manual&&d.reason==Reason::unavailable;}
    if(eq("foreign-lease"))proof.owned_lease=74;
    next(dv(300,0,true));if(eq("foreign-lease"))return d.phase==Phase::manual&&d.reason==Reason::bad_lease;
    if(d.intent!=Intent::revoke_owned_timing)return false;
    next(dv(350,0,true));if(d.intent!=Intent::none)return false;
    next(neutral(400));next(neutral(502));if(d.intent!=Intent::release_carrier)return false;
    next(neutral(550));if(d.intent!=Intent::none)return false;
    proof.carrier_released=true;next(neutral(600));
    if(!eq("sdr")){if(d.intent!=Intent::restore_color)return false;auto color=neutral(700);color.color=original.color;
        color.windows.value->encoding=2;color.windows.value->bpc=12;next(color);
        if(d.intent!=Intent::restore_original_advanced)return false;}
    auto at=[&](uint64_t when){auto s=original;s.begin_ms=s.end_ms=when;return s;};
    if(!eq("sdr")){next(at(800));} next(at(950));if(d.phase!=Phase::observe)return false;
    unsigned i=0;for(auto dt:{5000u,30000u,120000u,300000u,600000u}){
        ++i;proof.physical=Picture::unknown;if(eq("late-no-signal")&&i==4)proof.physical=Picture::no_signal;
        if(eq("unknown-then-visible")&&i==5)proof.physical=Picture::visible;
        next(at(950u+dt));if(eq("late-no-signal")&&i==4)return d.phase==Phase::physical_failed;
    }
    return d.phase==Phase::software_observed && txn.checkpoints()==5;
}
} // namespace
