// Bitwise admission diagnostics for the delayed driver readback. Never relax
// the carrier contract or repeat a SET; all retries here are observations.
#pragma once
#include <algorithm>
#include <cstdint>
#include <string>
namespace tvled_mode {
enum Failure:uint32_t {
    capture=1u<<0,identity=1u<<1,timing=1u<<2,advanced_api=1u<<3,nv_hdr_api=1u<<4,nv_color_api=1u<<5,
    policy=1u<<6,hdr_enabled=1u<<7,wcg_enabled=1u<<8,advanced_mode=1u<<9,os_encoding=1u<<10,os_bpc=1u<<11,
    color_format=1u<<12,colorimetry=1u<<13,color_range=1u<<14,color_bpc=1u<<15,hdr_mode=1u<<16,
    hdr_format=1u<<17,hdr_range=1u<<18,hdr_bpc=1u<<19
};
constexpr uint32_t transient_api=capture|advanced_api|nv_hdr_api|nv_color_api;
struct Observation {
    bool captured=false,identity_known=false,identity_match=false,target_qualifies=false,timing_match=false,limited_policy=false;
    bool hdr_user=false,hdr_active=false,wcg_user=false;
    int32_t dc=-1,adv=-1,nv_hdr=-1,nv_color=-1;
    uint32_t current_mode=~0u,current_advanced_mode=~0u,os_encoding=~0u,os_bpc=~0u;
    uint32_t color_format=~0u,colorimetry=~0u,color_range=~0u,color_bpc=~0u;
    uint32_t hdr_format=~0u,hdr_range=~0u,hdr_bpc=~0u;
    uint32_t timing_diff=0,path_count=0;
    uint32_t source_w=0,source_h=0,source_fmt=0,signal_w=0,signal_h=0,total_w=0,total_h=0;
    int32_t source_x=0,source_y=0;
    uint32_t refresh_num=0,refresh_den=0,hsync_num=0,hsync_den=0,vsync_num=0,vsync_den=0,
        rotation=0,scaling=0,scan=0,signal_scan=0;
    uint64_t pixel_rate=0;
    uint32_t adapter_hi=0,adapter_lo=0,source_id=0,target_id=0,nv_display=0;
};
inline uint32_t evaluate(const Observation& s,uint32_t wanted_mode,bool film_experiment=false){
    uint32_t f=0;
    if(!s.captured||s.dc!=0)f|=capture;
    if(!s.identity_known||!s.identity_match||!s.target_qualifies)f|=identity;
    if(!s.timing_match||s.timing_diff)f|=timing;
    if(s.adv!=0)f|=advanced_api;
    if(s.nv_hdr!=0)f|=nv_hdr_api;
    if(s.nv_color!=0)f|=nv_color_api;
    if(s.limited_policy)f|=policy;
    if(s.hdr_user||s.hdr_active)f|=hdr_enabled;
    if(s.wcg_user)f|=wcg_enabled;
    if(s.current_advanced_mode!=0)f|=advanced_mode;
    if(s.os_encoding!=0)f|=os_encoding;
    if(s.os_bpc!=8)f|=os_bpc;
    if(s.color_format!=0)f|=color_format;
    if(s.colorimetry!=0&&!(film_experiment&&wanted_mode==7&&s.colorimetry==8))f|=colorimetry;
    if(s.color_range!=0)f|=color_range;
    if(s.color_bpc!=2)f|=color_bpc;
    if(s.current_mode!=wanted_mode)f|=hdr_mode;
    if(wanted_mode==7){
        if(s.hdr_format!=0)f|=hdr_format;
        if(s.hdr_range!=0)f|=hdr_range;
        if(s.hdr_bpc!=2)f|=hdr_bpc;
    }
    return f;
}
// A recovery operation must not require the very carrier color contract
// whose failure may have triggered shutdown. This is NOT an entry gate.
// Caller separately authenticates the stopped child and one-use lease.
inline bool recovery_target(const Observation& o){
    return o.captured&&o.identity_known&&o.identity_match&&o.target_qualifies&&o.timing_match&&!o.timing_diff&&!o.limited_policy&&o.dc==0&&
        o.adv==0&&o.nv_hdr==0&&o.nv_color==0;
}
inline bool may_disarm_mode7(const Observation&o){return recovery_target(o)&&o.current_mode==7;}
inline bool verified_disarmed(const Observation&o){
    return recovery_target(o)&&(o.current_mode==0||o.current_mode==2);
}
inline bool fail_immediately(const Observation&s){
    // If identity is known and different, or timing of the same actual path
    // changed, stop. Unknown/transient readback cannot authorize another SET
    // or Present; it merely permits a bounded read-only poll.
    if(s.identity_known&&(!s.identity_match||!s.target_qualifies))return true;
    if(s.captured&&s.identity_known&&s.identity_match&&(!s.timing_match||s.timing_diff))return true;
    if(s.adv==0&&(s.limited_policy||s.hdr_user||s.hdr_active||s.wcg_user))return true;
    if(s.nv_hdr==0&&s.current_mode!=0&&s.current_mode!=7)return true;
    return false;
}
struct PollResult{
    Observation first{},last{};
    uint32_t reads=0,first_mask=0,last_mask=0,ever_mask=0,stable=0;
    bool exact=false,fatal=false,timed_out=false;
    uint64_t elapsed=0;
};
struct Ops {
    virtual ~Ops()=default;
    virtual uint64_t now()=0;
    virtual Observation read()=0;
    virtual void sleep(uint32_t)=0;
};
// Recovery is separate from carrier admission. Require two consistent known
// non-DV modes at least 100 ms apart. No setter or operator callback here.
inline PollResult await_off(Ops&o,uint64_t deadline){
    PollResult r;const auto start=o.now(),until=std::min(deadline,start+1500);
    uint64_t since=0;uint32_t previous=~0u;
    while(o.now()<until){
        auto s=o.read();const auto mask=evaluate(s,0);
        if(!r.reads){r.first=s;r.first_mask=mask;}
        ++r.reads;r.last=s;r.last_mask=mask;r.ever_mask|=mask;
        if(o.now()>=until)break;
        if(!recovery_target(s)||(!verified_disarmed(s)&&s.current_mode!=7)){r.fatal=true;break;}
        if(verified_disarmed(s)){
            if(!r.stable||previous!=s.current_mode){r.stable=0;since=o.now();}
            ++r.stable;previous=s.current_mode;
            if(r.stable>=2&&o.now()-since>=100){r.exact=true;break;}
        }else r.stable=0;
        o.sleep(50);
    }
    r.timed_out=!r.exact&&!r.fatal;r.elapsed=o.now()-start;return r;
}
inline PollResult await_mode7(Ops&o,uint64_t deadline,bool film_experiment=false,uint64_t minimum_stable=100){
    PollResult r;const auto start=o.now();
    const auto until=std::min(deadline,start+2000);
    uint64_t stable_since=0;uint32_t previous_color=~0u;
    while(o.now()<until){
        auto s=o.read();auto mask=evaluate(s,7,film_experiment);
        if(!r.reads){r.first=s;r.first_mask=mask;}
        ++r.reads;r.last=s;r.last_mask=mask;r.ever_mask|=mask;
        if(o.now()>=until){r.timed_out=true;break;}
        if(fail_immediately(s)){r.fatal=true;break;}
        if(mask==0){
            if(!r.stable||previous_color!=s.colorimetry){r.stable=0;stable_since=o.now();}
            ++r.stable;previous_color=s.colorimetry;
            if(r.stable>=2&&o.now()-stable_since>=minimum_stable){r.exact=true;break;}
        }else r.stable=0;
        o.sleep(50);
    }
    if(!r.exact&&!r.fatal)r.timed_out=true;
    r.elapsed=o.now()-start;return r;
}

inline bool valid_hold(const std::string& line,const std::string& nonce,uint32_t old_cc,bool used){
    if(used||nonce.empty()||(old_cc!=0&&old_cc!=8))return false;
    return line=="HOLD "+nonce+" 1 "+std::to_string(old_cc==0?8:0);
}
// V77: a child still has zero commits and requests the sole replacement
// value. No alternate or incomplete sample may satisfy this narrower gate.
inline PollResult await_regrant(Ops&o,uint64_t deadline,uint32_t candidate){
    PollResult r;const uint64_t start=o.now(),until=std::min(deadline,start+1200);
    if(candidate!=0&&candidate!=8){r.fatal=true;return r;}
    uint64_t stable_since=0;
    while(o.now()<until){
        auto obs=o.read();auto mask=evaluate(obs,7,true);
        if(obs.colorimetry!=candidate)mask|=colorimetry;
        if(!r.reads){r.first=obs;r.first_mask=mask;}
        ++r.reads;r.last=obs;r.last_mask=mask;r.ever_mask|=mask;
        if(mask){r.fatal=true;break;}
        if(o.now()>=until)break;
        if(!r.stable)stable_since=o.now();
        ++r.stable;
        if(r.stable>=2&&o.now()-stable_since>=300){r.exact=true;break;}
        o.sleep(50);
    }
    r.timed_out=!r.exact&&!r.fatal;r.elapsed=o.now()-start;
    return r;
}

}
