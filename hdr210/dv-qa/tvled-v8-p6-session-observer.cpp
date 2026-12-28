// SPDX-License-Identifier: GPL-2.0-or-later
// P6 long-lived independent GET observer transport. No display setters or
// authority issuer. Every state field is explicitly encoded, never raw C++ memory.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <nvapi.h>
#include <bcrypt.h>
#include <vector>
#include <array>
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <limits>
#include "tvled-v8-p6-session-observer.h"
#ifdef TVLED_P63_FAKE
#include "tvled-v8-p6-fake.h"
#else
#include "tvled-link-observer.inc"
#endif

namespace tvled_v8::p6_session_observer {
namespace {
using namespace p6_native_timing;
constexpr uint32_t magic=0x4f365056,version=1, max_frame=12000;
enum Message : uint32_t { hello=1, get=2, reply=3, finish=4 };
struct Handle {
    HANDLE h{};
    Handle()=default;explicit Handle(HANDLE x):h(x){}
    ~Handle(){reset();}
    void reset(){if(h&&h!=INVALID_HANDLE_VALUE)CloseHandle(h);h=nullptr;}
    bool valid()const{return h&&h!=INVALID_HANDLE_VALUE;}
    Handle(const Handle&)=delete;
    Handle&operator=(const Handle&)=delete;
};
Actor identity(HANDLE p){
    if(!p)return{}; // GetCurrentProcess pseudo-handle is intentionally valid here.
    FILETIME a{},b{},c{},d{};DWORD pid=GetProcessId(p),session{};
    if(!pid||!GetProcessTimes(p,&a,&b,&c,&d)||!ProcessIdToSessionId(pid,&session))return{};
    return{pid,(uint64_t(a.dwHighDateTime)<<32)|a.dwLowDateTime,session};
}
bool running(HANDLE h){return h&&h!=INVALID_HANDLE_VALUE&&WaitForSingleObject(h,0)==WAIT_TIMEOUT;}
bool hex(const std::string&s,size_t n){
    if(s.size()!=n)return false;for(char c:s)if(!(c>='0'&&c<='9')&&!(c>='a'&&c<='f'))return false;return true;
}
std::string lowercase(std::string s){for(char&c:s)if(c>='A'&&c<='F')c+=32;return s;}
std::string hash_file(HANDLE file) {
    BCRYPT_ALG_HANDLE a{};BCRYPT_HASH_HANDLE h{};DWORD n{},ret{};std::vector<UCHAR> object;
    UCHAR digest[32]{};std::string out;
    LARGE_INTEGER z{},size{};
    if(!GetFileSizeEx(file,&size)||size.QuadPart<=0||size.QuadPart>33554432||
       !SetFilePointerEx(file,z,nullptr,FILE_BEGIN)||
       BCryptOpenAlgorithmProvider(&a,BCRYPT_SHA256_ALGORITHM,nullptr,0)<0)return {};
    if(BCryptGetProperty(a,BCRYPT_OBJECT_LENGTH,(PUCHAR)&n,sizeof(n),&ret,0)>=0&&n&&n<1048576){
        object.resize(n);
        if(BCryptCreateHash(a,&h,object.data(),n,nullptr,0,0)>=0){
            std::array<UCHAR,32768> b{};DWORD got{};uint64_t total=0;bool ok=true;
            while(total<uint64_t(size.QuadPart)){
                if(!ReadFile(file,b.data(),DWORD(b.size()),&got,nullptr)||!got||
                   BCryptHashData(h,b.data(),got,0)<0){ok=false;break;}
                total+=got;
            }
            if(ok&&total==uint64_t(size.QuadPart)&&BCryptFinishHash(h,digest,32,0)>=0){
                constexpr char chars[]="0123456789abcdef";
                for(auto x:digest){out+=chars[x>>4];out+=chars[x&15];}
            }
        }
    }
    if(h)BCryptDestroyHash(h);BCryptCloseAlgorithmProvider(a,0);return out;
}
struct Writer {
    static constexpr bool decoding=false;
    std::vector<uint8_t> b; bool ok=true;
    void u(uint64_t n,unsigned bytes){if(b.size()+bytes>max_frame){ok=false;return;}
        for(unsigned i=0;i<bytes;i++)b.push_back(uint8_t(n>>(8*i)));}
    void v(unsigned x){u(x,4);}void v(int x){u(uint32_t(x),4);}
    void v(uint64_t x){u(x,8);}void v(bool x){u(x?1:0,1);}
    void v(const std::string& s){if(s.size()>1024||s.find('\0')!=s.npos||b.size()+4+s.size()>max_frame){ok=false;return;}
        v(unsigned(s.size()));b.insert(b.end(),s.begin(),s.end());}
};
struct Reader {
    static constexpr bool decoding=true;
    const std::vector<uint8_t>& b;size_t at{};bool ok=true;
    uint64_t u(unsigned n){if(at>b.size()||n>b.size()-at){ok=false;return 0;}
        uint64_t r=0;for(unsigned i=0;i<n;i++)r|=uint64_t(b[at++])<<(8*i);return r;}
    void v(unsigned& x){x=unsigned(u(4));}void v(int& x){x=int(int32_t(u(4)));}
    void v(uint64_t& x){x=u(8);}void v(bool& x){auto n=u(1);if(n>1)ok=false;x=n==1;}
    void v(std::string&s){unsigned n{};v(n);if(!ok||n>1024||n>b.size()-at){ok=false;return;}
        s.assign(reinterpret_cast<const char*>(b.data()+at),n);at+=n;if(s.find('\0')!=s.npos)ok=false;}
    bool done()const{return ok&&at==b.size();}
};
template<class W,class...T> void vals(W&w,T&...x){(w.v(x),...);}
template<class W,class T> void optional(W&w,std::optional<T>& x){
    bool present=x.has_value();w.v(present);
    if constexpr(W::decoding){if(present)x.emplace();else x.reset();}
    if(present&&x)w.v(*x);
}
template<class W,class T,class F> void reading(W&w,Reading<T>&x,F fields){
    optional(w,x.status);bool present=x.value.has_value();w.v(present);
    if constexpr(W::decoding){if(present)x.value.emplace();else x.value.reset();}
    if(present&&x.value)fields(w,*x.value);
    if(present&&(!x.status||*x.status!=0))w.ok=false;
}
template<class W> void actor_fields(W&w,Actor& a){vals(w,a.pid,a.birth,a.session);}
template<class W> void state(W&w,HdmiLinkState&s){
    vals(w,s.begin_ms,s.end_ms,s.stable_target);
    reading(w,s.identity,[](auto&x,auto&v){vals(x,v.adapter_hi,v.adapter_lo,v.source_id,v.target_id,v.nv_id,v.hdmi,v.gdi,v.path);});
    reading(w,s.os_timing,[](auto&x,auto&v){vals(x,v.width,v.height,v.total_width,v.total_height,v.refresh_num,v.refresh_den,
      v.desktop_width,v.desktop_height,v.path_num,v.path_den,v.rotation,v.scaling,v.scanline,v.hfreq_num,v.hfreq_den,
      v.desktop_pixel_format,v.path_technology,v.desktop_x,v.desktop_y,v.pclk_hz);});
    reading(w,s.windows,[](auto&x,auto&v){vals(x,v.hdr_user,v.wcg_user,v.hdr_supported,v.wcg_supported,
      v.limited_by_policy,v.active_mode,v.encoding,v.bpc);});
    reading(w,s.hdr,[](auto&x,auto&v){vals(x,v.mode,v.format,v.range,v.bpc);});
    reading(w,s.output,[](auto&x,auto&v){x.v(v);});
    reading(w,s.color,[](auto&x,auto&v){vals(x,v.format,v.range,v.colorimetry,v.bpc,v.policy,v.depth);});
    reading(w,s.timing,[](auto&x,auto&v){vals(x,v.width,v.height,v.total_width,v.total_height,v.hborder,v.vborder,v.hfront,v.vfront,
      v.hsync,v.vsync,v.hpol,v.vpol,v.interlaced,v.pclk_10khz,v.rr_millihz,v.status_bits,v.flags,v.logical_rr,v.aspect,v.repetition,v.name);});
    reading(w,s.vrr,[](auto&x,auto&v){vals(x,v.enabled,v.in_mode,v.possible,v.requested,v.indicator);});
    reading(w,s.avi,[](auto&x,auto&v){vals(x,v.vic,v.space,v.colorimetry,v.extended_colorimetry,
      v.rgb_range,v.ycc_range,v.pixel_repeat,v.it_content,v.content_type);});
}
template<class W> void calls(W&w,TargetCalls& c){
    optional(w,c.sizes);optional(w,c.paths);optional(w,c.source_name);optional(w,c.target_name);optional(w,c.display_id);w.v(c.active_paths);
}
template<class W> void meta(W&w,SampleMeta&m){calls(w,m.first);calls(w,m.last);w.v(m.init);optional(w,m.unload);w.v(m.reason);}
TargetCalls convert(const obs::Calls&c){return{c.sizes,c.paths,c.source_name,c.target_name,c.display_id,c.active_paths};}
SampleMeta convert(const obs::Result&r){return{convert(r.first),convert(r.last),r.init,r.unload,r.reason};}
bool calls_good(const TargetCalls& c){return c.sizes==0&&c.paths==0&&c.source_name==0&&c.target_name==0&&c.display_id==0&&c.active_paths==1;}
bool meta_good(const SampleMeta&m){return m.init==0&&m.unload==0&&m.reason.empty()&&calls_good(m.first)&&calls_good(m.last);}
struct Key{uint64_t hi{},lo{},generation{},until{};Actor owner{},observer{};};
template<class W> void key_fields(W&w,Key&k){vals(w,k.hi,k.lo,k.generation,k.until);actor_fields(w,k.owner);actor_fields(w,k.observer);}
bool same(Key a,Key b){return a.hi==b.hi&&a.lo==b.lo&&a.generation==b.generation&&a.until==b.until&&a.owner==b.owner&&a.observer==b.observer;}
bool key_valid(const Key&k,uint64_t now){
    return(k.hi||k.lo)&&k.generation&&k.until>now&&k.until-now<=23000&&k.owner.valid()&&k.observer.valid()&&
        k.owner.pid!=k.observer.pid&&k.owner.session==k.observer.session;
}
template<class W> void common(W&w,uint32_t&type,Key&k){uint32_t m=magic,v=version;vals(w,m,v,type);
    if(m!=magic||v!=version)w.ok=false;key_fields(w,k);}
bool add_time(uint64_t now,uint64_t until,uint64_t n){return now<until&&n<until-now;}
bool sony(const HdmiLinkState&s){
    if(!s.stable_target||!s.identity.known()||!s.identity.value->hdmi)return false;
#ifdef TVLED_P63_FAKE
    return s.identity.value->path=="fixture-SNYB905";
#else
    const auto&id=*s.identity.value;LUID l{};l.HighPart=LONG(id.adapter_hi);l.LowPart=id.adapter_lo;
    auto n=obs::request<DISPLAYCONFIG_TARGET_DEVICE_NAME>(DISPLAYCONFIG_DEVICE_INFO_GET_TARGET_NAME,l,id.target_id);
    return DisplayConfigGetDeviceInfo(&n.header)==ERROR_SUCCESS&&
        obs::utf8(n.monitorDevicePath)==id.path&&_wcsnicmp(n.monitorFriendlyDeviceName,L"SONY TV",7)==0;
#endif
}
// Each transfer owns heap storage that survives overlapped cancellation.
// Session closes permanently on error. A non-completing cancel is quarantined
// without reusing the buffer; process exit frees it. No writes to display.
struct Io {OVERLAPPED ov{};std::vector<uint8_t> bytes;~Io(){if(ov.hEvent)CloseHandle(ov.hEvent);}};
bool transfer(HANDLE pipe,HANDLE peer,bool write,uint8_t* data,DWORD length,uint64_t until,DWORD&count){
    auto now=GetTickCount64();if(!running(peer)||now>=until||!length||length>max_frame+4)return false;
    auto io=std::make_unique<Io>();io->ov.hEvent=CreateEventW(nullptr,TRUE,FALSE,nullptr);if(!io->ov.hEvent)return false;
    io->bytes.resize(length);if(write)std::memcpy(io->bytes.data(),data,length);
    DWORD n{};BOOL done=write?WriteFile(pipe,io->bytes.data(),length,&n,&io->ov):
        ReadFile(pipe,io->bytes.data(),length,&n,&io->ov);
    if(!done&&GetLastError()==ERROR_IO_PENDING){
        HANDLE waits[]{io->ov.hEvent,peer};now=GetTickCount64();
        auto rc=WaitForMultipleObjects(2,waits,FALSE,DWORD(now>=until?0:until-now));
        if(rc==WAIT_OBJECT_0)done=GetOverlappedResult(pipe,&io->ov,&n,FALSE);
        else {
            CancelIoEx(pipe,&io->ov);
            if(WaitForSingleObject(io->ov.hEvent,100)!=WAIT_OBJECT_0)(void)io.release();
            return false;
        }
    }
    if(!done||!n||n>length||GetTickCount64()>=until||!running(peer))return false;
    if(!write)std::memcpy(data,io->bytes.data(),n);count=n;return true;
}
bool read_exact(HANDLE pipe,HANDLE peer,uint8_t* d,DWORD size,uint64_t until){
    DWORD got=0;while(size){if(!transfer(pipe,peer,false,d,size,until,got))return false;d+=got;size-=got;}return true;
}
bool send(HANDLE pipe,HANDLE peer,const Writer&w,uint64_t until){
    if(!w.ok||w.b.empty()||w.b.size()>max_frame)return false;
    auto n=uint32_t(w.b.size());std::vector<uint8_t> packet;
    for(unsigned i=0;i<4;i++)packet.push_back(uint8_t(n>>(8*i)));
    packet.insert(packet.end(),w.b.begin(),w.b.end());DWORD at=0,got{};
    while(at<packet.size()){if(!transfer(pipe,peer,true,packet.data()+at,DWORD(packet.size()-at),until,got))return false;at+=got;}return true;
}
bool receive(HANDLE pipe,HANDLE peer,std::vector<uint8_t>&r,uint64_t until){
    uint8_t b[4]{};if(!read_exact(pipe,peer,b,4,until))return false;
    uint32_t n=uint32_t(b[0])|(uint32_t(b[1])<<8)|(uint32_t(b[2])<<16)|(uint32_t(b[3])<<24);
    if(!n||n>max_frame)return false;r.resize(n);return read_exact(pipe,peer,r.data(),n,until);
}
bool number(const char*s,uint64_t& out){
    if(!s||!*s||std::strlen(s)>20)return false;
    out=0;for(;*s;++s){if(*s<'0'||*s>'9'||out>(UINT64_MAX-uint64_t(*s-'0'))/10)return false;out=out*10+uint64_t(*s-'0');}
    return true;
}
int observer_child(int argc,char** argv){
    if(argc!=11||std::strcmp(argv[1],"--p6-session-child"))return 64;
    Key k{};uint64_t parent_handle{},pipe_handle{};
    if(!number(argv[2],k.hi)||!number(argv[3],k.lo)||!number(argv[4],k.generation)||!number(argv[5],k.until)||
       !number(argv[6],k.owner.pid)||!number(argv[7],k.owner.birth)||!number(argv[8],k.owner.session)||
       !number(argv[9],parent_handle)||!number(argv[10],pipe_handle)||parent_handle>UINTPTR_MAX||pipe_handle>UINTPTR_MAX)return 64;
    HANDLE parent=(HANDLE)uintptr_t(parent_handle),pipe=(HANDLE)uintptr_t(pipe_handle);
    k.observer=identity(GetCurrentProcess());
    if(!key_valid(k,GetTickCount64())||!running(parent)||!(identity(parent)==k.owner)||
       k.owner.session!=WTSGetActiveConsoleSessionId()||GetFileType(pipe)!=FILE_TYPE_PIPE)return 3;
#ifdef TVLED_P63_FAKE
    if(!obs::connect(k.hi,k.lo,false))return 3;
#endif
    Writer h;uint32_t code=hello;common(h,code,k);if(!send(pipe,parent,h,k.until))return 4;
    uint64_t last_op=0,seq=0,last_end=0;HdmiLinkState endpoint{},previous{},ordinary{};
    for(;;){
        std::vector<uint8_t> frame;if(!receive(pipe,parent,frame,k.until))return 5;
        Reader r{frame};Key incoming{};uint32_t message{};common(r,message,incoming);
        if(!r.ok||!same(incoming,k)||!(identity(parent)==k.owner)||!running(parent)||
           k.owner.session!=WTSGetActiveConsoleSessionId())return 6;
        if(message==finish)return r.done()?0:6;
        uint64_t op{},until{};unsigned expected{};vals(r,op,until,expected);
        if(message!=get||!r.done()||op<=last_op||seq>UINT64_MAX-2||until>k.until||
           !add_time(GetTickCount64(),until,100)||expected>8||(!last_op&&expected!=0))return 6;
        // Transition codes 4..7 correspond to Action. 8 is a documented
        // rejected Try. Allow only the exact previous state, expected state
        // and listed transients. Unknown samples invalidate the session.
        const auto started=GetTickCount64();
        // Sony trace indices 398, 400 and 730 are complete but mixed
        // cross-API reads. Only permit the exact, direction-specific shape
        // while polling. They never satisfy reached() or leave this process.
        auto transient=[&](const HdmiLinkState&v){
            if(!same_target(endpoint,v))return false;
            if(expected==4){
                auto mixed=endpoint;
                mixed.windows.value->hdr_user=false;mixed.windows.value->active_mode=0;
                mixed.color.value->colorimetry=0;
                mixed.avi.value->colorimetry=0;mixed.avi.value->extended_colorimetry=0;
                return p6::exact_snapshot(mixed,v);
            }
            if(expected==5&&v.avi.value->colorimetry==3&&v.avi.value->extended_colorimetry==6){
                auto normalized=v;normalized.avi.value->colorimetry=0;
                normalized.avi.value->extended_colorimetry=0;
                return tagged_delta_only(ordinary,normalized);
            }
            if(expected==7&&p6::complete(ordinary)){
                auto mixed=ordinary;mixed.windows=endpoint.windows;
                mixed.avi.value->extended_colorimetry=6;
                return p6::exact_snapshot(mixed,v);
            }
            return false;
        };
        auto acceptable=[&](const HdmiLinkState&v){
            if(expected<4)return true;
            if(!same_target(endpoint,v))return false;
            if(p6::exact_snapshot(previous,v)||transient(v))return true;
            if(expected==4)return profile(v,Profile::ordinary);
            if(expected==5)return trial_delta_only(ordinary,v);
            if(expected==6)return p6::exact_snapshot(ordinary,v);
            if(expected==7)return p6::exact_snapshot(endpoint,v);
            return false;
        };
        auto reached=[&](const HdmiLinkState&v){
            if(expected>=4&&transient(v))return false;
            switch(expected){
            case 3:return true;
            case 4:return profile(v,Profile::ordinary);
            case 5:case 8:
                // An unchanged early pair does not exclude delayed activation.
                return v.begin_ms>=started+600;
            case 6:return p6::exact_snapshot(ordinary,v)&&(!p6::exact_snapshot(previous,v)||v.begin_ms>=started+600);
            case 7:return p6::exact_snapshot(endpoint,v);
            default:return profile(v,Profile(expected));
            }
        };
        HdmiLinkState sa{},sb{};SampleMeta ma{},mb{};bool a_sony{},b_sony{},paired{};
        do{
            const auto a=obs::capture();a_sony=sony(a.link);
            if(!a_sony||!meta_good(convert(a))||!p6::complete(a.link)||!acceptable(a.link)||
               (last_op&&!same_target(endpoint,a.link)))return 6;
            if(!running(parent)||!add_time(GetTickCount64(),until,100))return 7;
            Sleep(110);
            const auto b=obs::capture();b_sony=sony(b.link);
            if(!running(parent)||GetTickCount64()>=until)return 7;
            sa=a.link;sb=b.link;ma=convert(a);mb=convert(b);
            const bool complete_pair=a_sony&&b_sony&&meta_good(ma)&&meta_good(mb)&&p6::exact_snapshot(sa,sb);
            if(!b_sony||!meta_good(mb)||!p6::complete(sb)||!acceptable(sb)||
               !same_target(sa,sb)||(last_op&&!same_target(endpoint,sb)))return 6;
            paired=complete_pair&&reached(sa)&&reached(sb)&&sa.begin_ms>=last_end&&
                sb.begin_ms>=sa.end_ms&&sb.begin_ms-sa.end_ms>=100;
            if(!paired&&add_time(GetTickCount64(),until,130))Sleep(20);
        }while(!paired&&add_time(GetTickCount64(),until,130));
        if(!paired)return 2; // Unknown by deadline: no new state/proof, no retry of operation.
        Writer w;code=reply;common(w,code,k);uint64_t first_seq=seq+1,second_seq=seq+2;
        vals(w,op,until,expected,first_seq,second_seq,a_sony,b_sony);
        state(w,sa);meta(w,ma);state(w,sb);meta(w,mb);
        if(!send(pipe,parent,w,until))return 8;
        // The sequence advances only after a complete pair was sent.
        if(!last_op)endpoint=sa;
        if(expected==4)ordinary=sa;
        previous=sb;last_op=op;seq=second_seq;last_end=sb.end_ms;
    }
}
}

struct Session::Impl {
    Handle file,pipe,child;Key key{};uint64_t op{},seq{},last_end{};
    HdmiLinkState endpoint{};bool valid{},used{};
};
Session::Session():impl(new Impl){}
Session::~Session(){close();}
Actor Session::actor()const{return impl->key.observer;}
bool Session::live()const{return impl->valid&&running(impl->child.h)&&GetTickCount64()<impl->key.until;}
void Session::close(){
    auto&x=*impl;
    if(x.valid&&live()&&x.pipe.valid()){
        Writer w;uint32_t message=finish;common(w,message,x.key);
        send(x.pipe.h,x.child.h,w,std::min(x.key.until,GetTickCount64()+200));
    }
    x.valid=false;x.pipe.reset();
    if(running(x.child.h)&&WaitForSingleObject(x.child.h,150)!=WAIT_OBJECT_0){
        // Only the retained, newly spawned GET child; never an external owner.
        TerminateProcess(x.child.h,71);WaitForSingleObject(x.child.h,1000);
    }
    x.child.reset();x.file.reset();
}
bool Session::start(const std::wstring&exe,const std::string&digest,uint64_t hi,uint64_t lo,uint64_t gen,uint64_t until){
    auto&x=*impl;if(x.used)return false;x.used=true;
    const char* stage="parameters";
    auto fail=[&](){std::fprintf(stderr,"P6 observer start failed stage=%s win32=%lu\n",stage,(unsigned long)GetLastError());close();return false;};
    const auto now=GetTickCount64();
    x.key={hi,lo,gen,until,identity(GetCurrentProcess()),{}};
    if(!(hi||lo)||!gen||!x.key.owner.valid()||x.key.owner.session!=WTSGetActiveConsoleSessionId()||
       !add_time(now,until,150)||until-now>23000||exe.empty()||exe.find(L'"')!=exe.npos)return fail();
    const auto pinned=lowercase(digest);
    if(!hex(pinned,64))return fail();
    // Pin contents and keep an open file denying writes/deletion until close.
    stage="hash_pin";x.file.h=CreateFileW(exe.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
    if(!x.file.valid()||hash_file(x.file.h)!=pinned)return fail();
    wchar_t pname[160]{};std::swprintf(pname,160,L"\\\\.\\pipe\\yu-v8-p6-get-%016llx%016llx-%llu",
        (unsigned long long)hi,(unsigned long long)lo,(unsigned long long)gen);
    stage="create_pipe";x.pipe.h=CreateNamedPipeW(pname,PIPE_ACCESS_DUPLEX|FILE_FLAG_OVERLAPPED|FILE_FLAG_FIRST_PIPE_INSTANCE,
        PIPE_TYPE_BYTE|PIPE_READMODE_BYTE|PIPE_WAIT|PIPE_REJECT_REMOTE_CLIENTS,1,16384,16384,0,nullptr);
    if(!x.pipe.valid())return fail();
    SECURITY_ATTRIBUTES sa{sizeof(sa),nullptr,TRUE};
    stage="client_connect";Handle remote(CreateFileW(pname,GENERIC_READ|GENERIC_WRITE,0,&sa,OPEN_EXISTING,FILE_FLAG_OVERLAPPED,nullptr));
    if(!remote.valid())return fail();
    stage="server_connect";auto connection=std::make_unique<Io>();connection->ov.hEvent=CreateEventW(nullptr,TRUE,FALSE,nullptr);
    if(!connection->ov.hEvent)return fail();
    if(!ConnectNamedPipe(x.pipe.h,&connection->ov)){
        const auto error=GetLastError();
        if(error==ERROR_IO_PENDING){
            const auto t=GetTickCount64();
            if(WaitForSingleObject(connection->ov.hEvent,DWORD(t>=until?0:until-t))!=WAIT_OBJECT_0){
                CancelIoEx(x.pipe.h,&connection->ov);
                if(WaitForSingleObject(connection->ov.hEvent,100)!=WAIT_OBJECT_0)(void)connection.release();
                return fail();
            }
            DWORD n{};if(!GetOverlappedResult(x.pipe.h,&connection->ov,&n,FALSE))return fail();
        }else if(error!=ERROR_PIPE_CONNECTED)return fail();
    }
    stage="owner_handle";Handle owner(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION|SYNCHRONIZE,TRUE,GetCurrentProcessId()));
    if(!owner.valid()||!(identity(owner.h)==x.key.owner))return fail();
    std::wstring cmd=L"\""+exe+L"\" --p6-session-child "+std::to_wstring(hi)+L" "+std::to_wstring(lo)+L" "+
      std::to_wstring(gen)+L" "+std::to_wstring(until)+L" "+std::to_wstring(x.key.owner.pid)+L" "+
      std::to_wstring(x.key.owner.birth)+L" "+std::to_wstring(x.key.owner.session)+L" "+
      std::to_wstring(uintptr_t(owner.h))+L" "+std::to_wstring(uintptr_t(remote.h));
    stage="inheritance";SIZE_T bytes{};InitializeProcThreadAttributeList(nullptr,1,0,&bytes);if(!bytes)return fail();
    std::vector<uint8_t> storage(bytes);auto* attr=(PPROC_THREAD_ATTRIBUTE_LIST)storage.data();
    if(!InitializeProcThreadAttributeList(attr,1,0,&bytes))return fail();
    HANDLE list[]{owner.h,remote.h};bool ok=UpdateProcThreadAttribute(attr,0,PROC_THREAD_ATTRIBUTE_HANDLE_LIST,list,sizeof(list),nullptr,nullptr);
    STARTUPINFOEXW setup{};setup.StartupInfo.cb=sizeof(setup);setup.lpAttributeList=attr;
    PROCESS_INFORMATION pi{};std::vector<wchar_t> args(cmd.begin(),cmd.end());args.push_back(0);
    if(ok)ok=CreateProcessW(exe.c_str(),args.data(),nullptr,nullptr,TRUE,
        CREATE_SUSPENDED|CREATE_NO_WINDOW|EXTENDED_STARTUPINFO_PRESENT,nullptr,nullptr,&setup.StartupInfo,&pi);
    DeleteProcThreadAttributeList(attr);stage="create_process";if(!ok)return fail();
    stage="resume";x.child.h=pi.hProcess;Handle thread(pi.hThread);remote.reset();owner.reset();
    x.key.observer=identity(x.child.h);
    if(!key_valid(x.key,GetTickCount64())||ResumeThread(thread.h)==DWORD(-1))return fail();
    stage="hello_receive";
    std::vector<uint8_t> response;if(!receive(x.pipe.h,x.child.h,response,until)){
        DWORD rc=STILL_ACTIVE;GetExitCodeProcess(x.child.h,&rc);std::fprintf(stderr,"P6 observer child rc=%lu\n",(unsigned long)rc);
        return fail();
    }
    stage="hello_decode";Reader reader{response};Key observed{};uint32_t message{};common(reader,message,observed);
    if(!reader.done()||message!=hello||!same(observed,x.key)||!(identity(x.child.h)==x.key.observer))return fail();
    x.valid=true;return true;
}
bool Session::capture(uint64_t op,Profile expected,uint64_t until,Pair&output,
                      const HdmiLinkState* exact_expected,CaptureMeta* outmeta){
    return capture_impl(op,unsigned(expected),until,output,exact_expected,outmeta);
}
bool Session::transition(uint64_t op,p6_native_timing::Action action,bool rejected,uint64_t until,
                         Pair&out,CaptureMeta&meta){
    if(rejected&&action!=p6_native_timing::Action::try_timing)return false;
    return capture_impl(op,rejected?8u:4u+unsigned(action),until,out,nullptr,&meta);
}
bool Session::capture_any(uint64_t op,uint64_t until,Pair&output,const HdmiLinkState* exact_expected,CaptureMeta* outmeta){
    return capture_impl(op,3,until,output,exact_expected,outmeta);
}
void* Session::duplicate_observer_handle()const{
    HANDLE copy{};if(!live()||!(identity(impl->child.h)==impl->key.observer)||
       !DuplicateHandle(GetCurrentProcess(),impl->child.h,GetCurrentProcess(),&copy,0,FALSE,DUPLICATE_SAME_ACCESS))return nullptr;
    return copy;
}
bool Session::capture_impl(uint64_t op,unsigned expected,uint64_t until,Pair&output,
                           const HdmiLinkState* exact_expected,CaptureMeta* outmeta){
    auto&x=*impl;output={};if(outmeta)*outmeta={};
    auto fail=[&](){close();return false;};const auto now=GetTickCount64();
    if(!live()||op<=x.op||x.seq>UINT64_MAX-2||until>x.key.until||
       !add_time(now,until,100)||expected>8||(!x.op&&expected!=0)||!(identity(x.child.h)==x.key.observer))return fail();
    Writer w;uint32_t message=get;common(w,message,x.key);unsigned e=expected;vals(w,op,until,e);
    if(!send(x.pipe.h,x.child.h,w,until))return fail();
    std::vector<uint8_t> response;if(!receive(x.pipe.h,x.child.h,response,until))return fail();
    Reader r{response};Key key{};common(r,message,key);
    uint64_t rop{},deadline{},seq1{},seq2{};unsigned profile_type{};bool sony1{},sony2{};
    vals(r,rop,deadline,profile_type,seq1,seq2,sony1,sony2);
    HdmiLinkState a{},b{};SampleMeta ma{},mb{};
    state(r,a);meta(r,ma);state(r,b);meta(r,mb);
    const auto read_at=GetTickCount64();
    if(!r.done()||message!=reply||!same(key,x.key)||rop!=op||deadline!=until||profile_type!=e||
       seq1!=x.seq+1||seq2!=x.seq+2||!sony1||!sony2||!running(x.child.h)||
       !(identity(x.child.h)==x.key.observer)||!(identity(GetCurrentProcess())==x.key.owner)||
       WTSGetActiveConsoleSessionId()!=x.key.owner.session||
       !meta_good(ma)||!meta_good(mb)||!p6::exact_snapshot(a,b)||
       (expected<3&&(!p6_native_timing::profile(a,Profile(expected))||!p6_native_timing::profile(b,Profile(expected))))||
       ((expected==5||expected==8)&&a.begin_ms<now+600)||a.begin_ms<now||a.begin_ms<x.last_end||a.end_ms<a.begin_ms||
       b.begin_ms<a.end_ms||b.begin_ms-a.end_ms<100||b.end_ms<b.begin_ms||b.end_ms>read_at||
       read_at>=until||read_at-b.end_ms>250||(x.op&&!p6_native_timing::same_target(x.endpoint,a))||
       (exact_expected&&(!p6::exact_snapshot(*exact_expected,a)||!p6::exact_snapshot(*exact_expected,b))))return fail();
    // Only this retained authenticated observer's independent exact wire pair
    // can set Sample authentic/independent. This still is NOT physical authority.
    output={{key.hi,key.lo,key.generation,op,seq1,key.observer,a,true,true},
            {key.hi,key.lo,key.generation,op,seq2,key.observer,b,true,true}};
    if(outmeta)*outmeta={ma,mb,read_at,std::move(response)};
    if(!x.op)x.endpoint=a;x.op=op;x.seq=seq2;x.last_end=b.end_ms;return true;
}

int child_entry(int argc,wchar_t**argv){
    if(argc<2||!argv)return 64;
    std::vector<std::string> args(argc);std::vector<char*> ptr(argc);
    args[0]="observer";
    for(int i=1;i<argc;++i){
        if(!argv[i])return 64;
        for(const wchar_t*p=argv[i];*p;++p){if(*p<32||*p>126)return 64;args[i]+=char(*p);}
    }
    for(int i=0;i<argc;++i)ptr[i]=args[i].data();
    return observer_child(argc,ptr.data());
}
#if !defined(TVLED_P6_SESSION_OBSERVER_LIBRARY_ONLY) && !defined(TVLED_P6_OBSERVER_LIB)
namespace {
int selftest(){
    wchar_t image[32768]{};if(!GetModuleFileNameW(nullptr,image,32768))return 1;
    Handle file(CreateFileW(image,GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr));
    if(!file.valid())return 1;auto hash=hash_file(file.h);file.reset();if(hash.empty())return 1;
    uint64_t ids[3]{};if(BCryptGenRandom(nullptr,(PUCHAR)ids,sizeof(ids),BCRYPT_USE_SYSTEM_PREFERRED_RNG)<0||!ids[2])return 1;
    Session s;Pair a{},b{},out{},any{};CaptureMeta m{};
    if(!s.start(image,hash,ids[0],ids[1],ids[2],GetTickCount64()+12000)){std::puts("start rejected");return 2;}
    if(!s.capture(1,Profile::original_hdr,GetTickCount64()+2000,a,nullptr,&m)){std::puts("capture1 rejected");return 2;}
    if(!s.capture(3,Profile::original_hdr,GetTickCount64()+2000,b,&a.second.value,&m)){std::puts("capture2 rejected");return 2;}
    if(!s.capture_any(4,GetTickCount64()+2000,any,nullptr,&m)||m.canonical_wire.empty()||m.canonical_wire.size()>max_frame){std::puts("capture_any rejected");return 2;}
    Handle retained((HANDLE)s.duplicate_observer_handle());
    if(!retained.valid()||!(identity(retained.h)==s.actor())||any.first.sequence!=5||any.second.sequence!=6||
       !p6::exact_snapshot(any.first.value,b.second.value))return 2;
    if(!(a.first.reader==b.second.reader)||!(a.first.reader==s.actor())||
       a.first.sequence!=1||a.second.sequence!=2||b.first.sequence!=3||b.second.sequence!=4||
       !p6::exact_snapshot(a.second.value,b.first.value))return 3;
    std::printf("GET-only persistent observer PID=%llu birth=%llu session=%llu seq=1/2,3/4,5/6 full state pair exact first=%llu..%llu second=%llu..%llu\n",
      (unsigned long long)s.actor().pid,(unsigned long long)s.actor().birth,(unsigned long long)s.actor().session,
      (unsigned long long)a.first.value.begin_ms,(unsigned long long)a.first.value.end_ms,
      (unsigned long long)a.second.value.begin_ms,(unsigned long long)a.second.value.end_ms);
    if(s.capture(4,Profile::original_hdr,GetTickCount64()+2000,out)||s.live()||out.first.authenticated)return 4;
    if(s.start(image,hash,ids[0],ids[1],ids[2],GetTickCount64()+4000))return 5;
    Session expired;if(!expired.start(image,hash,ids[0],ids[1],ids[2]+1,GetTickCount64()+5000)||
        expired.capture(1,Profile::original_hdr,GetTickCount64(),out)||expired.live())return 6;
    Session bad;if(!bad.start(image,hash,ids[0],ids[1],ids[2]+2,GetTickCount64()+5000)||
        !bad.capture(1,Profile::original_hdr,GetTickCount64()+2000,out)||
        bad.capture(2,Profile::ordinary,GetTickCount64()+2000,out)||bad.live())return 7;
    Session mismatch;auto wrong=a.second.value;wrong.timing.value->name+="x";
    if(!mismatch.start(image,hash,ids[0],ids[1],ids[2]+3,GetTickCount64()+5000)||
       mismatch.capture(1,Profile::original_hdr,GetTickCount64()+2000,out,&wrong)||mismatch.live())return 8;
    Session pin;if(pin.start(image,std::string(64,'0'),ids[0],ids[1],ids[2]+4,GetTickCount64()+5000))return 9;
    // Explicit canonical wire round-trip, truncated and appended wire rejects.
    Writer w;state(w,a.second.value);if(!w.ok)return 10;
    HdmiLinkState decoded{};Reader r{w.b};state(r,decoded);
    if(!r.done()||!p6::exact_snapshot(a.second.value,decoded))return 11;
    auto short_wire=w.b;short_wire.pop_back();Reader sr{short_wire};state(sr,decoded);if(sr.done())return 12;
    auto longer=w.b;longer.push_back(0);Reader lr{longer};state(lr,decoded);if(lr.done())return 13;
    std::puts("Persistent GET observer 8 groups PASS: same process/full pair/any profile, replay, no restart, expired, wrong profile, wrong baseline, wrong pin, canonical bounds; no setters or authority");
    return 0;
}
}
#endif
}
#if !defined(TVLED_P6_SESSION_OBSERVER_LIBRARY_ONLY) && !defined(TVLED_P6_OBSERVER_LIB)
int main(int argc,char**argv){
    if(argc==2&&!std::strcmp(argv[1],"--p6-session-selftest"))return tvled_v8::p6_session_observer::selftest();
    return tvled_v8::p6_session_observer::observer_child(argc,argv);
}
#endif
