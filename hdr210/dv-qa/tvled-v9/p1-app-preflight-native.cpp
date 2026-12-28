// SPDX-License-Identifier: GPL-2.0-or-later
// Real Windows retained roles; synthetic GET provider only. No live display or AO.
#include "p1-app-preflight-native.h"
using namespace p1preflight;
static unsigned checks{};
#define CHECK(x) do{++checks;if(!(x)){std::fprintf(stderr,"preflight FAIL %d %s\n",__LINE__,#x);return false;}}while(0)
static Digest tag(uint8_t a){Digest d{};d[0]=a;return d;}
class Mock final:public Provider{
    unsigned role_,round_{};
public:
    explicit Mock(unsigned r):role_(r){}
    Reading observe(const Scope& s)override{
        ++round_;auto scenario=s.nonce[0];Reading x{};
        x.reason=Reason::none;x.source_ok=x.no_pending=x.idle=x.display_ok=x.endpoint_ok=true;
        x.media_identity=tag(22);x.target=tag(20);x.baseline=tag(21);
        auto endpoint=std::string("wasapi/{0.0.0.00000000}.{00000000-1111-2222-3333-444444444444}");
        if(scenario==2&&role_==1)endpoint.back()='}'; // replace one hex digit
        if(scenario==2&&role_==1)endpoint[endpoint.size()-2]='5';
        p1app::set_text(x.endpoint,endpoint);p1app::sha(endpoint.data(),endpoint.size(),x.endpoint_hash);
        x.begin=x.end=GetTickCount64();
        if(scenario==3&&role_==1){x.begin-=1500;x.end-=1500;}
        if(scenario==5&&round_==2)x.baseline=tag(31);
        if(scenario==6){x.no_pending=false;x.reason=Reason::pending;}
        if(scenario==7){x.idle=false;x.reason=Reason::owner_busy;}
        if(scenario==8){x.display_ok=false;x.reason=Reason::display;}
        if(scenario==9&&role_==0)x.target=tag(41);
        if(scenario==10){x.endpoint_ok=false;x.reason=Reason::endpoint;}
        return x;
    }
};
static bool coordinator(unsigned scenario){
    auto hash=hash_self();CHECK(hash.has_value());p1app::TrustedPins pins{};
    pins.app=*hash;pins.candidate=*hash;pins.cohort=tag(10);pins.app_path=pins.candidate_path=self_path();
    Nonce n{};n[0]=uint8_t(scenario);pins.leaf="p1-hdmi-"+p1app::hex(n);
    Session session;CHECK(session.start(pins,*p1app::make_media("bd","F:\\Movies","01001")));
    Nonce first{};first[0]=200;Nonce second{};second[0]=201;
    auto a=session.round(first);
    if(scenario!=1&&scenario!=4&&scenario!=5){
        CHECK(!a.good());auto text=json(a,session.scope(),first);CHECK(text.find("\"healthy\":false")!=std::string::npos);
        CHECK(text.find("\"guardian\":")==std::string::npos);CHECK(!session.round(second).good());return true;
    }
    CHECK(a.good());auto text=json(a,session.scope(),first);
    CHECK(text.find("\"healthy\":true")!=std::string::npos);CHECK(text.find("\"app_image_sha\":")!=std::string::npos);
    CHECK(text.find("\"source\":\""+p1app::hex(session.scope().media.request_hash())+p1app::hex(tag(22))+"\"")!=std::string::npos);CHECK(text.find("\"start_us\":0")!=std::string::npos);
    CHECK(a.guardian.seq==1&&a.native.seq==1);CHECK(publisher(a.guardian)!=publisher(a.native));
    CHECK(a.guardian.actor.pid!=a.native.actor.pid);
    auto b=session.round(scenario==4?first:second);
    if(scenario!=1){CHECK(!b.good());return true;}
    CHECK(b.good());CHECK(b.guardian.seq==2&&b.native.seq==2);
    CHECK(a.guardian.actor==b.guardian.actor&&a.native.actor==b.native.actor);
    CHECK(publisher(a.guardian)==publisher(b.guardian)&&publisher(a.native)==publisher(b.native));
    CHECK(a.guardian.challenge!=b.guardian.challenge);
    auto role1=role_json(a.guardian),role2=role_json(b.guardian);Digest h1{},h2{};
    CHECK(p1app::sha(role1.data(),role1.size(),h1)&&p1app::sha(role2.data(),role2.size(),h2)&&h1!=h2);
    CHECK(!session.round(first).good());
    return true;
}
static bool run_all(){
    CHECK(sony_audio_match(L"sony tv *30",L"SONY TV *30 (NVIDIA High Definition Audio)",L"NVIDIA High Definition Audio",DigitalAudioDisplayDevice));
    CHECK(!sony_audio_match(L"sony tv *30",L"Realtek speakers",L"NVIDIA High Definition Audio",DigitalAudioDisplayDevice));
    CHECK(!sony_audio_match(L"sony tv *30",L"SONY TV *30",L"Realtek",DigitalAudioDisplayDevice));
    CHECK(!sony_audio_match(L"sony tv *30",L"SONY TV *30 (NVIDIA High Definition Audio)",L"NVIDIA High Definition Audio",Speakers));
    Nonce n{};CHECK(challenge_line("P 12345678901234567890123456789012",n));CHECK(!challenge_line("P aBc45678901234567890123456789012",n));
    p1app::Handle retained;
    CHECK(DuplicateHandle(GetCurrentProcess(),GetCurrentProcess(),GetCurrentProcess(),&retained.h,SYNCHRONIZE|PROCESS_QUERY_LIMITED_INFORMATION,FALSE,0));
    for(unsigned i=1;i<=10;++i){
        old::LaunchedRole c;auto args=L"--mock-coordinator "+std::to_wstring(i)+L" "+old::handle_argument(retained.h);
        CHECK(old::launch_suspended(self_path(),args,{retained.h},c,true));CHECK(ResumeThread(c.thread.h)!=DWORD(-1));
        CHECK(WaitForSingleObject(c.process.h,20000)==WAIT_OBJECT_0);DWORD code{};CHECK(GetExitCodeProcess(c.process.h,&code)&&code==0);
    }
    return true;
}
int wmain(int argc,wchar_t** v){
    if(argc>1&&!wcscmp(v[1],L"--p1-app-preflight-role-v1")){
        if(argc<3)return 64;Mock p(unsigned(v[2][0]-L'0'));return role_entry(argc,v,p);
    }
    if(argc==4&&!wcscmp(v[1],L"--mock-coordinator")){
        HANDLE parent{};if(!p1app::parse_handle(v[3],parent)||GetProcessId(parent)!=parent_pid())return 64;
        auto k=unsigned(std::wcstoul(v[2],nullptr,10));return coordinator(k)?0:1;
    }
    if(argc!=2||wcscmp(v[1],L"--self-test"))return 64;
    static_assert(!physical_authority);
    if(!run_all())return 1;
    std::printf("PASS %u coordinator assertions, ten independent dual GET-process simulations (no hardware).\n",checks);
    return 0;
}
