// SPDX-License-Identifier: GPL-2.0-or-later
#include "../tvled-v8-p6-owner-session.h"
#include "../tvled-stop-contract.h"
#include "controller.h"
#include <cstdio>
#include <filesystem>
namespace ow=tvled_v8::p6_owner_session;
#include "prepared-stream.h"

namespace {
std::wstring exe(){
    wchar_t p[32768]{};
    auto n=GetModuleFileNameW(nullptr,p,32768);
    return n&&n<32768?std::wstring(p,n):std::wstring{};
}
HANDLE parse(const wchar_t* arg){
    wchar_t* end{};
    auto n=wcstoull(arg,&end,10);
    return n&&!*end?reinterpret_cast<HANDLE>(n):nullptr;
}
struct View {
    Snapshot* data;
    explicit View(HANDLE h):data(static_cast<Snapshot*>(MapViewOfFile(h,FILE_MAP_ALL_ACCESS,0,0,sizeof(Snapshot)))){}
    ~View(){if(data)UnmapViewOfFile(data);}
};
struct Role {
    ow::Handle done{CreateEventW(nullptr,TRUE,FALSE,nullptr)};
    ow::LaunchedRole child;
    ~Role(){if(child.process.ok()){SetEvent(done.h);WaitForSingleObject(child.process.h,1500);}}
    bool start(HANDLE map=nullptr){
        std::wstring args=L"--offline-control "+ow::handle_argument(done.h);
        std::vector<HANDLE> handles{done.h};
        if(map){
            args=L"--offline-observer "+ow::handle_argument(done.h);
            for(auto h:{map,check.h,pass.h,fail.h}){args+=L" "+ow::handle_argument(h);handles.push_back(h);}
        }
        return ow::launch_suspended(exe(),args,handles,child)&&ResumeThread(child.thread.h)!=DWORD(-1);
    }
    ow::Handle check{CreateEventW(nullptr,FALSE,FALSE,nullptr)};
    ow::Handle pass{CreateEventW(nullptr,FALSE,FALSE,nullptr)};
    ow::Handle fail{CreateEventW(nullptr,FALSE,FALSE,nullptr)};
    bool verify(){
        HANDLE waits[]{pass.h,fail.h,child.process.h};
        return SetEvent(check.h)&&WaitForMultipleObjects(3,waits,FALSE,1500)==WAIT_OBJECT_0;
    }
    bool exit_now(){return SetEvent(done.h)&&WaitForSingleObject(child.process.h,1500)==WAIT_OBJECT_0;}
};
int observe(wchar_t** a){
    View v(parse(a[3]));if(!v.data)return 64;
    HANDLE waits[]{parse(a[2]),parse(a[4])};
    Snapshot baseline{};bool saved=false;
    for(;;){
        DWORD rc=WaitForMultipleObjects(2,waits,FALSE,25000);
        if(rc==WAIT_OBJECT_0)return 0;
        if(rc!=WAIT_OBJECT_0+1)return 1;
        if(!saved){
            baseline=*v.data;saved=true;
            if(!SetEvent(parse(a[5])))return 1;
        }else if(!SetEvent(parse(a[observed_exact(baseline,*v.data)?5:6])))return 1;
    }
}
enum class Event { normal,focus,control,observer,signal_failure };
bool session(unsigned epoch,Event event,Fault fault,const char* path=nullptr,const char* route="",unsigned n=0,bool hash=false,int offset=0,bool movie=false,bool cancel=false){
    ow::Handle mapping{CreateFileMappingW(INVALID_HANDLE_VALUE,nullptr,PAGE_READWRITE,0,sizeof(Snapshot),nullptr)};
    View view(mapping.h);Role control,observer;
    if(!view.data||!control.start()||!observer.start(mapping.h))return false;
    ow::OwnerSession owner;
    ow::Bytes32 target{};target[0]=9;
    ow::Nonce nonce{};
    auto now=GetTickCount64();
    auto until=now+(path?15000:3000);
    Renderer renderer{&owner,route,epoch};
    if(!ow::random_nonce(nonce)||!owner.start(ow::RetainedProcess::open_verified(control.child.actor),
        ow::RetainedProcess::open_verified(observer.child.actor),target,nonce,epoch,until,until+4000,exe())||
        !owner.entry_ready()||!begin_exact(*view.data,true,false,Fault::none))return false;
    bool baseline=observer.verify();
    renderer.diagnostic=hash;renderer.offset=offset;renderer.paced=movie;
    renderer.stop_after=cancel?3:0;
    // Offscreen owner creates exactly one GPU device. Decoder, Kodi renderer
    // and original SetFrame must all use it; never construct a swap chain here.
    ComPtr<ID3D11Device> hostDevice;
    if(movie&&baseline){
        D3D_FEATURE_LEVEL level{};
        baseline=SUCCEEDED(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_HARDWARE,nullptr,
            D3D11_CREATE_DEVICE_BGRA_SUPPORT|D3D11_CREATE_DEVICE_VIDEO_SUPPORT,
            nullptr,0,D3D11_SDK_VERSION,&hostDevice,&level,nullptr));
        renderer.host={hostDevice.Get(),nullptr,
           [](void*,ID3D11Device* d,ID3D11Texture2D* f,void* ctx,int(*alive)(void*)){
               return submit_exact(d,f,ctx,alive);
           },nullptr};
    }
    bool rendered=baseline;
    // A queued callback from a retired epoch must fail even before STOP.
    if(epoch>1){--renderer.epoch;rendered=rendered&&!Renderer::alive(&renderer);++renderer.epoch;}
    if(path&&rendered){
        try{rendered=renderer.run(path,n);}catch(...){rendered=false;}
    }
    renderer.accepting=false;
    bool roles_ok=event!=Event::signal_failure;
    if(event==Event::control)roles_ok=control.exit_now();
    if(event==Event::observer)roles_ok=observer.exit_now();
    ow::StopWire wire{};
    bool signalled=(event==Event::control&&roles_ok)||renderer.cancelled||owner.request_stop();
    bool verified=signalled&&owner.wait_stop(wire,until+4000)&&!owner.entry_ready()&&
        wire.trigger==(event==Event::control?ow::StopTrigger::control_dead:ow::StopTrigger::user_cancel);
    auto reason=renderer.cancelled?"USER_STOP":event==Event::focus?"FOCUS":event==Event::control?"IPC":rendered?"NORMAL":"FRAME";
    tvled_stop::Handshake stop;
    auto key=std::to_string(nonce.hi)+"-"+std::to_string(nonce.lo);
    bool received=verified&&stop.receive("STOP_REQUIRED "+key+" "+reason,key);
    bool restored=stop_exact(*view.data,fault);
    bool independent=observer.verify();
    bool ready=owner.recovery_ready();
    bool ack=received&&roles_ok&&ready&&restored&&independent&&stop.confirm(true)&&owner.acknowledge();
    stop.sent(ack);
    bool closed=stop.exit_line("EXIT "+key,key);
    printf("{\"evidence\":\"synthetic_display\",\"epoch\":%u,\"reason\":\"%s\",\"fault\":%u,"
        "\"sentinel_stop\":%d,\"restored\":%d,\"observer\":%d,\"ack\":%d,\"pending\":%d}\n",
        epoch,reason,unsigned(fault),verified,restored,independent,ack,!closed);
    // A frame/decode error must not suppress an independently verified restore ACK.
    // Conversely restoration never converts an interrupted or failed movie into success.
    if(!received||Renderer::alive(&renderer))return false;
    if(cancel)return renderer.cancelled&&!rendered&&renderer.frames==3&&closed;
    if(!rendered)return false;
    if(event==Event::signal_failure)return restored&&independent&&!ack;
    if(!roles_ok)return false;
    if(event==Event::observer)return !ready&&!independent&&!ack;
    if(fault!=Fault::none)return wcg_claimed(*view.data)==(fault==Fault::readback)&&ready&&!restored&&!independent&&!ack;
    return closed;
}
template<class Clip=v9movie::PreparedClip>
bool retained_session(const char* path,const char* route,unsigned count,bool cancel,bool delayFirst=false){
    ow::Handle mapping{CreateFileMappingW(INVALID_HANDLE_VALUE,nullptr,PAGE_READWRITE,0,sizeof(Snapshot),nullptr)};
    View view(mapping.h);Role control,observer;
    if(!view.data||!control.start()||!observer.start(mapping.h))return false;
    ow::OwnerSession owner;
    ow::Nonce nonce{};ow::Bytes32 target{};target[0]=9;
    auto until=GetTickCount64()+15000;
    if(!ow::random_nonce(nonce)||!owner.start(ow::RetainedProcess::open_verified(control.child.actor),
        ow::RetainedProcess::open_verified(observer.child.actor),target,nonce,1,until,until+4000,exe()))return false;
    ComPtr<ID3D11Device> device;
    if(FAILED(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_HARDWARE,nullptr,
            D3D11_CREATE_DEVICE_BGRA_SUPPORT|D3D11_CREATE_DEVICE_VIDEO_SUPPORT,
            nullptr,0,D3D11_SDK_VERSION,&device,nullptr,nullptr)))return false;
    Clip clip;
    auto admitted=[&](){return owner.entry_ready();};
    const bool prepared=clip.prepare(device.Get(),path,route,count,admitted);
    // Only after all movie data was qualified do we model Kodi entry.
    bool began=prepared&&admitted()&&begin_exact(*view.data,true,false,Fault::none);
    bool baseline=began&&observer.verify(),cancelled=false,reused=false;
    unsigned submitted=0;
    typename Clip::Result result;
    struct Adapter {ow::OwnerSession* owner;unsigned* submitted;bool* cancelled;unsigned stopAt;bool delayFirst;};
    constexpr bool streaming=std::is_same_v<Clip,v9movie::PreparedStream>;
    const unsigned stopAt=streaming?30:3;
    Adapter a{&owner,&submitted,&cancelled,cancel?stopAt:0,delayFirst};
    v9movie::Host host{device.Get(),&a,
        [](void* context,ID3D11Device* gpu,ID3D11Texture2D* texture,void* epoch,int(*alive)(void*)){
            auto& a=*static_cast<Adapter*>(context);
            if(a.stopAt&&*a.submitted==a.stopAt){
                *a.cancelled=a.owner->request_stop();
                return false;
            }
            // Model the long first PresentHost/HDMI entry without any HDMI.
            if(a.delayFirst&&*a.submitted==0)Sleep(800);
            if(!submit_exact(gpu,texture,epoch,alive))return false;
            ++*a.submitted;return true;
        }};
    if(baseline){
        result=clip.play(host,admitted);
        // Cannot replay a stale frame batch after cancellation or natural completion.
        reused=clip.play(host,admitted).submitted!=0;
    }
    ow::StopWire wire{};
    bool stopped=(cancelled||owner.request_stop())&&owner.wait_stop(wire,until+4000)&&!owner.entry_ready()&&
        wire.trigger==ow::StopTrigger::user_cancel;
    bool restored=began?stop_exact(*view.data,Fault::none):!prepared;
    bool independent=began?observer.verify():!prepared;
    bool ack=stopped&&restored&&independent&&owner.recovery_ready()&&owner.acknowledge();
    if constexpr(streaming)printf("{\"evidence\":\"stream_flow\",\"prepared_count\":%u,\"queued_peak\":%u}\n",
                                   result.prepared_count,result.queued_peak);
    printf("{\"evidence\":\"retained_movie_owner\",\"prepared\":%d,\"model_started\":%d,"
           "\"submitted\":%u,\"cancelled\":%d,\"complete\":%d,\"stale_reuse\":%d,"
           "\"first_pts_us\":%lld,\"last_pts_us\":%lld,\"wall_span_us\":%lld,"
           "\"sentinel_stop\":%d,\"model_restored\":%d,\"observer\":%d,\"ack\":%d,"
           "\"present\":0,\"physical_picture_confirmed\":false}\n",
           prepared,began,submitted,cancelled,result.complete,reused,result.first,result.last,
           result.submitted?result.lastWall-result.firstWall:-1,stopped,
           began&&restored,began&&independent,ack);
    return baseline&&!reused&&ack&&(cancel?(cancelled&&submitted==stopAt&&!result.complete):result.complete);
}
#ifdef YU_V9_STREAM15
bool stream15_offscreen(const char* path,unsigned count,bool delayFirst,bool cancel){
    ComPtr<ID3D11Device> device;
    if(FAILED(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_HARDWARE,nullptr,
        D3D11_CREATE_DEVICE_BGRA_SUPPORT|D3D11_CREATE_DEVICE_VIDEO_SUPPORT,
        nullptr,0,D3D11_SDK_VERSION,&device,nullptr,nullptr)))return false;
    v9movie::PreparedStream clip;
    const auto start=GetTickCount64();
    auto allowed=[&](){return GetTickCount64()-start<46000;};
    if(!clip.prepare(device.Get(),path,"software",count,allowed))return false;
    struct Test{unsigned n=0;bool delay=false,stop=false;};
    Test test{0,delayFirst,cancel};
    v9movie::Host host{device.Get(),&test,
      [](void* ctx,ID3D11Device* gpu,ID3D11Texture2D* tex,void* epoch,int(*alive)(void*)){
        auto& t=*static_cast<Test*>(ctx);
        if(t.stop&&t.n==30)return false;
        if(t.delay&&t.n==0)Sleep(3000);
        if(!alive(epoch)||!v9movie::valid_target(gpu,tex))return false;
        ++t.n;return true;
      }};
    auto result=clip.play(host,allowed);
    bool reused=clip.play(host,allowed).submitted!=0;
    auto span=result.submitted?result.lastWall-result.firstWall:-1;
    printf("{\"evidence\":\"stream15_offscreen\",\"submitted\":%u,\"complete\":%d,\"queued_peak\":%u,\"prepared_count\":%u,\"wall_span_us\":%lld,\"stale_reuse\":%d,\"physical_present\":false}\n",
           result.submitted,result.complete,result.queued_peak,result.prepared_count,span,reused);
    return !reused&&result.queued_peak<=4&&(cancel?(result.submitted==30&&!result.complete):
           (result.complete&&result.submitted==count&&span>=14900000&&span<=16000000));
}
#endif
bool movie_clock_tests(){
    using Clock=v9movie::MovieClock;using D=Clock::Decision;
    Clock c;
    if(c.poll(10000,80000,false,0)!=D::due)return false;
    c.accepted(10000);
    if(c.poll(10000,80001,false,0)!=D::stop||
       c.poll(51708,90000,false,0)!=D::wait||
       c.poll(51708,121708,false,0)!=D::due)return false;
    c.accepted(51708);
    if(c.poll(93416,121707,false,0)!=D::stop||
       c.poll(551708,130000,false,0)!=D::stop)return false;
    Clock a;
    if(a.poll(200000,9000,true,190000)!=D::wait||
       a.poll(200000,19000,true,200000)!=D::due)return false;
    a.accepted(200000);
    return a.poll(241708,19001,true,1000)==D::stop&&
           a.poll(241708,19002,true,800000)==D::stop;
}
// Exercise the generic exact-owner call order with real textures but a deliberately
// fake PresentHost. Never creates a window, swap chain, display setter or output.
bool movie_owner_tests(){
    auto open=[](ComPtr<ID3D11Device>& device){
        return SUCCEEDED(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_HARDWARE,nullptr,0,nullptr,0,
               D3D11_SDK_VERSION,&device,nullptr,nullptr));
    };
    ComPtr<ID3D11Device> gpu,foreign;
    if(!open(gpu)||!open(foreign))return false;
    D3D11_TEXTURE2D_DESC desc{3840,2160,1,1,DXGI_FORMAT_B8G8R8A8_UNORM,{1,0},
                              D3D11_USAGE_DEFAULT,D3D11_BIND_RENDER_TARGET};
    Texture good,bad;
    if(FAILED(gpu->CreateTexture2D(&desc,nullptr,&good)))return false;
    desc.Width=16;
    if(FAILED(gpu->CreateTexture2D(&desc,nullptr,&bad)))return false;
    struct DummyOutput {
        bool candidate=true,active=true;unsigned sets=0;
        bool IsCandidate()const{return candidate;}bool IsActive()const{return active;}
        void SetFrame(ID3D11Texture2D*,std::nullptr_t){++sets;}
    } out;
    struct DummyHost {
        ID3D11Device* device;HRESULT hr=S_OK;unsigned calls=0;
        ID3D11Device* GetD3DDevice(){return device;}
        HRESULT PresentHost(DummyOutput& out){++calls;return out.sets==calls?hr:E_FAIL;}
    } res{gpu.Get()};
    bool allow=true;
    auto gate=[&]{return allow;};
    v9movie::OriginalOwnerMovie binding{out,res,gate};auto h=binding.bind();
    auto call=[&](ID3D11Device* d,ID3D11Texture2D* t){
        return h.publish(h.context,d,t,nullptr,[](void*){return 1;});
    };
    if(!call(gpu.Get(),good.Get())||res.calls!=1||out.sets!=1)return false;
    allow=false;
    if(h.admitted(h.context)||call(gpu.Get(),good.Get()))return false;
    allow=true;
    if(call(foreign.Get(),good.Get())||call(gpu.Get(),bad.Get())||res.calls!=1||out.sets!=1)return false;
    out.candidate=false;if(call(gpu.Get(),good.Get()))return false;
    out.candidate=true;res.hr=DXGI_STATUS_OCCLUDED;if(call(gpu.Get(),good.Get()))return false;
    res.hr=S_OK;out.active=false;
    return !call(gpu.Get(),good.Get())&&out.sets==3&&res.calls==3;
}
int tests(){
    if(!movie_clock_tests()||exact_check())return 1;
    Snapshot s{};
    for(auto f:{Fault::app,Fault::profile,Fault::unknown,Fault::timing})
        if(begin_exact(s,true,false,f))return 2;
    for(bool hdr:{true,false})for(bool wcg:{true,false})
        if(!begin_exact(s,hdr,wcg,Fault::none)||!stop_exact(s,Fault::none)||!observed_exact(s,s))return 3;
    for(auto e:{Event::normal,Event::focus,Event::control,Event::observer,Event::signal_failure})
        if(!session(1,e,Fault::none))return 4;
    for(auto f:{Fault::stale,Fault::drift,Fault::readback,Fault::foreign,Fault::policy,Fault::color})
        if(!session(2,Event::focus,f))return 5;
    puts("PASS synthetic only, physical_output_enabled=false");return 0;
}
std::string utf8(const wchar_t* s){
    int n=WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,s,-1,nullptr,0,nullptr,nullptr);
    std::string b(n,0);
    if(!n||!WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,s,-1,b.data(),n,nullptr,nullptr))return {};
    b.pop_back();return b;
}
}
int wmain(int argc,wchar_t** argv){
    if(argc<2)return 64;
    std::wstring cmd=argv[1];
    if(argc==2&&cmd==L"--v9-status-json"){
        puts(R"({"schema":1,"physical_output_enabled":false,"backend":"kodi-exact","reason":"physical_output_disabled"})");
        return 0;
    }
    if(argc==2&&cmd==L"--offscreen-owner-contract")return movie_owner_tests()?0:1;
    if(argc==2&&cmd==L"--self-check")return tests();
    if(argc==10&&cmd==L"--p6-owner-sentinel")return ow::sentinel_entry(argc,argv);
#ifdef YU_V9_STREAM15
    if(argc==3&&(cmd==L"--offscreen-stream15"||cmd==L"--offscreen-stream15-delay"||cmd==L"--offscreen-stream15-stop")){
        auto path=utf8(argv[2]);
        return stream15_offscreen(path.c_str(),v9movie::PreparedStream::motion_count,
            cmd==L"--offscreen-stream15-delay",cmd==L"--offscreen-stream15-stop")?0:1;
    }
#endif
    if(argc==3&&cmd==L"--offline-control")return WaitForSingleObject(parse(argv[2]),25000)==WAIT_OBJECT_0?0:1;
    if(argc==7&&cmd==L"--offline-observer")return observe(argv);
    if(argc==5&&(cmd==L"--offscreen-stream"||cmd==L"--offscreen-stream-stop"||cmd==L"--offscreen-stream-delay"||cmd==L"--offscreen-retained"||cmd==L"--offscreen-retained-stop"||cmd==L"--offscreen-retained-entry-delay"||cmd==L"--offscreen-movie"||cmd==L"--offscreen-movie-stop"||cmd==L"--offscreen-hash-600"||cmd==L"--offscreen-hash"||cmd==L"--offscreen-film"||cmd==L"--offscreen-seek")){
        auto path=utf8(argv[2]),route=utf8(argv[3]);
        wchar_t* end{};auto n=wcstoul(argv[4],&end,10);
        bool streamCommand=cmd==L"--offscreen-stream"||cmd==L"--offscreen-stream-stop"||cmd==L"--offscreen-stream-delay";
        if(path.empty()||!n||n>(streamCommand?v9movie::PreparedStream::motion_count:120u)||*end||(route!="software"&&route!="d3d11va"&&route!="d3d11va-copy"))return 64;
        for(auto dll:{L"avutil-61.dll",L"avcodec-63.dll",L"avformat-63.dll"})
            if(!LoadLibraryW(dll)){fprintf(stderr,"Matching FFmpeg 63 runtime required\n");return 65;}
        if(cmd==L"--offscreen-stream"||cmd==L"--offscreen-stream-stop"||cmd==L"--offscreen-stream-delay"){
            if(n<v9movie::PreparedStream::prefix_count||n>v9movie::PreparedStream::motion_count||
               route!="software"||(cmd==L"--offscreen-stream-stop"&&n<31))return 64;
            return retained_session<v9movie::PreparedStream>(path.c_str(),route.c_str(),n,
                cmd==L"--offscreen-stream-stop",cmd==L"--offscreen-stream-delay")?0:1;
        }
        if(cmd==L"--offscreen-retained"||cmd==L"--offscreen-retained-stop"||cmd==L"--offscreen-retained-entry-delay"){
            if(n>v9movie::PreparedClip::maximum||(cmd==L"--offscreen-retained-stop"&&n<4))return 64;
            return retained_session(path.c_str(),route.c_str(),n,cmd==L"--offscreen-retained-stop",cmd==L"--offscreen-retained-entry-delay")?0:1;
        }
        if(cmd==L"--offscreen-movie"||cmd==L"--offscreen-movie-stop"){
            if(cmd==L"--offscreen-movie-stop"&&n<4)return 64;
            return session(1,Event::normal,Fault::none,path.c_str(),route.c_str(),n,
                false,0,true,cmd==L"--offscreen-movie-stop")?0:1;
        }
        if(!session(1,Event::normal,Fault::none,path.c_str(),route.c_str(),n,cmd==L"--offscreen-hash"||cmd==L"--offscreen-hash-600",cmd==L"--offscreen-hash-600"?600:0))return 1;
        if(cmd==L"--offscreen-seek"&&!session(2,Event::normal,Fault::none,path.c_str(),route.c_str(),n,false,2))return 2;
        return 0;
    }
    return 64;
}
