// SPDX-License-Identifier: GPL-2.0-or-later
#include "tvled-v7-exit-contract.h"
#include <cstdio>
#include <cstdlib>
#include <string>
using namespace tvled_v7;
static unsigned passed=0;
static void check(bool ok,const char* name){
    if(!ok){std::fprintf(stderr,"FAIL %s\n",name);std::exit(1);}
    ++passed;std::printf("PASS %s\n",name);
}
static Observation sdr(){
    Observation s;
    s.captured=s.identity_known=s.identity_match=s.target_qualifies=s.timing_match=true;
    s.dc=s.adv=s.nv_hdr=s.nv_color=0;
    s.adapter_lo=42;s.source_id=0;s.target_id=3;s.nv_display=55;s.path_count=1;
    s.source_w=s.signal_w=3840;s.source_h=s.signal_h=2160;s.source_fmt=4;
    s.total_w=5500;s.total_h=2250;s.pixel_rate=296703297;
    s.refresh_num=s.vsync_num=24000;s.refresh_den=s.vsync_den=1001;
    s.hsync_num=54000000;s.hsync_den=1001;
    s.rotation=s.scaling=s.scan=s.signal_scan=1;
    s.current_mode=0;s.current_advanced_mode=0;
    s.os_encoding=s.color_format=s.colorimetry=s.color_range=0;s.os_bpc=8;s.color_bpc=2;
    s.hdr_format=s.hdr_range=0;s.hdr_bpc=2;
    return s;
}
static Observation hdr(bool yuv){
    auto a=sdr();a.current_mode=a.current_advanced_mode=2;a.hdr_active=a.hdr_user=true;a.colorimetry=8;
    if(yuv){a.wcg_user=true;a.os_encoding=2;a.os_bpc=12;
        a.color_format=1;a.colorimetry=9;a.color_range=1;a.color_bpc=4;}
    return a;
}
static Observation dv(){auto a=sdr();a.current_mode=7;a.colorimetry=8;return a;}
struct Driver final:Ops{
    std::string scenario;uint64_t t=1000;unsigned off=0,hdr_on=0;
    ExitFacts lease{true,true,true,false};
    explicit Driver(const char*s):scenario(s){}
    uint64_t now()override{return t;}
    void sleep(uint32_t n)override{t+=n;}
    Observation read()override{
        const auto e=t-1000;auto o=sdr();
        if(scenario=="ignore-off"||scenario=="owner-died"||(scenario=="slow-off"&&e<250))o=dv();
        if(scenario=="cc-delay"&&e<200)o.colorimetry=8;
        if(scenario=="cc-stuck")o.colorimetry=8;
        if(scenario=="unstable"&&e>=50&&e<300)o.color_bpc=3;
        if(scenario=="transient"&&e>=50&&e<200){o.captured=false;o.identity_known=false;o.nv_color=-1;}
        if(scenario=="foreign"&&e>=50)o.nv_display=56;
        if(scenario=="foreign-explicit"&&e>=50)o.identity_match=false;
        if(scenario=="timing"&&e>=50)o.pixel_rate++;
        if(scenario=="timing-explicit"&&e>=50){o.timing_match=false;o.timing_diff=4;}
        if(scenario=="hdr"&&e>=50)o=hdr(false);
        if(scenario=="wcg"&&e>=50)o.wcg_user=true;
        if(scenario=="policy"&&e>=50)o.limited_policy=true;
        if(scenario=="mode-other"&&e>=50)o.current_mode=4;
        if(scenario=="missing-timing")o.hsync_den=0;
        if(scenario=="missing-id")o.nv_display=0;
        if(scenario=="multi-path")o.path_count=2;
        if(scenario=="nv-get-error")o.nv_hdr=-1;
        if(scenario=="nv-flap")o.current_mode=(e/50)%2?7:0;
        if(scenario=="advanced-mode-hdr")o.current_advanced_mode=2;
        if(scenario=="read-deadline")t+=5000;
        return o;
    }
    ExitAction stop(const Observation& o){
        const auto act=exit_action(o,lease);
        if(act==ExitAction::issue_off_once){
            if(lease.off_attempted)std::abort();
            lease.off_attempted=true;++off; // claim before mock driver setter
        }
        return act;
    }
    RestoreAction restore(const Observation& b,const NeutralProof& p,const Observation& fresh,bool exact){
        const auto act=restore_action(b,p,fresh,t,lease.authority_current,exact);
        if(act==RestoreAction::restore_original_hdr)++hdr_on;
        return act;
    }
};
int main(){
    check(neutral_sdr(sdr()),"strict SDR0 RGB/full/8/neutral");
    check(!neutral_sdr(dv()),"DV CC=8 is not neutral SDR");
    check(classify_baseline(sdr())==Baseline::initial_sdr,"original SDR");
    check(classify_baseline(hdr(false))==Baseline::initial_hdr,"original HDR RGB8");
    check(classify_baseline(hdr(true))==Baseline::initial_hdr,"original HDR 42212");
    check(classify_baseline(dv())==Baseline::unqualified,"foreign DV no baseline");
    {Driver d("nominal");auto pre=sdr();pre.identity_match=false;
        auto p=await_neutral_sdr(d,9000,&pre);
        check(p.fatal&&!p.exact&&p.reads==1,"initial foreign target blocks later clean reads");}
    {Driver d("nominal");auto pre=dv();
        auto p=await_neutral_sdr(d,9000,&pre);
        check(p.exact&&p.first.current_mode==7&&p.elapsed>=150,"initial NV7 needs fresh stable SDR");}
    struct Test{const char* name;bool exact,fatal;uint64_t min_ms;};
    const Test cases[]={
        {"nominal",true,false,100},{"slow-off",true,false,350},
        {"cc-delay",true,false,300},{"cc-stuck",false,false,2000},
        {"unstable",true,false,400},{"transient",true,false,300},
        {"foreign",false,true,50},{"foreign-explicit",false,true,50},
        {"timing",false,true,50},{"timing-explicit",false,true,50},
        {"hdr",false,true,50},{"wcg",false,true,50},{"policy",false,true,50},
        {"mode-other",false,true,50},{"missing-timing",false,false,2000},
        {"missing-id",false,false,2000},{"multi-path",false,false,2000},
        {"nv-get-error",false,false,2000},{"nv-flap",false,false,2000},
        {"advanced-mode-hdr",false,true,0},{"ignore-off",false,false,2000},
        {"owner-died",false,false,2000},{"read-deadline",false,false,5000}
    };
    for(auto v:cases){
        Driver d(v.name);auto r=await_neutral_sdr(d,9000);
        check(r.exact==v.exact&&r.fatal==v.fatal&&r.elapsed>=v.min_ms&&
            r.timed_out==(!v.exact&&!v.fatal)&&
            (!v.exact||(r.stable>=2&&r.last_mask==0&&r.completed_at-r.stable_since>=100)),v.name);
    }
    {Driver d("nominal");auto r=await_sdr(d,1099);
        check(!r.exact&&r.timed_out&&r.elapsed==99,"absolute deadline 99ms insufficient");
     Driver b("nominal");auto p=await_sdr(b,1000);
        check(!p.exact&&!p.reads&&p.timed_out,"expired without read");}
    {Driver d("slow-off");
        check(d.stop(dv())==ExitAction::issue_off_once,"owned DV CC8 OFF admitted");
        check(d.stop(dv())==ExitAction::wait_read&&d.off==1,"duplicate OFF blocked");
        auto p=await_neutral_sdr(d,9000);
        check(p.exact&&d.restore(hdr(false),p,d.read(),false)==RestoreAction::restore_original_hdr&&
              d.hdr_on==1&&d.off==1,"HDR exit only after verified neutral SDR");
    }
    {Driver d("ignore-off");d.stop(dv());auto p=await_neutral_sdr(d,9000);
        check(d.stop(dv())==ExitAction::wait_read&&d.off==1&&
              d.restore(hdr(false),p,d.read(),false)==RestoreAction::reject&&d.hdr_on==0,
              "ignored OFF: one attempt; NV7 prohibits HDR restore");}
    {Driver d("owner-died");d.stop(dv());d.lease.authority_current=false;
        check(d.stop(dv())==ExitAction::reject,"dead owner cannot SET");
        d.lease.authority_current=true;d.lease.quiesced=false;
        check(d.stop(dv())==ExitAction::reject,"sentinel without empty owned job cannot SET");
        d.lease.quiesced=true;
        check(d.stop(dv())==ExitAction::wait_read&&d.off==1,"sentinel inherits ambiguous OFF claim");
        auto p=await_neutral_sdr(d,9000);
        check(d.restore(hdr(true),p,d.read(),false)==RestoreAction::reject&&d.hdr_on==0,
              "owner died after claim: no second SET or HDR-on");}
    {Driver d("nominal");d.lease.mode7_intent=false;
        check(d.stop(dv())==ExitAction::reject&&d.off==0,"foreign/unowned mode7 cannot SET");
        auto a=dv();a.identity_match=false;
        check(d.stop(a)==ExitAction::reject,"foreign target blocked");
        a=dv();a.nv_hdr=-1;
        check(d.stop(a)==ExitAction::wait_read,"API unavailable: read only");}
    {Driver d("nominal");auto p=await_neutral_sdr(d,9000);
        check(d.restore(sdr(),p,d.read(),true)==RestoreAction::no_writes&&d.hdr_on==0,
              "initial SDR restored without any SET");
        check(d.restore(sdr(),p,d.read(),false)==RestoreAction::reject,
              "initial SDR not exact: no SET");
        auto a=d.read();a.wcg_user=true;
        check(d.restore(hdr(false),p,a,false)==RestoreAction::reject,"competing WCG after proof");
        a=d.read();a.hdr_user=true;
        check(d.restore(hdr(false),p,a,false)==RestoreAction::reject,"competing HDR after proof");
        a=d.read();a.target_id++;
        check(d.restore(hdr(false),p,a,false)==RestoreAction::reject,"new target after proof");
        a=d.read();a.refresh_num++;
        check(d.restore(hdr(false),p,a,false)==RestoreAction::reject,"new timing after proof");
        d.lease.authority_current=false;
        check(d.restore(hdr(false),p,d.read(),false)==RestoreAction::reject,"stale owner receipt");
        d.lease.authority_current=true;
        auto q=p;q.stable=1;
        check(d.restore(hdr(false),q,d.read(),false)==RestoreAction::reject,"single observation insufficient");
        q=p;q.stable_since=q.completed_at-99;
        check(d.restore(hdr(false),q,d.read(),false)==RestoreAction::reject,"spaced 99ms insufficient");
        d.t+=501;
        check(d.restore(hdr(false),p,d.read(),false)==RestoreAction::reject&&d.hdr_on==0,
              "expired SDR read receipt blocks HDR restore");}
    std::printf("%u V7 exit-contract assertions PASSED (CPU mock; no Windows/HDMI)\n",passed);
    return 0;
}

