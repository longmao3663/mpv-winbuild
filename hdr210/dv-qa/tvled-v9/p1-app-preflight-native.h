// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
// Approval-preceding GET-only session. Even success is NOT a physical grant.
#include "p1-app-trial-wire.h"
#include "p1-onetrial-folder.h"
#include "p1-native-observer-bridge.h"
#include "p1-media-source.h"
#include "candidate-pin.h"
#include "../tvled-v8-p6-owner-session.h"
#include <mmdeviceapi.h>
#include <functiondiscoverykeys_devpkey.h>
#include <propvarutil.h>
#include <wrl/client.h>
#include <tlhelp32.h>
#include <filesystem>
#include <cstdio>
#include <string_view>
#include <cwctype>
#pragma comment(lib,"ole32.lib")
#pragma comment(lib,"uuid.lib")
#pragma comment(lib,"propsys.lib")
namespace p1preflight {
namespace sv=tvled_p1::supervision;
namespace old=tvled_v8::p6_owner_session;
using p1app::Digest;using p1app::Nonce;
using Actor=sv::Actor;
// Opening the selected MPLS can require reading dozens of distinct M2TS
// headers. Only that initial load gets a longer budget. Neither of the two
// target/endpoint challenges may rely on an old sample.
constexpr uint64_t request_timeout_ms=8000,idle_limit_ms=180000,startup_limit_ms=90000;
inline constexpr bool physical_authority=false;
struct Scope {
    Nonce nonce{};Digest candidate{},app{},cohort{};std::array<char,41> leaf{};Actor app_actor{};p1app::Media media{};
    bool operator==(const Scope&)const=default;
    bool valid()const{
        return p1app::nz(nonce)&&p1app::nz(candidate)&&p1app::nz(app)&&p1app::nz(cohort)&&
          app_actor.valid()&&app_actor.image==app&&media.valid()&&p1app::get_text(leaf)=="p1-hdmi-"+p1app::hex(nonce);
    }
};
inline std::optional<Scope> from_pins(const p1app::TrustedPins& pin,const Actor& app,const p1app::Media& media){
    Scope s{};if(!pin.valid()||!std::string_view(pin.leaf).starts_with("p1-hdmi-")||
      !p1app::unhex(std::string_view(pin.leaf).substr(8),s.nonce)||
      p1app::hex(s.nonce)!=pin.leaf.substr(8)||!p1app::set_text(s.leaf,pin.leaf))return {};
    s.candidate=pin.candidate;s.app=pin.app;s.cohort=pin.cohort;s.app_actor=app;s.media=media;
    if(!s.valid())return {};return s;
}
enum class Reason:uint32_t {none,scope,source,pending,owner_busy,display,endpoint,stale,transport,mismatch};
struct Reading {
    Digest target{},baseline{},endpoint_hash{},media_identity{};
    std::array<char,128> endpoint{};
    uint64_t begin{},end{};
    Reason reason{Reason::scope};
    bool source_ok{},no_pending{},idle{},display_ok{},endpoint_ok{};
    bool operator==(const Reading&)const=default;
    bool healthy(uint64_t now)const{
        auto name=p1app::get_text(endpoint);Digest digest{};
        return reason==Reason::none&&source_ok&&no_pending&&idle&&display_ok&&endpoint_ok&&
            p1app::nz(target)&&p1app::nz(baseline)&&p1app::nz(media_identity)&&p1app::endpoint_ok(name)&&
            p1app::sha(name.data(),name.size(),digest)&&digest==endpoint_hash&&
            begin&&begin<=end&&end<=now&&end-begin<=1000&&now-begin<=1000;
    }
};
struct Provider {virtual bool initialize(const Scope&){return true;}virtual Reading observe(const Scope&)=0;virtual ~Provider()=default;};
// Read-only directory and owner mutex checks. Never create a lock, consume a
// journal or clear a marker on a preflight request.
inline std::optional<bool> path_exists_readonly(const std::filesystem::path& p){
    const auto a=GetFileAttributesW(p.c_str());if(a!=INVALID_FILE_ATTRIBUTES)return true;
    const auto e=GetLastError();return e==ERROR_FILE_NOT_FOUND||e==ERROR_PATH_NOT_FOUND?std::optional<bool>(false):std::nullopt;
}
inline bool pending_clear(const Scope& scope,const p1kodi_get::Reading& live){
    const std::filesystem::path root(LR"(D:\tvled-workspace\br_dev_dv\qa\p1-play-sessions)");
    auto leaf=p1app::get_text(scope.leaf);std::wstring wide(leaf.begin(),leaf.end());auto approved=root/wide;
    p1app::Handle dir(CreateFileW(approved.c_str(),FILE_LIST_DIRECTORY|FILE_READ_ATTRIBUTES,FILE_SHARE_READ|FILE_SHARE_WRITE,
        nullptr,OPEN_EXISTING,FILE_FLAG_BACKUP_SEMANTICS|FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
    return p1trial::leaf_ok(wide)&&dir.ok()&&p1trial::valid_path_handle(dir.h,approved.wstring())&&
        p1trial::empty(approved.wstring())&&!p1trial::unresolved_playback_journal(live.target,live.state);
}
inline bool owner_idle(){
    for(auto name:{L"Local\\YUPlayer-P1-Kodi-TVLED-OneTrial-v1",L"Local\\KodiExactSingleOwner",
         L"Global\\YUPlayer.TVled.P6.Owner",L"Local\\YUPlayer.TVled.V8.Owner"}){
        p1app::Handle h(OpenMutexW(SYNCHRONIZE,FALSE,name));if(h.ok()||GetLastError()!=ERROR_FILE_NOT_FOUND)return false;
    }return true;
}
inline std::wstring lower(std::wstring_view s){std::wstring r(s);for(auto& c:r)c=wchar_t(std::towlower(c));return r;}
struct SinkIdentity{LUID luid{};UINT id{};std::wstring friendly,path;
    bool operator==(const SinkIdentity& x)const{return luid.LowPart==x.luid.LowPart&&luid.HighPart==x.luid.HighPart&&id==x.id&&friendly==x.friendly&&path==x.path;}
};
inline std::optional<SinkIdentity> sony_sink(){
    DISPLAYCONFIG_PATH_INFO p[2]{};DISPLAYCONFIG_MODE_INFO m[12]{};UINT32 np=2,nm=12;
    if(QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS,&np,p,&nm,m,nullptr)!=ERROR_SUCCESS||np!=1||
       !p[0].targetInfo.targetAvailable||p[0].targetInfo.outputTechnology!=DISPLAYCONFIG_OUTPUT_TECHNOLOGY_HDMI)return {};
    DISPLAYCONFIG_TARGET_DEVICE_NAME n{};n.header={DISPLAYCONFIG_DEVICE_INFO_GET_TARGET_NAME,sizeof n,p[0].targetInfo.adapterId,p[0].targetInfo.id};
    if(DisplayConfigGetDeviceInfo(&n.header)!=ERROR_SUCCESS)return {};
    const auto a=wcsnlen_s(n.monitorFriendlyDeviceName,std::size(n.monitorFriendlyDeviceName));
    const auto b=wcsnlen_s(n.monitorDevicePath,std::size(n.monitorDevicePath));
    if(!a||a==std::size(n.monitorFriendlyDeviceName)||!b||b==std::size(n.monitorDevicePath))return {};
    SinkIdentity s{p[0].targetInfo.adapterId,p[0].targetInfo.id,lower({n.monitorFriendlyDeviceName,a}),lower({n.monitorDevicePath,b})};
    if(!s.friendly.starts_with(L"sony tv"))return {};
    return s;
}
inline std::wstring property_string(IPropertyStore* store,const PROPERTYKEY& key){
    PROPVARIANT v;PropVariantInit(&v);std::wstring result;
    if(SUCCEEDED(store->GetValue(key,&v))&&v.vt==VT_LPWSTR&&v.pwszVal)result=v.pwszVal;
    PropVariantClear(&v);return result;
}
inline bool sony_audio_match(std::wstring_view sink,std::wstring_view friendly,std::wstring_view iface,unsigned form){
    auto name=lower(friendly),device=lower(iface);
    return !sink.empty()&&sink.starts_with(L"sony tv")&&form==DigitalAudioDisplayDevice&&
        (name==sink||name.starts_with(std::wstring(sink)+L" ("))&&
        (device.find(L"nvidia high definition audio")!=std::wstring::npos||
         name.find(L"nvidia high definition audio")!=std::wstring::npos);
}
inline std::optional<std::string> audio_endpoint(const SinkIdentity& sink){
    // Only property stores/endpoint enumeration. Never IMMDevice::Activate,
    // AudioClient initialize, default device change, volume or any sample.
    HRESULT hr=CoInitializeEx(nullptr,COINIT_MULTITHREADED);if(FAILED(hr))return {};
    struct CoEnd{~CoEnd(){CoUninitialize();}} co;
    using Microsoft::WRL::ComPtr;
    ComPtr<IMMDeviceEnumerator> enumerator;
    if(FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator),nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&enumerator))))return {};
    ComPtr<IMMDeviceCollection> devices;
    if(FAILED(enumerator->EnumAudioEndpoints(eRender,DEVICE_STATE_ACTIVE,&devices)))return {};
    UINT count{};if(FAILED(devices->GetCount(&count))||count>128)return {};
    std::optional<std::string> selected;
    for(UINT i=0;i<count;++i){
        ComPtr<IMMDevice> dev;ComPtr<IPropertyStore> store;DWORD state{};
        if(FAILED(devices->Item(i,&dev))||FAILED(dev->GetState(&state))||state!=DEVICE_STATE_ACTIVE||
           FAILED(dev->OpenPropertyStore(STGM_READ,&store)))return {};
        auto name=property_string(store.Get(),PKEY_Device_FriendlyName);
        auto iface=property_string(store.Get(),PKEY_DeviceInterface_FriendlyName);
        PROPVARIANT form;PropVariantInit(&form);
        // Windows SDK mmdeviceapi.h official PKEY_AudioEndpoint_FormFactor,
        // fmtid {1DA5D803-D492-4EDD-8C23-E0C0FFEE7F0E}, pid = 0.
        constexpr PROPERTYKEY form_factor_key{{0x1da5d803,0xd492,0x4edd,{0x8c,0x23,0xe0,0xc0,0xff,0xee,0x7f,0x0e}},0};
        auto rc=store->GetValue(form_factor_key,&form);unsigned ff=UINT_MAX;
        if(SUCCEEDED(rc)&&form.vt==VT_UI4)ff=form.ulVal;PropVariantClear(&form);
        if(!sony_audio_match(sink.friendly,name,iface,ff))continue;
        LPWSTR id=nullptr;if(FAILED(dev->GetId(&id))||!id)return {};struct Free{LPWSTR x;~Free(){CoTaskMemFree(x);}} free{id};
        std::string value="wasapi/";for(auto c:std::wstring_view(id)){if(c<32||c>126)return {};value.push_back(char(c));}
        if(!p1app::endpoint_ok(value)||selected)return {};selected=value;
    }
    return selected;
}
class RealProvider final:public Provider{
    bool begun_{false},runtime_ready_{false};
    candidate_pin::Guard guard_;
    HMODULE bluray_{};std::optional<p1media::Source> source_;
public:
    ~RealProvider()override{if(bluray_)FreeLibrary(bluray_);}
    bool initialize(const Scope& q)override{
        if(!q.valid()||runtime_ready_)return false;
        // Authentic private role only, not the parent JSON stdout.
        FILE* no_stdout=nullptr;if(freopen_s(&no_stdout,"NUL","w",stdout)||!no_stdout)return false;
        if(!guard_.verify(true,false))return false;
        const std::wstring path=std::wstring(candidate_pin::runtime_path)+L"\\libbluray-4.dll";
        // Previously loaded unpinned DLL must not get substituted by delayed
        // libbluray import. Exact path verified and held for both GET rounds.
        bluray_=LoadLibraryExW(path.c_str(),nullptr,LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR|
                                                     LOAD_LIBRARY_SEARCH_SYSTEM32|LOAD_LIBRARY_SEARCH_USER_DIRS);
        wchar_t loaded[32768]{};DWORD n=bluray_?GetModuleFileNameW(bluray_,loaded,DWORD(std::size(loaded))):0;
        if(!n||n>=std::size(loaded)||_wcsicmp(path.c_str(),loaded))return false;
        auto delayed=GetModuleHandleW(L"libbluray-4.dll");
        if(delayed!=bluray_)return false;
        std::string detail;source_=p1media::open(q.media,detail);
        runtime_ready_=true;return true;
    }
    Reading observe(const Scope& q)override{
        Reading r{};try{
        if(!q.valid()||!runtime_ready_)return r;
        r.reason=Reason::source;if(!(r.source_ok=source_&&source_->ready()))return r;
        r.media_identity=source_->identity;
        r.reason=Reason::owner_busy;if(!(r.idle=owner_idle()))return r;
        r.reason=Reason::display;auto sink=sony_sink();if(!sink)return r;
        r.reason=Reason::endpoint;auto endpoint=audio_endpoint(*sink);if(!endpoint)return r;
        p1kodi_get::Reading first{},last{};
        r.reason=Reason::display;
        bool ok=begun_?p1kodi_get::fresh_ordinary(first):p1kodi_get::start(first);
        if(!ok)return r;begun_=true;
        if(!p1kodi_get::fresh_ordinary(last)||first.target!=last.target||first.state!=last.state)return r;
        auto after=sony_sink();if(!after||*after!=*sink)return r;
        r.reason=Reason::endpoint;auto second=audio_endpoint(*after);if(!second||*second!=*endpoint)return r;
        r.reason=Reason::pending;if(!(r.no_pending=pending_clear(q,last)))return r;
        r.reason=Reason::owner_busy;if(!owner_idle()){r.idle=false;return r;}
        r.target=last.target;r.baseline=last.state;r.begin=last.begin;r.end=GetTickCount64();
        r.display_ok=true;r.endpoint_ok=p1app::set_text(r.endpoint,*endpoint)&&
            p1app::sha(endpoint->data(),endpoint->size(),r.endpoint_hash);
        r.reason=Reason::none;if(!r.healthy(GetTickCount64()))r.reason=Reason::stale;
        return r;
        }catch(...){return r;}
    }
};
// Private two-role request/receipt. Same retained actors for both challenges.
struct Encode{
    std::vector<uint8_t> data;
    void n(uint64_t x){for(unsigned i=0;i<8;++i){data.push_back(uint8_t(x));x>>=8;}}
    template<class A>void add(const A&a){data.insert(data.end(),a.begin(),a.end());}
    void actor(const Actor&a){n(a.pid);n(a.birth);n(a.session);add(a.image);}
    void scope(const Scope&s){add(s.nonce);add(s.candidate);add(s.app);add(s.cohort);add(s.leaf);actor(s.app_actor);add(s.media.kind);add(s.media.playlist);add(s.media.path);}
    Digest hash()const{Digest d{};if(!p1app::sha(data.data(),data.size(),d))return {};return d;}
};
struct Request{Scope scope{};unsigned role{};uint64_t seq{};Nonce challenge{};Digest mac{};};
struct Reply{Scope scope{};unsigned role{};uint64_t seq{};Nonce challenge{};Actor actor{};Reading reading{};Digest mac{};};
inline bool hmac(const Encode& e,const Digest& key,Digest& out){
    return BCryptHash(BCRYPT_HMAC_SHA256_ALG_HANDLE,const_cast<PUCHAR>(key.data()),ULONG(key.size()),
        const_cast<PUCHAR>(e.data.data()),ULONG(e.data.size()),out.data(),ULONG(out.size()))==0;
}
inline bool equal_mac(const Digest&a,const Digest&b){unsigned n=0;for(size_t i=0;i<a.size();++i)n|=a[i]^b[i];return !n;}
inline bool seal(Request& q,const Digest& key){Encode e;e.n(0x50315052455131ULL);e.scope(q.scope);e.n(q.role);e.n(q.seq);e.add(q.challenge);return hmac(e,key,q.mac);}
inline bool seal(Reply& q,const Digest& key){
    Encode e;e.n(0x50315052455031ULL);e.scope(q.scope);e.n(q.role);e.n(q.seq);e.add(q.challenge);e.actor(q.actor);
    auto& r=q.reading;e.add(r.target);e.add(r.baseline);e.add(r.endpoint_hash);e.add(r.media_identity);e.add(r.endpoint);e.n(r.begin);e.n(r.end);
    e.n(uint32_t(r.reason));e.n(r.source_ok);e.n(r.no_pending);e.n(r.idle);e.n(r.display_ok);e.n(r.endpoint_ok);return hmac(e,key,q.mac);
}
inline Digest publisher(const Reply& q){Encode e;e.n(0x503150554231ULL);e.scope(q.scope);e.n(q.role);e.actor(q.actor);return e.hash();}
struct Mailbox{uint32_t magic{};Scope scope{};Actor issuer{},actor{};unsigned role{};Digest secret{};
    volatile LONG state{};Request request{};Reply reply{};};
