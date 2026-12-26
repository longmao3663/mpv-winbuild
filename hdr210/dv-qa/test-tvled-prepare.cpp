#include "tvled-prepare-contract.h"
#include <cstdio>
#include <string>
using namespace tvled_prepare;
struct Sim:Ops{
    std::string fault;uint64_t t=100,start_hdr=0,start_wcg=0,start_color=0;unsigned sets_hdr=0,sets_wcg=0,sets_color=0;
    explicit Sim(const char*f):fault(f){}
    uint64_t now()override{return t;}
    void sleep(uint32_t ms)override{t+=ms;}
    int32_t set_windows_hdr_off()override{sets_hdr++;start_hdr=t;return fault=="windows-api-failed"?87:0;}
    int32_t set_wcg_off()override{sets_wcg++;start_wcg=t;return fault=="wcg-api-failed"?87:0;}
    int32_t set_rgb8_full()override{sets_color++;start_color=t;return fault=="color-api-failed"?-1:0;}
    Observation read()override{
        Observation s{};s.health=Health::valid;s.hdr_enabled=1;s.hdr_active=1;s.active_advanced_mode=2;s.nv_mode=2;
        s.os_encoding=2;s.os_bpc=10;s.nv_format=1;s.nv_colorimetry=9;s.nv_range=1;s.nv_bpc=3;
        s.dc_status=s.advanced_status=s.nv_hdr_status=s.nv_color_status=0;
        s.wcg_supported=1;
        const bool wcg=fault.rfind("wcg-",0)==0;
        s.wcg_user_enabled=wcg;
        if(fault=="42212-baseline"){s.os_bpc=12;s.nv_bpc=4;}
        if(fault=="initial-not-hdr")s.hdr_active=0;
        if(fault=="rgb8-hdr-baseline"||fault=="rgb8-driver-owner"){
            s.os_encoding=0;s.os_bpc=8;s.nv_format=0;s.nv_colorimetry=8;s.nv_range=0;s.nv_bpc=2;
        }
        if(sets_hdr){
            if(fault=="identity-drift"){s.health=Health::different_target;return s;}
            if(fault=="refresh30-drift"||fault=="refresh60-drift"){s.health=Health::timing_changed;return s;}
            if(fault=="hdmi-transient"&&t-start_hdr<250){s.health=Health::transient;s.dc_status=1167;return s;}
            if(fault=="hdr-success-readback-delayed"&&t-start_hdr<400)return s;
            s.hdr_enabled=0;s.hdr_active=0;s.active_advanced_mode=0;s.nv_mode=0;
            if(fault=="hdr-driver-owner"||fault=="rgb8-driver-owner")s.nv_mode=2;
            if(fault=="rgb8-hdr-baseline")s.nv_colorimetry=0;
            if(wcg)s.active_advanced_mode=1;
            if(fault=="wcg-mode-unexplained"){s.wcg_user_enabled=0;}
            if(fault=="wcg-unsupported"){s.wcg_supported=0;}
        }
        if(sets_wcg){
            if(fault=="wcg-target-drift"){s.health=Health::different_target;return s;}
            if(fault=="wcg-delayed"&&t-start_wcg<600)return s;
            if(fault!="wcg-never-off"){
                s.active_advanced_mode=0;s.wcg_user_enabled=0;
            }
        }
        if(sets_color){
            if(fault=="color-success-readback-delayed"&&t-start_color<500)return s;
            if(fault!="color-success-never-applied"){
                s.os_encoding=s.nv_format=s.nv_colorimetry=s.nv_range=0;s.os_bpc=8;s.nv_bpc=2;
            }
        }
        if(fault=="already-rgb8-after-hdr"&&sets_hdr){s.os_encoding=s.nv_format=s.nv_colorimetry=s.nv_range=0;s.os_bpc=8;s.nv_bpc=2;}
        return s;
    }
};
int main(){
    struct Test{const char* name;Failure expected;unsigned h,w,c;uint64_t deadline;};
    Test cases[]={
        {"nominal",Failure::none,1,0,1,15000},
        {"initial-not-hdr",Failure::baseline_unqualified,0,0,0,15000},
        {"windows-api-failed",Failure::windows_set_failed,1,0,0,15000},
        {"hdr-success-readback-delayed",Failure::none,1,0,1,15000},
        {"hdr-driver-owner",Failure::hdr_release_timeout,1,0,0,15000},
        {"wcg-still-active",Failure::none,1,1,1,15000},
        {"wcg-delayed",Failure::none,1,1,1,15000},
        {"wcg-api-failed",Failure::wcg_set_failed,1,1,0,15000},
        {"wcg-never-off",Failure::wcg_release_timeout,1,1,0,15000},
        {"wcg-target-drift",Failure::target_changed,1,1,0,15000},
        {"wcg-mode-unexplained",Failure::hdr_release_timeout,1,0,0,15000},
        {"wcg-unsupported",Failure::hdr_release_timeout,1,0,0,15000},
        {"wcg-delayed",Failure::deadline,1,1,0,300},
        {"color-api-failed",Failure::color_set_failed,1,0,1,15000},
        {"color-success-readback-delayed",Failure::none,1,0,1,15000},
        {"color-success-never-applied",Failure::rgb8_timeout,1,0,1,15000},
        {"identity-drift",Failure::target_changed,1,0,0,15000},
        {"refresh30-drift",Failure::timing_changed,1,0,0,15000},
        {"refresh60-drift",Failure::timing_changed,1,0,0,15000},
        {"hdmi-transient",Failure::none,1,0,1,15000},
        {"hdr-success-readback-delayed",Failure::deadline,1,0,0,300},
        {"already-rgb8-after-hdr",Failure::none,1,0,0,15000},
        {"nominal",Failure::deadline,0,0,0,0},
        {"rgb8-hdr-baseline",Failure::none,1,0,0,15000},
        {"rgb8-driver-owner",Failure::hdr_release_timeout,1,0,0,15000},
        {"42212-baseline",Failure::none,1,0,1,15000},
    };
    for(const auto&c:cases){Sim m(c.name);auto r=prepare(m,m.now()+c.deadline);
        if(r.failure!=c.expected||m.sets_hdr!=c.h||m.sets_wcg!=c.w||m.sets_color!=c.c||(c.expected==Failure::none)!=r.ok()){
            fprintf(stderr,"FAIL %s fail=%u hdr=%u wcg=%u color=%u reads=%u\n",c.name,(unsigned)r.failure,m.sets_hdr,m.sets_wcg,m.sets_color,r.reads);return 1;}
        printf("PASS %s phase=%u failure=%u set_hdr=%u set_wcg=%u set_color=%u reads=%u elapsed=%llu\n",c.name,(unsigned)r.phase,(unsigned)r.failure,m.sets_hdr,m.sets_wcg,m.sets_color,r.reads,(unsigned long long)r.elapsed);
    }
    {Sim m("wcg-delayed");auto r=prepare(m,m.now()+10000,false);
        if(!r.ok()||!is_sdr(r.last)||m.sets_hdr!=1||m.sets_wcg!=1||m.sets_color!=0)return 2;
        puts("PASS WCG-only stops at SDR without ColorControl");
    }
    {Sim m("wcg-never-off");auto r=prepare(m,m.now()+10000,false);
        if(r.ok()||r.failure!=Failure::wcg_release_timeout||m.sets_hdr!=1||m.sets_wcg!=1||m.sets_color!=0)return 3;
        puts("PASS WCG-only never applies ColorControl after timeout");
    }
    printf("%zu prepare cases plus 2 WCG-only passed\n",sizeof(cases)/sizeof(cases[0]));return 0;
}
