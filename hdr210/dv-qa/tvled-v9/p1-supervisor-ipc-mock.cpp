// SPDX-License-Identifier: GPL-2.0-or-later
// Native role transport integration test. FIXTURES ONLY. No HDMI/display API.
#include "p1-supervisor-lease.h"
#include "p1-supervisor-journal-win.h"
#include "../tvled-v8-p6-owner-session.h"
#include <cstddef>
#include <vector>
#include <fstream>
#include <filesystem>
#include <iterator>
#include <thread>
#include <utility>
#include <cwchar>
#include <cstdio>
using namespace tvled_p1::supervision;
namespace old=tvled_v8::p6_owner_session;
static_assert(!Lease::physical_authority);
static Digest fixture(uint8_t c){Digest d{};d[0]=c;return d;}
static bool hmac(const Digest& secret,const std::vector<uint8_t>& msg,Digest& result){
    return BCryptHash(BCRYPT_HMAC_SHA256_ALG_HANDLE,const_cast<PUCHAR>(secret.data()),ULONG(secret.size()),
                     const_cast<PUCHAR>(msg.data()),ULONG(msg.size()),result.data(),ULONG(result.size()))==0;
}
static bool same_mac(const Digest& a,const Digest& b){unsigned v=0;for(size_t i=0;i<a.size();++i)v|=a[i]^b[i];return v==0;}
struct Encode {
    std::vector<uint8_t> data;
    void u(uint64_t x){for(unsigned i=0;i<8;++i){data.push_back(uint8_t(x));x>>=8;}}
    template<class A>void add(const A& a){data.insert(data.end(),a.begin(),a.end());}
    void actor(const Actor& a){u(a.pid);u(a.birth);u(a.session);add(a.image);}
    void key(const Key& k){add(k.nonce);u(k.run);add(k.target);add(k.baseline);add(k.approval);}
};
enum class Cmd:uint8_t {challenge=1,grant,recover};
struct Request {Key key;uint32_t role{};Cmd cmd{};uint64_t seq{},ack{},stop{};Digest mac{};};
struct Mailbox {
    uint32_t magic{};Key key{};Actor actor{};Digest secret{};
    volatile LONG state{};Request request{};Receipt reply{};
};
static bool seal_request(Request& q,const Digest& k){
    Encode e;e.u(0x50315251);e.key(q.key);e.u(q.role);e.u(uint8_t(q.cmd));e.u(q.seq);e.u(q.ack);e.u(q.stop);
    return hmac(k,e.data,q.mac);
}
static bool seal_receipt(Receipt& r,const Digest& k){
    Encode e;e.u(0x50315243);e.key(r.key);e.actor(r.actor);e.u(uint8_t(r.role));e.u(uint8_t(r.purpose));
    e.u(r.seq);e.u(r.ack_until);e.u(r.sample_ms);e.u(r.stop_word);e.u(r.healthy);e.add(r.observed_state);
    return hmac(k,e.data,r.mac);
}
static std::wstring self_path(){
    wchar_t p[32768]{};auto n=GetModuleFileNameW(nullptr,p,DWORD(std::size(p)));
    return n&&n<std::size(p)?std::wstring(p,n):L"";
}
static Digest image_hash(){
    std::ifstream f(std::filesystem::path(self_path()),std::ios::binary);
    Digest d{};if(!f)return d;
    std::vector<char> bytes((std::istreambuf_iterator<char>(f)),{});
    if(bytes.empty()||!old::sha256(bytes.data(),bytes.size(),d))return {};
    return d;
}
static Actor to_actor(const old::Identity& x,const Digest& image){return {x.pid,x.birth,x.session,image};}
static HANDLE arg(const wchar_t* v){
    wchar_t* end{};auto n=std::wcstoull(v,&end,10);
    return n&&end&&!*end?reinterpret_cast<HANDLE>(uintptr_t(n)):nullptr;
}
static int role_main(int argc,wchar_t** argv){
    if(argc!=10||wcscmp(argv[1],L"--p1-ipc-mock-role"))return 64;
    wchar_t* end{};auto role=std::wcstoul(argv[2],&end,10);
    if(!end||*end||role>3)return 64;
    HANDLE mapping=arg(argv[3]),request=arg(argv[4]),response=arg(argv[5]),end_evt=arg(argv[6]),
           owner_stop=arg(argv[7]),parent=arg(argv[8]);
    if(wcscmp(argv[9],L"mock-only")||!mapping||!request||!response||!end_evt||!owner_stop||!parent)return 64;
    auto* const box=static_cast<Mailbox*>(MapViewOfFile(mapping,FILE_MAP_ALL_ACCESS,0,0,sizeof(Mailbox)));
    if(!box)return 65;
    if(box->magic!=0x50314258||!box->key.valid()||box->actor!=to_actor(old::current_identity(),image_hash())||
       !nonzero(box->secret)||WaitForSingleObject(parent,0)!=WAIT_TIMEOUT){UnmapViewOfFile(box);return 65;}
    uint64_t granted_seq=0,granted_until=0,pending=0;bool restored=false;int result=0;
    HANDLE waits[]{parent,end_evt,request};
    for(;;){
        DWORD w=WaitForMultipleObjects(3,waits,FALSE,6000);
        if(w==WAIT_OBJECT_0||w==WAIT_OBJECT_0+1)break;
        if(w!=WAIT_OBJECT_0+2||role==3||InterlockedCompareExchange(&box->state,1,1)!=1){result=66;break;}
        MemoryBarrier();auto q=box->request;const auto signature=q.mac;
        if(q.key!=box->key||q.role!=role||!seal_request(q,box->secret)||!same_mac(q.mac,signature)||restored){result=67;break;}
        auto purpose=Purpose::renew;auto observed=fixture(20);
        if(q.cmd==Cmd::challenge&&q.seq==granted_seq+1&&q.ack==granted_until&&!q.stop&&!pending){
            pending=q.seq;
        }else if(q.cmd==Cmd::grant&&q.seq==pending&&q.ack>GetTickCount64()&&q.ack>granted_until&&!q.stop){
            granted_seq=q.seq;granted_until=q.ack;pending=0;
        }else if(q.cmd==Cmd::recover&&q.seq==granted_seq&&q.ack==granted_until&&q.stop&&
                 role!=1&&WaitForSingleObject(owner_stop,0)==WAIT_OBJECT_0){
            restored=true;purpose=Purpose::restore;observed=box->key.baseline;
        }else{result=68;break;}
        Receipt r{q.key,box->actor,Role(role),purpose,q.seq,q.ack,GetTickCount64(),q.stop,true,observed,{}};
        if(!seal_receipt(r,box->secret)){result=69;break;}
        box->reply=r;MemoryBarrier();InterlockedExchange(&box->state,2);
        if(!SetEvent(response)){result=70;break;}
    }
    UnmapViewOfFile(box);return result;
}
struct Child {
    old::Handle mapping,request,response;old::LaunchedRole proc;Mailbox* box{};
    ~Child(){if(box)UnmapViewOfFile(box);}
    bool start(unsigned role,const Key& key,const Digest& image,const std::wstring& path,
               HANDLE end_evt,HANDLE owner_stop,HANDLE parent){
        mapping=old::Handle(CreateFileMappingW(INVALID_HANDLE_VALUE,nullptr,PAGE_READWRITE,0,sizeof(Mailbox),nullptr));
        request=old::Handle(CreateEventW(nullptr,FALSE,FALSE,nullptr));response=old::Handle(CreateEventW(nullptr,FALSE,FALSE,nullptr));
        if(!mapping.ok()||!request.ok()||!response.ok())return false;
        box=static_cast<Mailbox*>(MapViewOfFile(mapping.h,FILE_MAP_ALL_ACCESS,0,0,sizeof(Mailbox)));if(!box)return false;
        *box=Mailbox{};box->magic=0x50314258;box->key=key;
        if(!old::random_secret(box->secret))return false;
        std::vector<HANDLE> handles{mapping.h,request.h,response.h,end_evt,owner_stop,parent};
        std::wstring args=L"--p1-ipc-mock-role "+std::to_wstring(role);
        for(auto h:handles)args+=L" "+old::handle_argument(h);
        args+=L" mock-only";
        if(!old::launch_suspended(path,args,handles,proc))return false;
        box->actor=to_actor(proc.actor,image);MemoryBarrier();
        return ResumeThread(proc.thread.h)!=DWORD(-1);
    }
    bool call(Request q,Receipt& out,bool corrupt=false){
        if(!box||InterlockedCompareExchange(&box->state,0,0)!=0)return false;
        if(!seal_request(q,box->secret))return false;
        if(corrupt)q.mac[0]^=1;
        box->request=q;MemoryBarrier();InterlockedExchange(&box->state,1);
        if(!SetEvent(request.h))return false;
        HANDLE handles[]{response.h,proc.process.h};
        if(WaitForMultipleObjects(2,handles,FALSE,800)!=WAIT_OBJECT_0||
           InterlockedCompareExchange(&box->state,2,2)!=2)return false;
        MemoryBarrier();out=box->reply;InterlockedExchange(&box->state,0);
        return true;
    }
};
struct Transport final:Auth {
    std::array<Child,4>& children;
    Receipt claim{};bool have_claim{};
    explicit Transport(std::array<Child,4>& c):children(c){}
    const Child* find(const Actor& a)const noexcept {
        for(auto& p:children)if(p.box&&p.box->actor==a)return &p;
        return nullptr;
    }
    bool live(const Actor& a)const noexcept override{
        auto* p=find(a);return p&&actual_process(p->proc.process.h,a)&&old::same_image(p->proc.process.h)&&
            WaitForSingleObject(p->proc.process.h,0)==WAIT_TIMEOUT;
    }
    bool verify(const Receipt& receipt)const noexcept override{
        try{
            auto* c=find(receipt.actor);if(!c||!live(receipt.actor))return false;
            const size_t role=static_cast<size_t>(receipt.role);
            if(role>=3||&children[role]!=c)return false;
            Receipt copy=receipt;return seal_receipt(copy,c->box->secret)&&same_mac(copy.mac,receipt.mac);
        }catch(...){return false;}
    }
    bool original_caller(const Actor& a,const Key& k,uint64_t sw)const noexcept override{
        return have_claim&&claim.actor==a&&claim.key==k&&claim.stop_word==sw&&claim.role==Role::owner&&
            claim.purpose==Purpose::restore&&verify(claim);
    }
};
static unsigned passed=0;
#define REQ(expr) do{++passed;if(!(expr)){std::fprintf(stderr,"IPC FAIL %d %s\n",__LINE__,#expr);return false;}}while(0)
static bool trial(unsigned kind,const std::wstring& path,const Digest& image){
    NativeClock clock;Key key{};key.run=kind+1;key.target=fixture(11);key.baseline=fixture(12);key.approval=fixture(13);
    REQ(BCryptGenRandom(nullptr,key.nonce.data(),ULONG(key.nonce.size()),BCRYPT_USE_SYSTEM_PREFERRED_RNG)==0);
    old::Handle end_evt(CreateEventW(nullptr,TRUE,FALSE,nullptr)),urgent(CreateEventW(nullptr,TRUE,FALSE,nullptr)),
        owner_stop(CreateEventW(nullptr,TRUE,FALSE,nullptr)),parent;
    REQ(end_evt.ok()&&urgent.ok()&&owner_stop.ok());
    REQ(DuplicateHandle(GetCurrentProcess(),GetCurrentProcess(),GetCurrentProcess(),&parent.h,SYNCHRONIZE|PROCESS_QUERY_LIMITED_INFORMATION,FALSE,0));
    std::array<Child,4> p;
    // Scope guard only signals mock exit, then waits. No process kill or setter.
    struct Clean{HANDLE end_evt;std::array<Child,4>& p;~Clean(){SetEvent(end_evt);for(auto& c:p)if(c.proc.process.ok())WaitForSingleObject(c.proc.process.h,6500);}}clean{end_evt.h,p};
    for(unsigned i=0;i<4;++i)REQ(p[i].start(i,key,image,path,end_evt.h,owner_stop.h,parent.h));
    auto b=Binding{key,p[0].box->actor,p[1].box->actor,p[2].box->actor,p[3].box->actor,clock.now_ms(),clock.now_ms()+10000};
    for(auto& c:p)REQ(actual_process(c.proc.process.h,c.box->actor)&&old::same_image(c.proc.process.h));
    FileJournal journal;
    auto journal_path=L"p1-supervisor-ipc-"+std::to_wstring(GetCurrentProcessId())+L"-"+std::to_wstring(clock.now_ms())+L"-"+std::to_wstring(kind)+L".log";
    REQ(journal.create_new(journal_path.c_str()));
    Transport auth(p);Lease l(b,journal,clock);
    auto get=[&](Cmd cmd,uint64_t seq,uint64_t ack,Renewal& r){
        for(unsigned i=0;i<3;++i){Receipt* dst=i==0?&r.owner:i==1?&r.controller:&r.observer;
            if(!p[i].call({key,i,cmd,seq,ack,0,{}},*dst)||!auth.verify(*dst))return false;
        }return true;
    };
    Renewal r{};
    REQ(get(Cmd::challenge,1,0,r));REQ(l.arm(clock.now_ms(),r,auth));
    REQ(get(Cmd::grant,1,l.until_for_transport(),r)); // actual grant observed by all role processes
    REQ(l.acknowledge_grant(clock.now_ms(),r,auth));
    NativeWaits waits{urgent.h,p[0].proc.process.h,p[1].proc.process.h,p[2].proc.process.h,p[3].proc.process.h};
    REQ(verified_waits(waits,b,auth));
    Sleep(260);
    REQ(get(Cmd::challenge,2,l.until_for_transport(),r));
    auto forged=r.observer;forged.mac[0]^=1;REQ(!auth.verify(forged));
    REQ(l.renew(clock.now_ms(),r,auth));REQ(get(Cmd::grant,2,l.until_for_transport(),r));REQ(l.acknowledge_grant(clock.now_ms(),r,auth));
    // Real retained role, separate event. All physical work is mocked.
    Stop stopped{};
    std::thread watcher([&]{stopped=watch_until_stop(l,waits,auth,owner_stop.h,clock);});
    if(kind==0)SetEvent(urgent.h);
    else if(kind==1){
        // Send a replay/invalid request only to the scripted owner. Its native
        // process exits by design; the supervisor must latch owner-dead.
        Receipt unused{};p[0].call({key,0,Cmd::challenge,2,l.until_for_transport(),0,{}},unused);
    }else{
        // No heartbeat from any role; ordinary control pipe is irrelevant.
    }
    watcher.join();REQ(WaitForSingleObject(owner_stop.h,0)==WAIT_OBJECT_0);
    l.poll(clock.now_ms(),auth);
    REQ(l.cancelled(clock.now_ms()));
    if(kind==1){
        REQ(stopped==Stop::owner_dead);REQ(l.phase()==Phase::unknown);
        REQ(!l.claim_restore(clock.now_ms(),b.owner,auth));
    }else{
        REQ(stopped==(kind==0?Stop::user:Stop::expired));
        Restoration proofs{};
        REQ(p[0].call({key,0,Cmd::recover,l.seq_for_transport(),l.until_for_transport(),l.stop_word(),{}},proofs.owner));
        REQ(p[2].call({key,2,Cmd::recover,l.seq_for_transport(),l.until_for_transport(),l.stop_word(),{}},proofs.observer));
        REQ(!l.claim_restore(clock.now_ms(),b.owner,auth));
        auth.claim=proofs.owner;auth.have_claim=true;
        REQ(l.claim_restore(clock.now_ms(),b.owner,auth));
        REQ(l.finish(clock.now_ms(),proofs,auth));REQ(l.phase()==Phase::exact);
    }
    REQ(!l.physically_confirmed());
    std::printf("fixture=%u stop=%u phase=%u physical_picture_confirmed=false journal=%ls\n",kind,unsigned(stopped),unsigned(l.phase()),journal_path.c_str());
    return true;
}
int wmain(int argc,wchar_t** argv){
    if(argc>1&&!wcscmp(argv[1],L"--p1-ipc-mock-role"))return role_main(argc,argv);
    if(argc!=2||wcscmp(argv[1],L"--self-test"))return 64;
    auto path=self_path();auto image=image_hash();if(path.empty()||!nonzero(image))return 64;
    for(unsigned i=0;i<3;++i)if(!trial(i,path,image))return 1;
    std::printf("PASS %u native-process assertions; simulated display health only; physical dispatch absent.\n",passed);
    return 0;
}