inline Actor identity(HANDLE h,const Digest& image){
    const auto x=old::identify(h);return {x.pid,x.birth,x.session,image};
}
inline bool live_actor(HANDLE h,const Actor& a){return a.valid()&&identity(h,a.image)==a&&old::same_image(h)&&WaitForSingleObject(h,0)==WAIT_TIMEOUT;}
inline std::wstring self_path(){return p1app::process_path(GetCurrentProcess());}
inline DWORD parent_pid(){
    p1app::Handle snapshot(CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS,0));if(!snapshot.ok())return 0;
    PROCESSENTRY32W row{};row.dwSize=sizeof row;
    if(!Process32FirstW(snapshot.h,&row))return 0;
    do{if(row.th32ProcessID==GetCurrentProcessId())return row.th32ParentProcessID;}while(Process32NextW(snapshot.h,&row));
    return 0;
}
inline bool live_app(HANDLE h,const Actor& a){
    return a.valid()&&identity(h,a.image)==a&&WaitForSingleObject(h,0)==WAIT_TIMEOUT;
}
inline std::optional<Digest> hash_self(){
    auto path=self_path();p1app::Handle h(CreateFileW(path.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
    Digest d{};if(!h.ok()||!p1app::canonical_file(h.h,path)||!p1app::hash_locked(h.h,d))return {};return d;
}
inline int role_entry(int argc,wchar_t** v,Provider& provider){
    if(argc!=11||wcscmp(v[1],L"--p1-app-preflight-role-v1")||wcscmp(v[10],L"readonly-pinned-v1"))return 64;
    if(wcscmp(v[2],L"0")&&wcscmp(v[2],L"1"))return 64;const unsigned role=unsigned(v[2][0]-L'0');
    HANDLE mapping{},request{},reply{},ready{},shutdown{},parent{},app{};
    HANDLE* dest[]{&mapping,&request,&reply,&ready,&shutdown,&parent,&app};
    for(size_t i=0;i<std::size(dest);++i)if(!p1app::parse_handle(v[3+i],*dest[i]))return 64;
    p1app::View view(MapViewOfFile(mapping,FILE_MAP_ALL_ACCESS,0,0,sizeof(Mailbox)));if(!view.p)return 65;
    auto* box=static_cast<Mailbox*>(view.p);auto hash=hash_self();
    if(!hash||box->magic!=0x50315031||!box->scope.valid()||box->scope.candidate!=*hash||box->role!=role||
       box->actor!=identity(GetCurrentProcess(),*hash)||box->issuer.image!=*hash||!live_actor(parent,box->issuer)||!p1app::nz(box->secret))return 65;
    const Scope scope=box->scope;const Actor me=box->actor;const Digest secret=box->secret;
    auto app_lock=p1app::lock_image(p1app::process_path(app),scope.app);
    if(!app_lock.ok()||!live_app(app,scope.app_actor)||scope.app_actor.session!=me.session||scope.app_actor.birth>=box->issuer.birth)return 65;
    if(!provider.initialize(scope)||!live_app(app,scope.app_actor)||!SetEvent(ready))return 70;
    uint64_t last=0;Nonce first{};HANDLE waits[]{parent,shutdown,request,app};
    for(;;){
        auto w=WaitForMultipleObjects(4,waits,FALSE,DWORD(idle_limit_ms));
        if(w==WAIT_OBJECT_0||w==WAIT_OBJECT_0+1||w==WAIT_OBJECT_0+3)return 0;
        if(w!=WAIT_OBJECT_0+2||InterlockedCompareExchange(&box->state,1,1)!=1)return 66;
        MemoryBarrier();auto q=box->request;auto original=q.mac;
        if(q.scope!=scope||q.role!=role||q.seq!=last+1||q.seq>2||!p1app::nz(q.challenge)||
           q.challenge==scope.nonce||q.challenge==first||!live_app(app,scope.app_actor)||!seal(q,secret)||!equal_mac(q.mac,original))return 67;
        if(!last)first=q.challenge;
        Reply r{scope,role,q.seq,q.challenge,me,provider.observe(scope),{}};
        if(!seal(r,secret))return 68;
        box->reply=r;MemoryBarrier();InterlockedExchange(&box->state,2);
        if(!SetEvent(reply))return 69;++last;
    }
}
inline int role_entry(int argc,wchar_t** v){RealProvider p;return role_entry(argc,v,p);}
class Child{
    old::Handle mapping_,request_,reply_,ready_;old::LaunchedRole process_;Mailbox* box_{};
    Scope scope_{};Actor actor_{};Digest secret_{};unsigned role_{};
public:
    ~Child(){if(box_)UnmapViewOfFile(box_);SecureZeroMemory(secret_.data(),secret_.size());}
    Child()=default;Child(const Child&)=delete;
    HANDLE handle()const noexcept{return process_.process.h;}
    const Actor& actor()const noexcept{return actor_;}
    bool start(unsigned role,const Scope& scope,HANDLE shutdown,HANDLE parent,HANDLE app){
        if(box_||role>1)return false;scope_=scope;role_=role;
        mapping_=old::Handle(CreateFileMappingW(INVALID_HANDLE_VALUE,nullptr,PAGE_READWRITE,0,sizeof(Mailbox),nullptr));
        request_=old::Handle(CreateEventW(nullptr,FALSE,FALSE,nullptr));reply_=old::Handle(CreateEventW(nullptr,FALSE,FALSE,nullptr));ready_=old::Handle(CreateEventW(nullptr,TRUE,FALSE,nullptr));
        if(!mapping_.ok()||!request_.ok()||!reply_.ok()||!ready_.ok())return false;
        box_=static_cast<Mailbox*>(MapViewOfFile(mapping_.h,FILE_MAP_ALL_ACCESS,0,0,sizeof(Mailbox)));if(!box_)return false;
        if(!old::random_secret(secret_))return false;
        *box_=Mailbox{};box_->magic=0x50315031;box_->scope=scope;box_->role=role;box_->secret=secret_;box_->issuer=identity(GetCurrentProcess(),scope.candidate);
        std::vector<HANDLE> handles{mapping_.h,request_.h,reply_.h,ready_.h,shutdown,parent,app};
        std::wstring args=L"--p1-app-preflight-role-v1 "+std::to_wstring(role);
        for(auto h:handles)args+=L" "+old::handle_argument(h);args+=L" readonly-pinned-v1";
        if(!old::launch_suspended(self_path(),args,handles,process_))return false;
        actor_=identity(process_.process.h,scope.candidate);box_->actor=actor_;MemoryBarrier();
        return actor_.valid()&&ResumeThread(process_.thread.h)!=DWORD(-1);
    }
    bool ready(uint64_t until)const{
        const auto now=GetTickCount64();HANDLE waits[]{ready_.h,handle()};
        return now<until&&WaitForMultipleObjects(2,waits,FALSE,DWORD(until-now))==WAIT_OBJECT_0&&live_actor(handle(),actor_);
    }
    bool send(uint64_t seq,const Nonce& challenge){
        if(!box_||!live_actor(handle(),actor_)||InterlockedCompareExchange(&box_->state,0,0)!=0)return false;
        Request q{scope_,role_,seq,challenge,{}};if(!seal(q,secret_))return false;
        box_->request=q;MemoryBarrier();InterlockedExchange(&box_->state,1);return SetEvent(request_.h)!=FALSE;
    }
    bool receive(uint64_t seq,const Nonce& challenge,uint64_t until,Reply& r){
        HANDLE wait[]{reply_.h,handle()};auto now=GetTickCount64();
        if(now>=until||WaitForMultipleObjects(2,wait,FALSE,DWORD(until-now))!=WAIT_OBJECT_0||
           !live_actor(handle(),actor_)||InterlockedCompareExchange(&box_->state,2,2)!=2)return false;
        MemoryBarrier();r=box_->reply;InterlockedExchange(&box_->state,0);auto copy=r;
        return r.scope==scope_&&r.role==role_&&r.seq==seq&&r.challenge==challenge&&r.actor==actor_&&seal(copy,secret_)&&equal_mac(copy.mac,r.mac);
    }
};
struct Pair {
    Reply guardian{},native{};Reason reason{Reason::transport};
    bool good()const{return reason==Reason::none;}
};
inline const char* reason_name(Reason reason){
    switch(reason){
        case Reason::none:return "ok";case Reason::scope:return "scope";case Reason::source:return "source";
        case Reason::pending:return "pending_journal";case Reason::owner_busy:return "owner_busy";case Reason::display:return "display_not_readable";
        case Reason::endpoint:return "endpoint_not_unique_or_inactive";case Reason::stale:return "stale";case Reason::transport:return "ipc";default:return "role_mismatch";
    }
}
class Session{
    Scope scope_{};std::array<Child,2> child_{};p1app::Handle shutdown_,parent_,image_lock_,app_lock_,app_process_;
    uint64_t last_{};Nonce first_{};Pair initial_{};bool valid_{false};
public:
    Session()=default;Session(const Session&)=delete;
    ~Session(){if(shutdown_.ok())SetEvent(shutdown_.h);for(auto& c:child_)if(c.handle())WaitForSingleObject(c.handle(),1000);}
    bool start(const p1app::TrustedPins& pins,const p1app::Media& media){
        if(valid_||shutdown_.ok()||!pins.valid()||_wcsicmp(self_path().c_str(),pins.candidate_path.c_str()))return false;
        auto pid=parent_pid();if(!pid)return false;
        app_process_=p1app::Handle(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION|SYNCHRONIZE,FALSE,pid));auto who=identity(app_process_.h,pins.app);
        auto mine=identity(GetCurrentProcess(),pins.candidate);
        if(!live_app(app_process_.h,who)||who.session!=mine.session||who.birth>=mine.birth||
           _wcsicmp(p1app::process_path(app_process_.h).c_str(),pins.app_path.c_str()))return false;
        auto q=from_pins(pins,who,media);if(!q)return false;
        scope_=*q;image_lock_=p1app::lock_image(pins.candidate_path,pins.candidate);app_lock_=p1app::lock_image(pins.app_path,pins.app);
        // Retained file SHA locks are prerequisite; native core supplies only
        // separately verified/pinned input, not a caller-provided plan.
        if(!image_lock_.ok()||!app_lock_.ok())return false;
        shutdown_=p1app::Handle(CreateEventW(nullptr,TRUE,FALSE,nullptr));if(!shutdown_.ok())return false;
        if(!DuplicateHandle(GetCurrentProcess(),GetCurrentProcess(),GetCurrentProcess(),&parent_.h,
           PROCESS_QUERY_LIMITED_INFORMATION|SYNCHRONIZE,FALSE,0))return false;
        const auto startup_until=GetTickCount64()+startup_limit_ms;
        if(!child_[0].start(0,scope_,shutdown_.h,parent_.h,app_process_.h)||!child_[1].start(1,scope_,shutdown_.h,parent_.h,app_process_.h)||
           child_[0].actor().pid==child_[1].actor().pid||!child_[0].ready(startup_until)||!child_[1].ready(startup_until)||!live_app(app_process_.h,scope_.app_actor))return false;
        valid_=true;return true;
    }
    const Scope& scope()const noexcept{return scope_;}
    Pair round(const Nonce& challenge){
        Pair out{};if(!valid_||!live_app(app_process_.h,scope_.app_actor)||last_>=2||!p1app::nz(challenge)||challenge==first_||challenge==scope_.nonce){valid_=false;return out;}
        const auto seq=last_+1,until=GetTickCount64()+request_timeout_ms;
        auto fail=[&](Reason r){out.reason=r;valid_=false;return out;};
        // Send both before receiving either. Roles read independently, not two
        // consecutive requests to the same process.
        if(!child_[0].send(seq,challenge)||!child_[1].send(seq,challenge)||
           !child_[0].receive(seq,challenge,until,out.guardian)||!child_[1].receive(seq,challenge,until,out.native))return fail(Reason::transport);
        if(!live_app(app_process_.h,scope_.app_actor))return fail(Reason::transport);
        auto now=GetTickCount64();auto& a=out.guardian.reading;auto& b=out.native.reading;
        if(!a.healthy(now))return fail(a.reason==Reason::none?Reason::stale:a.reason);
        if(!b.healthy(now))return fail(b.reason==Reason::none?Reason::stale:b.reason);
        if(a.target!=b.target||a.baseline!=b.baseline||a.endpoint!=b.endpoint||a.endpoint_hash!=b.endpoint_hash||a.media_identity!=b.media_identity||
           out.guardian.actor.pid==out.native.actor.pid||!p1app::nz(publisher(out.guardian))||!p1app::nz(publisher(out.native))||publisher(out.guardian)==publisher(out.native))return fail(Reason::mismatch);
        out.reason=Reason::none;
        if(!last_){first_=challenge;initial_=out;}
        else if(a.target!=initial_.guardian.reading.target||a.baseline!=initial_.guardian.reading.baseline||
          a.endpoint!=initial_.guardian.reading.endpoint||a.media_identity!=initial_.guardian.reading.media_identity||publisher(out.guardian)!=publisher(initial_.guardian)||
          publisher(out.native)!=publisher(initial_.native))return fail(Reason::mismatch);
        last_=seq;return out;
    }
};
inline std::string role_json(const Reply& q){
    // Fixed canonical order. Status digests are SHA256 of these exact UTF8 bytes.
    return "{\"role\":\""+std::string(q.role?"native":"guardian")+"\",\"nonce\":\""+p1app::hex(q.challenge)+
      "\",\"image_sha\":\""+p1app::hex(q.scope.candidate)+"\",\"cohort_sha\":\""+p1app::hex(q.scope.cohort)+
      "\",\"source\":\""+p1app::hex(q.scope.media.request_hash())+p1app::hex(q.reading.media_identity)+"\",\"start_us\":0,\"publisher\":\""+p1app::hex(publisher(q))+
      "\",\"sequence\":"+std::to_string(q.seq)+",\"baseline\":\""+p1app::hex(q.reading.baseline)+
      "\",\"endpoint\":\""+p1app::hex(q.reading.endpoint_hash)+
      "\",\"read_only\":true,\"healthy\":true,\"no_pending_journal\":true,\"owner_idle\":true,\"setter_calls\":0,\"physical_attempts\":0}";
}
inline std::string json(const Pair& pair,const Scope& scope,const Nonce& challenge){
    const std::string prefix="{\"schema\":1,\"kind\":\"p1-trial-preflight\",\"challenge\":\""+p1app::hex(challenge)+
       "\",\"approved_nonce\":\""+p1app::hex(scope.nonce)+"\",\"approved_leaf\":\""+p1app::get_text(scope.leaf)+
       "\",\"app_image_sha\":\""+p1app::hex(scope.app)+"\",\"app_pid\":"+std::to_string(scope.app_actor.pid)+
       ",\"app_birth\":"+std::to_string(scope.app_actor.birth)+",\"app_session\":"+std::to_string(scope.app_actor.session)+
       ",\"physical_admission\":false,\"setters\":0";
    if(!pair.good())return prefix+",\"healthy\":false,\"reason\":\""+reason_name(pair.reason)+"\"}";
    auto a=role_json(pair.guardian),b=role_json(pair.native);Digest ah{},bh{};
    if(!p1app::sha(a.data(),a.size(),ah)||!p1app::sha(b.data(),b.size(),bh))return prefix+",\"healthy\":false,\"reason\":\"digest\"}";
    return prefix+",\"healthy\":true,\"target\":\""+p1app::hex(pair.guardian.reading.target)+
        "\",\"endpoint_id\":\""+p1app::get_text(pair.guardian.reading.endpoint)+"\",\"guardian_report_sha\":\""+p1app::hex(ah)+
        "\",\"native_report_sha\":\""+p1app::hex(bh)+"\",\"guardian\":"+a+",\"native\":"+b+"}";
}
inline bool challenge_line(std::string_view line,Nonce& n){
    if(line.size()!=34||!line.starts_with("P "))return false;
    return p1app::unhex(line.substr(2),n)&&p1app::nz(n)&&p1app::hex(n)==line.substr(2);
}
inline bool read_challenge(HANDLE in,uint64_t deadline,Nonce& n){
    std::string line;while(GetTickCount64()<deadline){
        DWORD available{};if(!p1app::peek(in,available))return false;if(!available){Sleep(10);continue;}
        char c{};DWORD read{};if(!ReadFile(in,&c,1,&read,nullptr)||read!=1)return false;
        if(c=='\n')return challenge_line(line,n);if(c<' '||c>'~'||line.size()>=34)return false;line+=c;
    }return false;
}
inline int serve(const p1app::TrustedPins& pins,const p1app::Media& media){
    Session session;if(!session.start(pins,media))return 65;
    auto in=GetStdHandle(STD_INPUT_HANDLE),out=GetStdHandle(STD_OUTPUT_HANDLE);
    if(!in||!out||GetFileType(in)!=FILE_TYPE_PIPE||GetFileType(out)!=FILE_TYPE_PIPE)return 64;
    for(unsigned i=0;i<2;++i){
        Nonce challenge{};if(!read_challenge(in,GetTickCount64()+idle_limit_ms,challenge))return 64;
        auto pair=session.round(challenge);auto line=json(pair,session.scope(),challenge)+"\n";
        if(!p1app::write_exact(out,line.data(),DWORD(line.size())))return 65;
        if(!pair.good())return 65;
    }return 0;
}
} // namespace p1preflight
