#include "tvled-lab-baseline.h"
#include "tvled-restore-contract.h"
#include <cstdio>
#include <string>
using namespace tvled_lab;
using namespace tvled_restore;
static Profile old_profile(){
    Profile p{};p.identity=p.qualified=p.hdr_active=p.hdr_user=p.wcg_supported=p.wcg_user=p.fixed_4k24=p.hdr_mode_2=true;
    p.bt2020_422_limited_12=true;return p;
}
static Profile new_profile(){
    auto p=old_profile();p.wcg_user=p.bt2020_422_limited_12=false;p.bt2020_rgb_full_8=true;return p;
}
static bool check(bool ok,const char* name){printf("%s %s\n",ok?"PASS":"FAIL",name);return ok;}
struct Colors{
    uint32_t fmt,bpc,range,colorimetry,policy,depth;
    bool operator==(const Colors& o)const{return fmt==o.fmt&&bpc==o.bpc&&range==o.range&&colorimetry==o.colorimetry&&policy==o.policy&&depth==o.depth;}
};
static constexpr Colors neutral{0,8,0,0,0,0};
static constexpr Colors rgb{0,8,0,8,0,0};
static constexpr Colors y422{1,12,1,9,0,0};
struct Sim:Ops{
    Baseline base;Colors original,actual=neutral;
    bool initial_wcg,wcg_flag=false,hdr=false,identity=true,timing_fixed=true,own_hdr=true,own_wire=false,
        automatic_color=false,metadata=true,mode7=false;
    unsigned h=0,w=0,g=0,c=0,sets=0;
    uint64_t ticks=100;explicit Sim(Baseline p):base(p),original(p==Baseline::hdr_rgb8_wcg_off?rgb:y422),
        initial_wcg(p==Baseline::hdr_42212_wcg_on),own_wire(initial_wcg){}
    uint64_t now()override{return ticks;} void sleep(unsigned ms)override{ticks+=ms;}
    Observation read()override{
        Observation o{};o.health=identity?Health::valid:Health::different_target;
        o.hdr_on=hdr;o.mode=hdr?2:(wcg_flag?1:0);o.nv_mode=mode7?7:hdr?2:0;
        o.wcg_enabled=wcg_flag;o.timing_match=timing_fixed;o.color_match=actual==original;
        o.metadata_match=metadata&&o.color_match&&wcg_flag==initial_wcg&&hdr;
        return o;
    }
    int32_t hdr_on()override{++h;if(!own_hdr||!identity||!timing_fixed||mode7)return -1;hdr=true;if(automatic_color)actual=original;return 0;}
    int32_t wcg(bool enabled)override{++w;if(!initial_wcg||!enabled)return -1;wcg_flag=enabled;return 0;}
    int32_t timing()override{++g;return -1;}
    int32_t color()override{
        ++c;const auto a=wire_action(base,identity&&timing_fixed,hdr&&(wcg_flag==initial_wcg),actual==neutral,
                                  actual==original,own_hdr,own_wire);
        if(a==WireAction::blocked)return -1;
        if(a==WireAction::restore){++sets;actual=original;}
        return 0;
    }
    bool exact()const{return actual==original&&hdr&&wcg_flag==initial_wcg&&identity&&timing_fixed&&!mode7&&metadata;}
};
int main(){
    unsigned count=0;
#define CHECK(ok,name) do{++count;if(!check((ok),(name)))return 1;}while(0)
    auto old=old_profile(),now=new_profile();
    CHECK(classify(old)==Baseline::hdr_42212_wcg_on,"old WCG on 42212 limited");
    CHECK(classify(now)==Baseline::hdr_rgb8_wcg_off,"current RGB8 full WCG off");
    {auto p=now;p.identity=false;CHECK(classify(p)==Baseline::blocked,"foreign target denied");}
    {auto p=now;p.qualified=false;CHECK(classify(p)==Baseline::blocked,"unknown API or policy denied");}
    {auto p=now;p.hdr_active=false;CHECK(classify(p)==Baseline::blocked,"inactive HDR denied");}
    {auto p=now;p.hdr_user=false;CHECK(classify(p)==Baseline::blocked,"unowned HDR denied");}
    {auto p=now;p.wcg_supported=false;CHECK(classify(p)==Baseline::blocked,"unknown WCG denied");}
    {auto p=now;p.wcg_user=true;CHECK(classify(p)==Baseline::blocked,"RGB8 WCG enabled not approved");}
    {auto p=old;p.wcg_user=false;CHECK(classify(p)==Baseline::blocked,"42212 WCG disabled not approved");}
    {auto p=old;p.bt2020_422_limited_12=false;CHECK(classify(p)==Baseline::blocked,"42210 or unknown format not approved");}
    {auto p=now;p.bt2020_rgb_full_8=false;CHECK(classify(p)==Baseline::blocked,"unknown RGB range/depth/color not approved");}
    {auto p=now;p.fixed_4k24=false;CHECK(classify(p)==Baseline::blocked,"non-lab timing not approved");}
    {auto p=now;p.hdr_mode_2=false;CHECK(classify(p)==Baseline::blocked,"already DV / unknown transport denied");}
    {auto p=now;p.bt2020_422_limited_12=true;CHECK(classify(p)==Baseline::blocked,"ambiguous format denied");}
    {Sim s(classify(old));auto r=restore(s,true,10000,true);
        CHECK(r.exact&&s.exact()&&s.h==1&&s.w==1&&s.g==0&&s.c==1&&s.sets==1,"old 42212 snapshot reverse WCG/HDR/wire");}
    {Sim s(classify(now));s.automatic_color=true;auto r=restore(s,false,10000,true);
        CHECK(r.exact&&s.exact()&&s.h==1&&s.w==0&&s.g==0&&s.c==0&&s.sets==0,"RGB8 implicit HDR restores color: no WCG/ColorControl");}
    {Sim s(classify(now));auto r=restore(s,false,10000,true);
        CHECK(r.exact&&s.exact()&&s.h==1&&s.w==0&&s.g==0&&s.c==1&&s.sets==1,"RGB8 carrier colorimetry remains after HDR2: restore only exact known owned side effect");}
    {Sim s(classify(now));s.actual=Colors{2,10,0,1,0,0};auto r=restore(s,false,10000,true);
        CHECK(!r.exact&&r.failure==Failure::color_api&&s.sets==0&&s.w==0,"RGB8 unknown competing format: no color setter");}
    {Sim s(classify(now));s.hdr=true;s.own_hdr=false;auto r=restore(s,false,10000,true);
        CHECK(!r.exact&&r.failure==Failure::color_api&&s.h==0&&s.sets==0,"RGB8 without journal ownership: no color setter");}
    {Sim s(classify(now));s.mode7=true;auto r=restore(s,false,10000,true);
        CHECK(!r.exact&&r.failure==Failure::mode_not_off&&s.h==0&&s.w==0&&s.sets==0,"RGB8 mode7 remains: no HDR/WCG/ColorControl");}
    {Sim s(classify(now));s.timing_fixed=false;auto r=restore(s,false,10000,true);
        CHECK(!r.exact&&r.failure==Failure::timing_unconfirmed&&s.h==0&&s.g==0&&s.sets==0,"RGB8 changed timing: no setters");}
    {Sim s(classify(now));s.identity=false;auto r=restore(s,false,10000,true);
        CHECK(!r.exact&&r.failure==Failure::target_changed&&s.h==0&&s.w==0&&s.sets==0,"RGB8 changed target: no setters");}
    {Sim s(classify(now));s.automatic_color=true;s.metadata=false;auto r=restore(s,false,10000,true);
        CHECK(!r.exact&&r.failure==Failure::metadata_unconfirmed&&s.w==0&&s.c==0&&s.sets==0,"RGB8 HDR metadata mismatch: no redundant color rewrite");}
    CHECK(wire_action(classify(now),true,true,false,true,true,false)==WireAction::wait,"already exact user color: wait-only for HDR packet");
    CHECK(wire_action(classify(now),false,true,true,false,true,false)==WireAction::blocked,"wire rollback cannot bypass identity");
    CHECK(wire_action(classify(now),true,false,true,false,true,false)==WireAction::blocked,"wire rollback cannot bypass OFF/HDR2");
    printf("%u lab baseline and exact owned rollback cases passed\n",count);return 0;
}
