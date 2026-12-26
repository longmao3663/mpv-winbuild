#include "tvled-restore-contract.h"
#include <string>
#include <cstdio>
using namespace tvled_restore;
struct Sim:Ops{
    std::string fault;uint64_t t=100,th=0,tw=0,tc=0;
    unsigned h=0,w=0,g=0,c=0;bool flag=true;bool saved_wcg=true;
    explicit Sim(const char*f):fault(f){}
    uint64_t now()override{return t;}
    void sleep(unsigned ms)override{t+=ms;}
    int32_t hdr_on()override{h++;th=t;return fault=="hdr-api"?87:0;}
    int32_t wcg(bool value)override{w++;tw=t;flag=value;return (fault=="wcg-api"||fault=="probe-wcg-api")?50:0;}
    int32_t timing()override{g++;return fault=="timing-api"?87:0;}
    int32_t color()override{c++;tc=t;return fault=="color-api"?-1:0;}
    Observation read()override{
        Observation a{};a.health=Health::valid;
        if(fault=="target-drift"||(fault=="target-during-wcg"&&w)){a.health=Health::different_target;return a;}
        a.hdr_on=h!=0&&fault!="hdr-stuck"&&!(fault=="hdr-delayed"&&t-th<450);
        if(fault=="exact-initial"||fault=="initial-wcg-false")a.hdr_on=true;
        a.mode=a.hdr_on?2:0;a.nv_mode=a.hdr_on?2:(fault=="stuck-mode7"?7:0);
        a.wcg_enabled=w&&flag&&!(fault=="wcg-delayed"&&t-tw<400)&&fault!="wcg-stuck"&&fault!="wcg-api"&&fault!="probe-wcg-api";
        if(!a.hdr_on&&fault.rfind("probe-",0)==0&&a.wcg_enabled)a.mode=1;
        if(fault=="exact-initial")a.wcg_enabled=true;
        if(fault=="wcg-breaks-hdr"&&w){a.hdr_on=false;a.mode=1;a.nv_mode=0;}
        a.timing_match=fault!="timing-api"&&fault!="timing-drift"&&fault!="timing-stuck";
        if(g&&fault!="timing-stuck")a.timing_match=true;
        a.color_match=(c&&fault!="color-stuck"&&!(fault=="color-delayed"&&t-tc<300))||fault=="exact-initial"||fault=="initial-wcg-false";
        if(fault=="late-color-competition"&&c&&t-tc>=200)a.color_match=false;
        a.metadata_match=fault!="metadata-drift";
        return a;
    }
};
int main(){
    struct T{const char* name;bool initial_wcg;Failure f;unsigned h,w,g,c;};
    T tests[]={
        {"nominal",1,Failure::none,1,1,0,1},{"exact-initial",1,Failure::none,0,0,0,0},{"initial-wcg-false",0,Failure::none,0,0,0,0},
        {"hdr-api",1,Failure::hdr_api,1,0,0,0},{"hdr-stuck",1,Failure::hdr_unconfirmed,1,0,0,0},{"hdr-delayed",1,Failure::none,1,1,0,1},
        {"wcg-api",1,Failure::wcg_api,1,1,0,1},{"wcg-stuck",1,Failure::wcg_unconfirmed,1,1,0,1},
        {"wcg-delayed",1,Failure::none,1,1,0,1},{"wcg-breaks-hdr",1,Failure::wcg_unconfirmed,1,1,0,0},
        {"timing-api",1,Failure::timing_unconfirmed,0,0,0,0},{"timing-drift",1,Failure::timing_unconfirmed,0,0,0,0},{"timing-stuck",1,Failure::timing_unconfirmed,0,0,0,0},{"stuck-mode7",1,Failure::mode_not_off,0,0,0,0},
        {"color-api",1,Failure::color_api,1,1,0,1},{"color-delayed",1,Failure::none,1,1,0,1},{"color-stuck",1,Failure::color_unconfirmed,1,1,0,1},
        {"metadata-drift",1,Failure::metadata_unconfirmed,1,1,0,1},{"target-drift",1,Failure::target_changed,0,0,0,0},
        {"target-during-wcg",1,Failure::target_changed,1,1,0,0},{"late-color-competition",1,Failure::unstable,1,1,0,1},
    };
    for(const auto& x:tests){Sim s(x.name);auto r=restore(s,x.initial_wcg,10000);
        if(r.failure!=x.f||s.h!=x.h||s.w!=x.w||s.g!=x.g||s.c!=x.c||r.exact!=(x.f==Failure::none)||
           (x.f==Failure::metadata_unconfirmed&&!r.wire_restored)){
            printf("FAIL %s stage=%u reason=%u sets=%u/%u/%u/%u\n",x.name,(unsigned)r.phase,(unsigned)r.failure,s.h,s.w,s.g,s.c);return 1;}
        printf("PASS %s stage=%u reason=%u sets=%u/%u/%u/%u wire=%u exact=%u\n",x.name,(unsigned)r.phase,(unsigned)r.failure,s.h,s.w,s.g,s.c,r.wire_restored,r.exact);
    }
    if(!may_offer_relock(true,true,true,false,true)||may_offer_relock(true,true,false,false,true)||
       may_offer_relock(true,false,true,false,true)||may_offer_relock(true,true,true,true,true)||
       may_offer_relock(false,true,true,false,true)||may_offer_relock(true,true,true,false,false))return 2;
    {Sim m("probe-normal");auto r=restore(m,true,10000,true);
        if(!r.exact||m.w!=1||m.h!=1||m.tw>m.th||!r.wire_restored)return 3;puts("PASS WCG-before-HDR probe rollback");}
    {Sim m("probe-wcg-api");auto r=restore(m,true,10000,true);
        if(r.exact||r.failure!=Failure::wcg_api||m.w!=1||m.h!=1||m.c!=1||m.tw>m.th||!r.wire_restored)return 4;puts("PASS probe WCG restore rejected; HDR and wire restored once");}
    puts("21 restore + 2 probe restore + 6 explicit relock admission assertions passed");return 0;
}
