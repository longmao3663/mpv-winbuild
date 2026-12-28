// SPDX-License-Identifier: GPL-2.0-or-later
#include "tvled-v8-recovery-mock.h"
#include <cstdlib>
using namespace tvled_v8;
using namespace tvled_v8::recovery;
using namespace tvled_v8::mock;
int main(){
    int n=0;
    auto check=[&](bool v,const char* why){if(!v){std::fprintf(stderr,"FAILED: %s\n",why);std::exit(1);}++n;};
    for(const char*s:{"hdr","sdr","residual-mode7","unknown-get","foreign-lease","late-no-signal","lost-owner","unknown-then-visible"})
        check(scenario(s,false),s);
    for(int fault=0;fault<20;++fault){
        auto orig=hdr(100);auto s=dv(297,7,true);Proof p{};p.now=300;p.nonce=12;p.actor_id=45;p.owned_lease=9;
        p.authenticated=p.owner_alive=p.sentinel_alive=p.renderer_stopped=p.independent=p.set7_intent=true;
        Rehearsal r;auto d=r.begin(orig,Tx{12,45,46,9,15000},100);
        check(d.intent==Intent::quiesce_renderer,"begin");
        switch(fault){
            case 0:p.nonce=10;break;case 1:p.authenticated=false;break;
            case 2:p.owner_alive=false;break;case 3:p.actor_id=47;break;
            case 4:p.sentinel_alive=false;break;case 5:s.stable_target=false;break;
            case 6:s.hdr.status=-1;break;case 7:s.output.value.reset();break;
            case 8:s.windows.status=31;break;case 9:s.timing.status=-4;break;
            case 10:s.os_timing.value->width=1920;break;case 11:s.identity.value->target_id=2;break;
            case 12:s.timing.value->status_bits=0x12341b00;break;case 13:p.set7_intent=false;break;
            case 14:p.renderer_stopped=false;break;case 15:p.independent=false;break;
            case 16:s.end_ms=99;break;case 17:p.now=15000;break;
            case 18:p.actor=Actor::sentinel;p.actor_id=46;p.transferred=true;break;
            case 19:s.color.value.reset();break;
        }
        d=r.step(s,p);check(d.phase==Phase::manual&&d.intent==Intent::none,"fail closed");
        d=r.begin(orig,Tx{12,45,46,9,15000},100);check(d.phase==Phase::manual&&d.intent==Intent::none,"no rearm");
    }
    auto check_neutral=[](int field){auto s=neutral(100);auto& h=*s.hdr.value;
        if(field==1)h.format=1;
        if(field==2)h.range=1;
        if(field==3)h.bpc=4;
        return neutral_wire(s);};
    check(check_neutral(0),"neutral all color getters agree");
    for(int i=1;i<=3;++i)check(!check_neutral(i),"neutral conflicting legacy color fields");
    check(!Decision::physical_output_enabled,"offline");
    std::printf("recovery checks: %d PASS; no hardware API\n",n);
}
