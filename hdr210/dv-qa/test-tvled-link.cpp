// No Windows/NVAPI headers, setters, or carrier. Build as C++17.
#include "tvled-link-contract.h"
#include <array>
#include <charconv>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>
using namespace tvled_v8;
using namespace tvled_v8::link;
namespace {
int count=0,failed=0;
void check(bool value,const char* name){++count;if(!value){std::cerr<<"FAIL "<<name<<"\n";++failed;}}
template<class T> Reading<T> ok(T value){return {0,value};}
HdmiLinkState example(bool tagged) {
    HdmiLinkState s{};
    s.stable_target=true; s.begin_ms=tagged?1001:900; s.end_ms=tagged?1010:950;
    s.identity=ok(LinkIdentity{1,2,1,1,11,true,"display","target"});
    s.windows=ok(WindowsLink{false,false,true,true,false,0,0,8});
    s.hdr=ok(HdrRead{tagged?7u:0u,0,0,2}); s.output=ok(0u); s.color=ok(ColorRead{0,0,tagged?8u:0u,2,0,0});
    s.vrr=ok(VrrRead{}); s.avi=ok(AviRead{0,0,3,6,2,0,0,0,0});
    LinkTiming t{};t.width=3840;t.height=2160;t.total_width=5500;t.total_height=2250;
    t.hfront=1276;t.vfront=8;t.hsync=88;t.vsync=10;t.pclk_10khz=29670;t.rr_millihz=23976;
    t.logical_rr=24;t.aspect=0x100009;t.repetition=1;t.status_bits=tagged?0x57401b00:0x17401b03;
    s.timing=ok(t); OsTiming os{};os.width=t.width;os.height=t.height;os.total_width=t.total_width;
    os.total_height=t.total_height;os.refresh_num=24000;os.refresh_den=1001;os.pclk_hz=296700000;
    os.desktop_width=3840;os.desktop_height=2160;os.desktop_pixel_format=4;
    os.path_technology=5;os.rotation=os.scaling=os.scanline=1;os.path_num=23976;os.path_den=1000;
    os.hfreq_num=296700000;os.hfreq_den=5500;
    s.os_timing=ok(os);return s;
}
FirstFrameProof proof(){
    FirstFrameProof p{};p.grant={7,0,11,12,1000,8};p.first=p.second=p.grant;
    p.first.observed_ms=1010;p.second.observed_ms=1120;p.now_ms=1200;p.lease_expires_ms=1500;
    p.reference_target_qualified=p.timing_lease_owned=p.guardian_alive=p.owner_alive=true;
    p.ready_authenticated=p.same_adapter_fse=p.exact_coverage=p.clean_carrier=p.locked_stop_clear=true;
    p.bl_present=p.el_present=p.el_pair_confirmed=p.same_frame_rpu=p.gpu_ready=p.pts_known=true;
    p.bl_pts=p.el_pts=p.rpu_pts=100000;return p;
}
const char* name(LinkClass x){switch(x){case LinkClass::unknown:return "unknown";case LinkClass::residual7:return "residual7";
case LinkClass::tagged7:return "tagged7";case LinkClass::ordinary0:return "ordinary0";case LinkClass::tagged0:return "tagged0";
case LinkClass::hdr2:return "hdr2";case LinkClass::disagreement:return "disagreement";}return "invalid";}
int selftest(){
    const auto base=example(false),a=example(true);
    auto b=a;b.begin_ms=1110;b.end_ms=1120;
    auto p=proof();
    check(p.trial.plan(base,p.grant,true) && p.trial.observe_trial(a,p.grant),"establish owned mock timing");
    {auto lease=p.trial;auto foreign=p.grant;++foreign.owner;auto neutral_tag=a;neutral_tag.hdr.value->mode=0;neutral_tag.begin_ms=1201;neutral_tag.end_ms=1210;
     auto restored=base;restored.begin_ms=1211;restored.end_ms=1220;
     check(!lease.request_mock_revoke(a,p.grant,true),"NV7 blocks mock revoke");
     check(!lease.request_mock_revoke(neutral_tag,p.grant,true),"NV0 CC8 still blocks revoke");
     neutral_tag.color.value->colorimetry=0;
     neutral_tag.avi.value->extended_colorimetry=0;
     check(!lease.request_mock_revoke(neutral_tag,foreign,true),"foreign cannot revoke");
     check(!lease.request_mock_revoke(neutral_tag,p.grant,false),"must quiesce");
     check(lease.request_mock_revoke(neutral_tag,p.grant,true),"revoke own after OFF");
     check(!lease.observe_reverted(neutral_tag,p.grant),"tag persists");
     check(!lease.observe_reverted(base,p.grant),"cannot claim restore from pre-entry snapshot");
     check(lease.observe_reverted(restored,p.grant) && !lease.permits_mock_play(a,p.grant),"release witnessed once");
     check(!lease.plan(base,p.grant,true),"do not reuse a completed lease");}
    {MockTimingLease foreign;check(!foreign.plan(a,p.grant,true),"cannot own pre-existing tagged timing");}
    check(evaluate_first_frame(base,a,b,p).mock_admissible(),"complete anchored reference");
    static_assert(!FirstFrameDecision::physical_output_enabled,"V8 software-only, no live permission");
    auto deny=[&](auto mut,const char* n){auto x=b;mut(x);check(!evaluate_first_frame(base,a,x,p).mock_admissible(),n);};
    auto denyP=[&](auto mut,const char* n){auto x=p;mut(x);check(!evaluate_first_frame(base,a,b,x).mock_admissible(),n);};
    deny([](auto& x){x.timing.value->width=1920;},"other resolution");
    deny([](auto& x){x.timing.value->status_bits=0x17401b03;},"ordinary timing");
    deny([](auto& x){x.timing.value->status_bits=0x47401b00;},"lowword collision");
    deny([](auto& x){x.timing.value->hfront++;},"porch");
    deny([](auto& x){x.timing.value->flags=1;},"flags");
    deny([](auto& x){x.timing.value->aspect=0;},"timing receipt aspect");
    deny([](auto& x){x.timing.value->pclk_10khz++;},"pclk");
    deny([](auto& x){x.hdr.status=-1; x.hdr.value=HdrRead{};},"failure not default zero");
    deny([](auto& x){x.hdr.value.reset();},"payload missing");
    deny([](auto& x){x.hdr.value->format=1;},"HDR format vs independent CC");
    deny([](auto& x){x.output.value=1;},"output inconsistency");
    deny([](auto& x){x.avi.status=-121;},"AVI unknown");
    deny([](auto& x){x.color.value->colorimetry=0;},"CC drift");
    deny([](auto& x){x.vrr.value->in_mode=true;},"VRR active");
    deny([](auto& x){x.windows.value->wcg_user=true;},"wide color desktop");
    deny([](auto& x){x.windows.value->limited_by_policy=true;},"color policy");
    deny([](auto& x){x.os_timing.value->refresh_num=24;x.os_timing.value->refresh_den=1;},"24 vs 23.976");
    deny([](auto& x){x.os_timing.value->pclk_hz+=1000;},"windows signal");
    deny([](auto& x){x.identity.value->nv_id++;},"foreign display");
    deny([](auto& x){x.stable_target=false;},"target changed during GET");
    deny([](auto& x){x.begin_ms=990;},"overlap or replay");
    denyP([](auto& x){x.second.generation++;},"grant generation");
    denyP([](auto& x){x.now_ms=x.lease_expires_ms;},"lease elapsed");
    denyP([](auto& x){x.first.owner++;},"foreign owner");
    denyP([](auto& x){x.clean_carrier=false;},"overlay");
    denyP([](auto& x){x.same_adapter_fse=false;},"no FSE");
    denyP([](auto& x){x.rpu_pts++;},"RPU/PTS mismatch");
    denyP([](auto& x){x.locked_stop_clear=false;},"STOP latched");
    denyP([](auto& x){x.guardian_alive=false;},"sentinel lost");
    denyP([](auto& x){x.ready_authenticated=false;},"foreign READY");
    denyP([](auto& x){x.timing_lease_owned=false;},"timing not owned");
    auto badbase=base;badbase.color.value->range=1;check(!evaluate_first_frame(badbase,a,b,p).mock_admissible(),"limited baseline");
    deny([](auto& x){x.timing.value->hborder++;},"border");deny([](auto& x){x.avi.value->pixel_repeat=1;},"avi repeat");
    deny([](auto& x){x.os_timing.value->scaling=2;},"no 1 to 1");
    deny([](auto& x){x.vrr.value->requested=true;},"pending VRR");
    auto z=a;z.hdr.value->mode=0;check(classify_link(z)==LinkClass::tagged0,"NV0 still tagged");
    z=base;z.hdr.value->mode=7;check(classify_link(z)==LinkClass::residual7,"NV7 ordinary");
    z.hdr.status=-1;z.hdr.value->mode=0;check(classify_link(z)==LinkClass::unknown,"GET error not neutral");
    auto c=a, e=b;auto q=p;c.color.value->colorimetry=e.color.value->colorimetry=0;
    c.avi.value->extended_colorimetry=e.avi.value->extended_colorimetry=0;
    q.grant.cc=q.first.cc=q.second.cc=0;
    check(!evaluate_first_frame(base,c,e,q).mock_admissible(),"cannot relabel an active permit to another CC");
    q.trial=MockTimingLease{};
    check(q.trial.plan(base,q.grant,true) && q.trial.observe_trial(c,q.grant) &&
        evaluate_first_frame(base,c,e,q).mock_admissible(),"CC0 separate locked grant");
    auto old=base;old.begin_ms--;old.end_ms--;
    check(!evaluate_first_frame(old,a,b,p).mock_admissible(),"different pre-tag baseline receipt");
    denyP([](auto& x){x.grant.observed_ms--;}, "cannot retime an acquired grant");
    std::cout<<"link_unit="<<count<<" failed="<<failed<<" physical_output_enabled=false\n";return failed?1:0;
}
// Fields: hdr_status/mode/format/range/bpc, output, timing width height totals,
// hfront vfront hsync vsync borders polarities interlaced pclk10 rr1000 statusbits.
// '?' is absent. Never mark a partially present timing tuple known.
int replay(){
    std::string ln;size_t rows=0;
    while(std::getline(std::cin,ln)){std::istringstream is(ln);std::string event,word;
        if(!(is>>event)||event.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_")!=std::string::npos)return 2;
        std::vector<std::optional<int64_t>> f;
        while(is>>word){if(word=="?"){f.push_back({});continue;}int64_t n=0;
            const auto* e=word.data()+word.size();auto v=std::from_chars(word.data(),e,n);
            if(v.ec!=std::errc{}||v.ptr!=e||n<INT32_MIN||n>UINT32_MAX)return 2;
            f.push_back(n);}
        if(f.size()!=22)return 2;
        auto all=[&](unsigned a,unsigned z){for(;a<=z;++a)if(!f[a]||*f[a]<0)return false;return true;};
        HdmiLinkState s{};
        if(f[0])s.hdr.status=int(*f[0]);
        if(f[0] && *f[0]==0 && all(1,4))s.hdr.value=HdrRead{unsigned(*f[1]),unsigned(*f[2]),unsigned(*f[3]),unsigned(*f[4])};
        if(all(5,5))s.output=ok(unsigned(*f[5]));
        if(all(6,21)){LinkTiming t{};unsigned* dest[]={&t.width,&t.height,&t.total_width,&t.total_height,
            &t.hfront,&t.vfront,&t.hsync,&t.vsync,&t.hborder,&t.vborder,&t.hpol,&t.vpol,&t.interlaced,
            &t.pclk_10khz,&t.rr_millihz,&t.status_bits};
            for(unsigned i=0;i<16;++i)*dest[i]=unsigned(*f[6+i]);
            s.timing=ok(t);}
        auto d=evaluate_first_frame({},s,s,{}); // no foreign evidence invents authenticated receipts
        std::cout<<event<<" "<<name(classify_link(s))<<" ";
        if(s.hdr.known())std::cout<<s.hdr.value->mode;else std::cout<<"?";
        std::cout<<" "<<d.mock_admissible()<<" "<<d.physical_output_enabled<<"\n";++rows;
    }return rows?0:2;
}
}
int main(int argc,char** argv){if(argc==1)return selftest(); if(argc==2 && std::string(argv[1])=="--replay")return replay();return 2;}
