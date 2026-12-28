#include "tvled-mode-contract.h"
#include <cstdio>
#include <string>
using namespace tvled_mode;
static Observation good(){
    Observation s;s.captured=s.identity_known=s.identity_match=s.target_qualifies=s.timing_match=true;
    s.dc=s.adv=s.nv_hdr=s.nv_color=0;s.current_mode=7;s.current_advanced_mode=0;
    s.os_encoding=0;s.os_bpc=8;s.color_format=0;s.colorimetry=0;s.color_range=0;s.color_bpc=2;s.hdr_format=0;s.hdr_range=0;s.hdr_bpc=2;
    return s;
}
struct Sim:Ops {
    std::string name;uint64_t t=100;
    explicit Sim(const char*n):name(n){}
    uint64_t now()override{return t;}
    void sleep(uint32_t ms)override{t+=ms;}
    Observation read()override{
        auto s=good();auto elapsed=t-100;
        if(name=="colorimetry-delay"&&elapsed<300)s.colorimetry=8;
        if(name=="hdr-packet-delay"&&elapsed<200){s.hdr_format=255;s.hdr_bpc=0;}
        if(name=="windows-depth-delay"&&elapsed<400)s.os_bpc=10;
        if(name=="mode-delay"&&elapsed<250)s.current_mode=0;
        if(name=="transient-GET"&&elapsed<150){s.captured=false;s.identity_known=false;s.nv_hdr=-1;}
        if(name=="identity"){s.identity_match=false;}
        if(name=="timing"){s.timing_match=false;s.timing_diff=32;}
        if(name=="WCG-external")s.wcg_user=true;
        if(name=="HDR-external")s.hdr_user=true;
        if(name=="mode-other")s.current_mode=2;
        if(name=="format-stuck")s.color_format=1;
        if(name=="range-stuck")s.hdr_range=1;
        if(name=="OS-encoding-stuck")s.os_encoding=2;
        if(name=="qualification-lost"&&elapsed>=50&&elapsed<250)s.colorimetry=8;
        return s;
    }
};
int main(){
    struct T{const char*name;bool ok,fatal;uint32_t mask;uint64_t min_time;};
    T cases[]={
        {"nominal",true,false,0,100},
        {"colorimetry-delay",true,false,colorimetry,400},
        {"hdr-packet-delay",true,false,hdr_format|hdr_bpc,300},
        {"windows-depth-delay",true,false,os_bpc,500},
        {"mode-delay",true,false,hdr_mode,350},
        {"transient-GET",true,false,capture|identity|nv_hdr_api,250},
        {"identity",false,true,identity,0},{"timing",false,true,timing,0},
        {"WCG-external",false,true,wcg_enabled,0},{"HDR-external",false,true,hdr_enabled,0},
        {"mode-other",false,true,hdr_mode,0},{"format-stuck",false,false,color_format,2000},
        {"range-stuck",false,false,hdr_range,2000},{"OS-encoding-stuck",false,false,os_encoding,2000},
        {"qualification-lost",true,false,colorimetry,350},
    };
    for(auto x:cases){Sim s(x.name);auto r=await_mode7(s,5000);
        if(r.exact!=x.ok||r.fatal!=x.fatal||(r.ever_mask&x.mask)!=x.mask||r.elapsed<x.min_time||
           (x.ok&&(r.last_mask!=0||r.stable<2))||(!x.ok&&!x.fatal&&!r.timed_out)){
            printf("FAIL %s exact=%u fatal=%u mask=%08X elapsed=%llu\n",x.name,r.exact,r.fatal,r.ever_mask,(unsigned long long)r.elapsed);return 1;}
        printf("PASS %s exact=%u fatal=%u mask=%08X elapsed=%llu\n",x.name,r.exact,r.fatal,r.ever_mask,(unsigned long long)r.elapsed);
    }
    {Sim s("nominal");auto r=await_mode7(s,199);if(r.exact||!r.timed_out)return 2;}
    {auto o=good();o.colorimetry=8;o.hdr_bpc=0;
        if(evaluate(o,7)==0||!may_disarm_mode7(o)||verified_disarmed(o))return 3;
        o.current_mode=0;if(!verified_disarmed(o)||may_disarm_mode7(o))return 4;
        o.identity_match=false;if(verified_disarmed(o)||may_disarm_mode7(o))return 5;}
    struct Off:Ops {
        unsigned i=0;uint64_t t=0;uint32_t modes[5]={7,7,0,0,0};bool wrong=false,flap=false;
        uint64_t now()override{return t;}void sleep(uint32_t n)override{t+=n;}
        Observation read()override{auto s=good();s.current_mode=modes[std::min(i,4u)];s.colorimetry=8;
            if(wrong&&i==1)s.identity_match=false;if(flap)s.current_mode=(i%2?0:2);++i;return s;}
    };
    {Off o;auto r=await_off(o,3000);if(!r.exact||r.elapsed<200||r.stable<2)return 6;}
    {Off o;o.wrong=true;auto r=await_off(o,3000);if(r.exact||!r.fatal)return 7;}
    {Off o;o.flap=true;auto r=await_off(o,3000);if(r.exact||!r.timed_out)return 8;}
    {Off o;for(auto& m:o.modes)m=7;auto r=await_off(o,3000);if(r.exact||!r.timed_out||r.elapsed>1500)return 9;}
    {Off o;o.modes[0]=3;auto r=await_off(o,3000);if(r.exact||!r.fatal)return 10;}
    {auto o=good();o.timing_diff=32;if(!evaluate(o,7)||may_disarm_mode7(o))return 11;}
    {auto o=good();o.limited_policy=true;if(may_disarm_mode7(o))return 12;}
    struct Film:Ops {
        uint64_t t=0;uint32_t cc=8;bool flap=false,wrong_format=false;
        uint64_t now()override{return t;}void sleep(uint32_t ms)override{t+=ms;}
        Observation read()override{auto s=good();s.colorimetry=flap?((t/50)%2?0:8):cc;
            if(wrong_format)s.color_format=1;return s;}
    };
    {Film s;auto r=await_mode7(s,3000,true);if(!r.exact||r.last.colorimetry!=8||r.elapsed<100)return 13;}
    {Film s;auto r=await_mode7(s,3000);if(r.exact||r.last_mask!=colorimetry)return 14;}
    {Film s;s.flap=true;auto r=await_mode7(s,3000,true);if(r.exact||!r.timed_out)return 15;}
    {Film s;s.cc=9;auto r=await_mode7(s,3000,true);if(r.exact||r.last_mask!=colorimetry)return 16;}
    {Film s;s.wrong_format=true;auto r=await_mode7(s,3000,true);if(r.exact||r.last_mask!=color_format)return 17;}
    {Film s;s.cc=0;auto r=await_mode7(s,3000,true);if(!r.exact||r.last.colorimetry!=0||r.elapsed<100)return 18;}
    {auto s=good();s.current_mode=0;s.colorimetry=8;if(evaluate(s,0,true)!=colorimetry)return 19;}

    {Film s;auto r=await_regrant(s,1500,8);if(!r.exact||r.elapsed<300||r.last.colorimetry!=8)return 20;}
    {Film s;s.cc=0;auto r=await_regrant(s,1500,0);if(!r.exact||r.elapsed<300||r.last.colorimetry!=0)return 21;}
    {Film s;s.flap=true;auto r=await_regrant(s,1500,8);if(r.exact||!r.fatal)return 22;}
    {Film s;s.wrong_format=true;auto r=await_regrant(s,1500,8);if(r.exact||!r.fatal)return 23;}
    {Film s;auto r=await_regrant(s,299,8);if(r.exact||!r.timed_out)return 24;}
    {Film s;auto r=await_regrant(s,1500,9);if(r.exact||!r.fatal)return 25;}
    {Film s;auto r=await_mode7(s,1500,true,300);if(!r.exact||r.elapsed<300)return 26;}
    puts("V77 stable initial/read-only regrant, wrong format/CC, flap and deadline passed 7/7");
    puts("V7.5 film-only CC0/8 stable binding positive/negative tests: 7/7");
    puts("7 independent OFF/ownership-input and partial-format scenarios passed");
    printf("%zu mode readback tests + deadline and recovery-only predicates passed\n",sizeof(cases)/sizeof(cases[0]));return 0;
}
