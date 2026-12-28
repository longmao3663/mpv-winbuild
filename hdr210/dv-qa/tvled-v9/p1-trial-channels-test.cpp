// SPDX-License-Identifier: GPL-2.0-or-later
// Real Windows children + mocked work, no display, sound, or trial directory.
#include "p1-supervisor-native-transport.h"
#include <cstdio>
using namespace tvled_p1::supervision;
namespace nt=tvled_p1::supervision::native;
static unsigned checks{};
#define CHECK(x) do{++checks;if(!(x)){std::fprintf(stderr,"trial channels FAIL %d: %s\n",__LINE__,#x);return false;}}while(0)
static Digest tag(uint8_t x){Digest d{};d[0]=x;return d;}
static std::wstring leaf(const Key& k){auto s=p1trial::leaf_for(k.nonce);return {s.begin(),s.end()};}
static const std::string endpoint="wasapi/{11111111-1111-1111-1111-111111111111}";
static bool read_line(HANDLE pipe,std::string& data,uint64_t timeout){
    auto end=GetTickCount64()+timeout;
    do {
        DWORD n=0;if(!PeekNamedPipe(pipe,nullptr,0,nullptr,&n,nullptr))return false;
        if(n){char buf[64];DWORD got=0;if(!ReadFile(pipe,buf,std::min<DWORD>(n,DWORD(sizeof buf)),&got,nullptr)||!got)return false;
            data.append(buf,got);if(data.size()>128)return false;if(data.back()=='\n')return true;}
        Sleep(5);
    }while(GetTickCount64()<end);return false;
}
static bool write_line(HANDLE h,const char* s){
    DWORD n=0,len=DWORD(strlen(s));return WriteFile(h,s,len,&n,nullptr)&&n==len;
}
struct TestWork final: nt::RoleWork {
    bool initialize(const nt::Context& c)noexcept override{
        try{
            if(c.index!=0)return !c.trial_manifest&&!c.trial_handles.valid();
            if(!c.trial_manifest)return false;
            auto& m=*c.trial_manifest;auto& h=c.trial_handles;
            if(m.binding.owner!=c.self||m.issuer!=c.issuer||m.endpoint_id()!=p1trial::exact_endpoint(endpoint)||
                m.approved_leaf()!=leaf(c.key)||!h.valid()||c.cancelled())return false;
            Sleep(1100); // Cold owner, beyond the old first-grant budget.
            // Prove actual restricted rights in a real inherited child.
            if(auto* write=MapViewOfFile(h.manifest_read,FILE_MAP_WRITE,0,0,sizeof(p1trial::Manifest))){
                UnmapViewOfFile(write);return false;
            }
            if(SetEvent(h.ready_wait)||SetEvent(h.urgent_wait)||WaitForSingleObject(h.fault_set,0)!=WAIT_FAILED)return false;
            DWORD n=0;char b{};
            if(WriteFile(h.command_read,"X",1,&n,nullptr)||ReadFile(h.reply_write,&b,1,&n,nullptr))return false;
            std::string cmd;
            if(!read_line(h.command_read,cmd,1000)||cmd!="READ\n"){
                SetEvent(h.fault_set);return false;
            }
            return write_line(h.reply_write,"READ-ONLY-OK\n");
        }catch(...){return false;}
    }
    std::optional<nt::WorkSample> sample(const nt::Context&,nt::Cmd,Purpose)noexcept override{return {};}
    bool committed(const nt::Context&)noexcept override{return false;}
    void stop_requested(const nt::Context& c)noexcept override{
        if(c.index==0&&c.trial_manifest)write_line(c.trial_handles.reply_write,"URGENT-STOPPED\n");
    }
};
static Key key_for(unsigned i){Key k{};k.run=i;k.nonce[0]=uint8_t(i);k.target=tag(1);k.baseline=tag(2);k.approval=tag(3);return k;}
static const auto media=*p1app::make_media("bd","F:\\Movies","01001");
static bool pure_checks(){
    auto k=key_for(1);auto now=GetTickCount64();
    Actor issuer{11,7,2,tag(9)},a{12,10,2,tag(9)},b{13,10,2,tag(9)},c{14,10,2,tag(9)},d{15,10,2,tag(9)};
    Binding x{k,a,b,c,d,now,now+p1trial::hard_cap_ms};Digest secret=tag(8),cohort=tag(7);
    auto m=p1trial::make_manifest(x,issuer,cohort,leaf(k),endpoint,media,tag(10),secret,now);
    CHECK(m&&m->valid(now+60001)&&m->valid(now)&&p1trial::authenticate(*m,secret));
    CHECK(!p1trial::authenticate(*m,tag(4)));
    auto changed=*m;changed.cohort[1]^=1;CHECK(!p1trial::authenticate(changed,secret));
    changed=*m;changed.binding.owner.birth+=1;CHECK(!p1trial::authenticate(changed,secret));
    changed=*m;changed.binding.key.approval[0]^=1;CHECK(!p1trial::authenticate(changed,secret));
    changed=*m;changed.endpoint[30]^=1;CHECK(!p1trial::authenticate(changed,secret));
    changed=*m;changed.media.playlist[0]='1';CHECK(changed.valid(now)&&!p1trial::authenticate(changed,secret));
    CHECK(!p1trial::make_manifest(x,issuer,cohort,L"p1-hdmi-00000000000000000000000000000000",endpoint,media,tag(10),secret,now));
    CHECK(!p1trial::make_manifest(x,issuer,cohort,leaf(k),"wasapi/default",media,tag(10),secret,now));
    auto x2=x;x2.hard_until+=1;CHECK(!p1trial::make_manifest(x2,issuer,cohort,leaf(k),endpoint,media,tag(10),secret,now));
    CHECK(!p1trial::make_manifest(x,issuer,cohort,leaf(k),endpoint,media,tag(10),secret,x.hard_until));
    x2=x;x2.observer.image=tag(4);CHECK(!p1trial::make_manifest(x2,issuer,cohort,leaf(k),endpoint,media,tag(10),secret,now));
    CHECK(!p1trial::make_manifest(x,issuer,Digest{},leaf(k),endpoint,media,tag(10),secret,now));
    return true;
}
static bool real_group(unsigned i,unsigned fault_kind){
    NativeClock clock;p1trial::Channels ch;CHECK(ch.prepare());CHECK(!ch.prepare());
    nt::Group g(clock);auto k=key_for(i);auto img=nt::image_hash();auto b=g.start(k,img,60000,&ch);
    CHECK(b&&b->valid()&&b->hard_until-b->start_ms==60000);
    CHECK(ch.command_write()&&ch.reply_read()&&ch.fault_wait());
    CHECK(g.live(b->controller)&&g.live(b->observer)&&g.live(b->watchdog));
    if(fault_kind==1){
        // Wrong HMAC from a forged local caller; real owner must refuse before Work.initialize.
        CHECK(write_line(ch.command_write(),"READ\n"));
        auto bad=p1trial::make_manifest(*b,nt::to_actor(nt::old::current_identity(),img),tag(7),leaf(k),endpoint,media,tag(10),tag(8),clock.now_ms());
        CHECK(bad&&ch.freeze(*bad));CHECK(WaitForSingleObject(ch.fault_wait(),2000)==WAIT_OBJECT_0);
    }else if(fault_kind==2){
        CHECK(write_line(ch.command_write(),"UNKNOWN\n"));
        CHECK(g.freeze_trial(tag(7),leaf(k),endpoint,media,tag(10)));CHECK(WaitForSingleObject(ch.fault_wait(),2000)==WAIT_OBJECT_0);
    }else if(fault_kind==3){
        ch.close_command();CHECK(g.freeze_trial(tag(7),leaf(k),endpoint,media,tag(10)));CHECK(WaitForSingleObject(ch.fault_wait(),2000)==WAIT_OBJECT_0);
    }else{
        CHECK(write_line(ch.command_write(),"READ\n"));
        CHECK(g.freeze_trial(tag(7),leaf(k),endpoint,media,tag(10)));CHECK(!g.freeze_trial(tag(7),leaf(k),endpoint,media,tag(10)));CHECK(g.wait_initialized());
        std::string receipt;CHECK(read_line(ch.reply_read(),receipt,2000)&&receipt=="READ-ONLY-OK\n");
        CHECK(g.live(b->owner));CHECK(WaitForSingleObject(ch.fault_wait(),0)==WAIT_TIMEOUT);
        // Urgent path independent of ordinary pipe; no STOP text is sent.
        CHECK(SetEvent(g.urgent_handle()));receipt.clear();
        CHECK(read_line(ch.reply_read(),receipt,1000)&&receipt=="URGENT-STOPPED\n");
    }
    g.shutdown();return true;
}
int wmain(int argc,wchar_t** argv){
    if(argc>1&&(!wcscmp(argv[1],L"--p1-native-shadow-role")||!wcscmp(argv[1],L"--p1-native-trial-role"))){
        TestWork w;return nt::role_entry(argc,argv,w);
    }
    if(argc!=2||wcscmp(argv[1],L"--self-test"))return 64;
    if(!pure_checks()||!real_group(10,0)||!real_group(11,1)||!real_group(12,2)||!real_group(13,3))return 1;
    std::printf("PASS %u trial manifest/OS handle checks, four real role trees, zero physical authority\n",checks);
    return 0;
}
