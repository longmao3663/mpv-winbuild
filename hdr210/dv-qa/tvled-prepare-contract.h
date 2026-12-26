// Readback-qualified display prepare. A mutation is attempted at most once
// per stage. All waiting is read-only, identity/timing guarded and bounded.
#pragma once
#include <algorithm>
#include <cstdint>
namespace tvled_prepare {
enum class Health:uint32_t { valid=0, transient=1, different_target=2, timing_changed=3 };
enum class Phase:uint32_t { initial=1, hdr_disable_set, hdr_release_wait, rgb8_set, rgb8_wait, complete, wcg_disable_set, wcg_release_wait };
enum class Failure:uint32_t { none=0, baseline_unqualified, target_changed, timing_changed, deadline,
    windows_set_failed, hdr_release_timeout, color_set_failed, rgb8_timeout, wcg_set_failed, wcg_release_timeout };
struct Observation {
    Health health=Health::transient;
    uint32_t hdr_enabled=0,hdr_active=0,active_advanced_mode=0,nv_mode=0,wcg_supported=0,wcg_user_enabled=0;
    uint32_t os_encoding=0,os_bpc=0,nv_format=0,nv_colorimetry=0,nv_range=0,nv_bpc=0;
    uint32_t desktop_w=0,desktop_h=0,signal_w=0,signal_h=0,hz_num=0,hz_den=0,desktop_pixel_format=0;
    int32_t dc_status=-1,advanced_status=-1,nv_hdr_status=-1,nv_color_status=-1;
};
struct Result {
    Phase phase=Phase::initial;Failure failure=Failure::none;
    int32_t windows_set_status=-1,color_set_status=-1,wcg_set_status=-1;
    uint32_t reads=0;uint64_t elapsed=0;
    Observation last{};
    bool ok()const{return phase==Phase::complete&&failure==Failure::none;}
};
struct Ops {
    virtual ~Ops()=default;
    virtual void mark(Phase){}
    virtual uint64_t now()=0;
    virtual Observation read()=0;
    virtual int32_t set_windows_hdr_off()=0;
    virtual int32_t set_wcg_off()=0;
    virtual int32_t set_rgb8_full()=0;
    virtual void sleep(uint32_t ms)=0;
};
inline bool hdr_released(const Observation&o){
    return o.health==Health::valid&&!o.hdr_enabled&&!o.hdr_active&&o.nv_mode==0;
}
inline bool is_sdr(const Observation& o) {
    // An 8-bit wire can coexist with FP16 scRGB composition. Both user
    // WCG flag and actual current mode must be ordinary SDR.
    return hdr_released(o)&&!o.wcg_user_enabled&&o.active_advanced_mode==0;
}
inline bool is_rgb8_full(const Observation&o) {
    // Windows RGB=0; NVIDIA RGB=0, colorimetry RGB=0, VESA/full=0,
    // NV_BPC_8 enum 2. This distinguishes active wire and request fields.
    return is_sdr(o)&&o.os_encoding==0&&o.os_bpc==8&&o.nv_format==0&&o.nv_colorimetry==0&&o.nv_range==0&&o.nv_bpc==2;
}
inline Result prepare(Ops& o,uint64_t deadline,bool require_rgb=true) {
    Result r;const auto start=o.now();
    auto finish=[&](Failure f){r.failure=f;r.elapsed=o.now()-start;return r;};
    auto stage=[&](Phase p){r.phase=p;o.mark(p);};stage(Phase::initial);
    auto read=[&](){r.last=o.read();++r.reads;return r.last.health;};
    auto unsafe=[&](Health h){
        return h==Health::different_target?Failure::target_changed:h==Health::timing_changed?Failure::timing_changed:Failure::none;
    };
    if(o.now()>=deadline)return finish(Failure::deadline);
    auto h=read();if(unsafe(h)!=Failure::none)return finish(unsafe(h));
    const bool old422=r.last.os_encoding==2&&r.last.nv_format==1&&r.last.nv_colorimetry==9&&r.last.nv_range==1&&((r.last.os_bpc==10&&r.last.nv_bpc==3)||(r.last.os_bpc==12&&r.last.nv_bpc==4));
    const bool rgb8=r.last.os_encoding==0&&r.last.os_bpc==8&&r.last.nv_format==0&&r.last.nv_colorimetry==8&&r.last.nv_range==0&&r.last.nv_bpc==2;
    if(h!=Health::valid||!r.last.hdr_enabled||!r.last.hdr_active||r.last.nv_mode!=2||(!old422&&!rgb8))return finish(Failure::baseline_unqualified);

    stage(Phase::hdr_disable_set);
    if(o.now()>=deadline)return finish(Failure::deadline);
    r.windows_set_status=o.set_windows_hdr_off();
    if(r.windows_set_status!=0)return finish(Failure::windows_set_failed);
    stage(Phase::hdr_release_wait);
    // No blind NVAPI MODE_OFF: the OS owns original HDR mode2. After
    // Windows accepts disable, wait for HDR user/active off and NV mode0.
    // WCG may remain active independently, which is the next explicit gate.
    const auto hdr_until=std::min(deadline,o.now()+3500);
    for(;;){
        h=read();if(unsafe(h)!=Failure::none)return finish(unsafe(h));
        if(o.now()>=deadline)return finish(Failure::deadline);
        if(o.now()>hdr_until)return finish(Failure::hdr_release_timeout);
        if(hdr_released(r.last)&&(is_sdr(r.last)||(r.last.wcg_supported&&r.last.wcg_user_enabled)))break;
        if(o.now()>=hdr_until)return finish(Failure::hdr_release_timeout);
        o.sleep(50);
    }
    // WCG is a separate user setting, public SDK type17. Only a future
    // separately authorized guard may invoke this. The pure state machine
    // never assumes HDR off implies WCG off; each setting gets at most one SET.
    if(!is_sdr(r.last)){
        if(!r.last.wcg_supported||!r.last.wcg_user_enabled)return finish(Failure::wcg_release_timeout);
        stage(Phase::wcg_disable_set);
        if(o.now()>=deadline)return finish(Failure::deadline);
        r.wcg_set_status=o.set_wcg_off();
        if(r.wcg_set_status!=0)return finish(Failure::wcg_set_failed);
        stage(Phase::wcg_release_wait);
        const auto until=std::min(deadline,o.now()+3000);
        for(;;){
            h=read();if(unsafe(h)!=Failure::none)return finish(unsafe(h));
            if(o.now()>=deadline)return finish(Failure::deadline);
            if(o.now()>until)return finish(Failure::wcg_release_timeout);
            if(is_sdr(r.last))break;
            if(o.now()>=until)return finish(Failure::wcg_release_timeout);
            o.sleep(50);
        }
    }
    if(!require_rgb||is_rgb8_full(r.last)){stage(Phase::complete);return finish(Failure::none);}

    stage(Phase::rgb8_set);
    if(o.now()>=deadline)return finish(Failure::deadline);
    r.color_set_status=o.set_rgb8_full();
    if(r.color_set_status!=0)return finish(Failure::color_set_failed);
    stage(Phase::rgb8_wait);
    const auto color_until=std::min(deadline,o.now()+3000);
    for(;;){
        h=read();if(unsafe(h)!=Failure::none)return finish(unsafe(h));
        if(o.now()>=deadline)return finish(Failure::deadline);
        if(o.now()>color_until)return finish(Failure::rgb8_timeout);
        if(is_rgb8_full(r.last)){stage(Phase::complete);return finish(Failure::none);}
        if(o.now()>=color_until)return finish(Failure::rgb8_timeout);
        o.sleep(50);
    }
}
}
