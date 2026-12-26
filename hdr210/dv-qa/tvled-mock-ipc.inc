// Only the fixed, SHA256-pinned, default-disarmed child is admitted here.
// No display mutator is linked. Mock changes are process-local variables.
#include "tvled-transaction.h"
#include "tvled-stop-contract.h"
#include <bcrypt.h>
#include <cwctype>
#include <sstream>
#include <iomanip>
#include <memory>
#include <iterator>
struct H {
    HANDLE h=INVALID_HANDLE_VALUE;
    H()=default;explicit H(HANDLE v):h(v){}
    H(const H&)=delete;H& operator=(const H&)=delete;
    H(H&&o)noexcept:h(o.h){o.h=INVALID_HANDLE_VALUE;}
    H&operator=(H&&o)noexcept{if(this!=&o){close();h=o.h;o.h=INVALID_HANDLE_VALUE;}return *this;}
    ~H(){close();}void close(){if(ok())CloseHandle(h);h=INVALID_HANDLE_VALUE;}
    bool ok()const{return h&&h!=INVALID_HANDLE_VALUE;}
};
static bool hash_file(HANDLE f,const char* expected) {
    BCRYPT_ALG_HANDLE alg=nullptr;BCRYPT_HASH_HANDLE hash=nullptr;DWORD n=0,need=0,got=0;
    bool ok=BCryptOpenAlgorithmProvider(&alg,BCRYPT_SHA256_ALGORITHM,nullptr,0)>=0;
    if(ok)ok=BCryptGetProperty(alg,BCRYPT_OBJECT_LENGTH,(PUCHAR)&need,sizeof(need),&got,0)>=0&&need<=65536;
    std::vector<unsigned char> obj(need);unsigned char digest[32]{},buffer[65536];
    if(ok)ok=BCryptCreateHash(alg,&hash,obj.data(),need,nullptr,0,0)>=0;
    while(ok){
        if(!ReadFile(f,buffer,sizeof(buffer),&n,nullptr)){ok=false;break;}
        if(!n)break;
        ok=BCryptHashData(hash,buffer,n,0)>=0;
    }
    if(ok)ok=BCryptFinishHash(hash,digest,sizeof(digest),0)>=0;
    if(hash)BCryptDestroyHash(hash);if(alg)BCryptCloseAlgorithmProvider(alg,0);
    char hex[65]{};for(unsigned i=0;i<32;i++)sprintf_s(hex+2*i,3,"%02X",digest[i]);
    return ok&&strcmp(hex,expected)==0;
}
static H lock_artifact(const std::wstring& path,const char* sha){
    H h(CreateFileW(path.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL|FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
    BY_HANDLE_FILE_INFORMATION info{};wchar_t resolved[32768];std::wstring expected=L"\\\\?\\"+path;
    if(!h.ok()){fwprintf(stderr,L"fixed artifact open denied: %ls code=%lu\n",path.substr(path.find_last_of(L"\\")+1).c_str(),GetLastError());return H{};}
    if(!GetFileInformationByHandle(h.h,&info)||info.dwFileAttributes&FILE_ATTRIBUTE_REPARSE_POINT||
       info.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY||!GetFinalPathNameByHandleW(h.h,resolved,32768,FILE_NAME_NORMALIZED)||
       _wcsicmp(expected.c_str(),resolved)||!hash_file(h.h,sha)){fwprintf(stderr,L"fixed artifact path or hash mismatch: %ls\n",path.substr(path.find_last_of(L"\\")+1).c_str());return H{};}
    return h;
}
static std::string token(){
    unsigned char bytes[16];if(BCryptGenRandom(nullptr,bytes,sizeof(bytes),BCRYPT_USE_SYSTEM_PREFERRED_RNG)<0)return "";
    char s[33]{};for(unsigned i=0;i<16;i++)sprintf_s(s+i*2,3,"%02x",bytes[i]);return s;
}
static std::wstring widen(const std::string&s){return std::wstring(s.begin(),s.end());}
static std::string narrow(const std::wstring&s){
    std::string out;
    for(auto wc:s){if(wc<L'!'||wc>L'~')return "";out+=static_cast<char>(wc);}return out;
}
static std::string fields(const WinIdentity&id){
    char buf[256];auto gdi=narrow(id.gdi);
    if(gdi.empty())return "";
    snprintf(buf,sizeof(buf),"%08X %08X %u %u %u %s",U(id.target_adapter.HighPart),
        U(id.target_adapter.LowPart),id.source,id.target,id.display,gdi.c_str());return buf;
}
static std::wstring quote(const std::wstring&s){
    if(s.find(L'"')!=std::wstring::npos||s.find(L'\n')!=std::wstring::npos)return L"";
    return L"\""+s+L"\"";
}
#include "tvled-sdk-pin.inc"
static std::wstring qa_root;
static bool init_qa_root(){
    wchar_t exe[32768]{};
    const DWORD n=GetModuleFileNameW(nullptr,exe,DWORD(std::size(exe)));
    if(!n||n>=std::size(exe))return false;
    const std::wstring s(exe,n);const auto cut=s.find_last_of(L"\\/");
    if(cut==std::wstring::npos)return false;
    qa_root=s.substr(0,cut+1);return !qa_root.empty();
}
static constexpr bool v6_live_qualified=false;
class RealMock:public tvled_guard::Ops {
protected:
    bool physical_review=false;
    Shot base;
    H p,job,server;
    DWORD pid=0;
    bool connected=false,sim_prepared=false,sim_mode=false,sim_play=false,child_result=false;
    std::string nonce,identity;
    unsigned late_present=0;bool abort_receipt=false;
    uint64_t lease_end=0;tvled_stop::Handshake stop_protocol;
    std::vector<H> artifacts;
    std::wstring exepath,shaderpath,sourcepath;
    bool dead(){return p.ok()&&WaitForSingleObject(p.h,0)==WAIT_OBJECT_0;}
    bool unchanged() {
        Shot s;return capture(s)&&s.id==base.id&&same_timing(base,s)&&color_equal(base,s);
    }
    bool line(const std::string& s){
        if(!connected||s.size()>=1024||s.empty())return false;
        std::string b=s+"\n";DWORD n=0;return WriteFile(server.h,b.data(),(DWORD)b.size(),&n,nullptr)&&n==b.size();
    }
    tvled_guard::Read read(std::string& s,uint64_t end) {
        using R=tvled_guard::Read;s.clear();
        while(now()<end){
            DWORD available=0;
            if(!PeekNamedPipe(server.h,nullptr,0,nullptr,&available,nullptr))
                return dead()?R::exited:R::bad_message;
            if(!available){if(dead())return R::exited;Sleep(5);continue;}
            char c=0;DWORD n=0;
            if(!ReadFile(server.h,&c,1,&n,nullptr)||n!=1)return R::bad_message;
            if(c=='\n')return s.empty()?R::bad_message:R::ok;
            if(c<' '||c>'~'||s.size()>=1023)return R::bad_message;
            s+=c;
        }
        return R::timeout;
    }
    bool lock_qa_artifacts(){
        if(physical_review||!local_offscreen_pins)return false;
        exepath=qa_root+L"windows-tvled-hdmi-v6.exe";
        shaderpath=std::wstring(qa_root)+L"tvled-hdmi-carrier.hlsl";
        sourcepath=std::wstring(qa_root)+L"fixtures\\cb1-p7fel.mp4";
        const std::wstring lp=std::wstring(qa_root)+L"libplacebo-tvled-candidate.dll";
        artifacts.emplace_back(lock_artifact(exepath,offscreen_child_sha));
        artifacts.emplace_back(lock_artifact(shaderpath,offscreen_shader_sha));
        artifacts.emplace_back(lock_artifact(sourcepath,offscreen_fixture_sha));
        artifacts.emplace_back(lock_artifact(lp,offscreen_libplacebo_sha));
        {
            WIN32_FIND_DATAW rootfd{}; HANDLE rootf=FindFirstFileW((std::wstring(qa_root)+L"*.dll").c_str(),&rootfd);if(rootf==INVALID_HANDLE_VALUE)return false;
            bool rootok=true;unsigned rootcount=0; do{const auto e=wcsrchr(rootfd.cFileName,L'.');if(e&&!_wcsicmp(e,L".dll")&&!(rootfd.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY)){++rootcount;rootok=rootok&&!_wcsicmp(rootfd.cFileName,L"libplacebo-tvled-candidate.dll");}}while(FindNextFileW(rootf,&rootfd));
            DWORD rooterr=GetLastError();bool validname=rootok;rootok=rootok&&rootcount==1&&rooterr==ERROR_NO_MORE_FILES;FindClose(rootf);if(!rootok){fprintf(stderr,"root DLL count=%u validname=%d err=%lu\n",rootcount,validname,rooterr);return false;}
            const auto bin=std::wstring(qa_root)+L"tvled-offscreen-sdk\\bin\\";
            if(pinned_sdk_dlls.empty())return false;
            for(size_t i=0;i<pinned_sdk_dlls.size();++i){
                const auto& pin=pinned_sdk_dlls[i];const std::wstring name=pin.name;
                if(name.find_first_of(L"\\/:")!=std::wstring::npos||name.size()<5||
                    _wcsicmp(name.c_str()+name.size()-4,L".dll")||strlen(pin.hash)!=64)return false;
                for(const char* h=pin.hash;*h;++h)if(!((*h>='0'&&*h<='9')||(*h>='A'&&*h<='F')))return false;
                for(size_t j=0;j<i;++j)if(!_wcsicmp(pin.name,pinned_sdk_dlls[j].name))return false;
                artifacts.emplace_back(lock_artifact(bin+pin.name,pin.hash));
            }
            WIN32_FIND_DATAW fd{};HANDLE f=FindFirstFileW((bin+L"*.dll").c_str(),&fd);if(f==INVALID_HANDLE_VALUE)return false;
            unsigned count=0;do{const auto e=wcsrchr(fd.cFileName,L'.');if(e&&!_wcsicmp(e,L".dll")){if(fd.dwFileAttributes&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT)){FindClose(f);return false;}
                    const bool known=std::any_of(pinned_sdk_dlls.begin(),pinned_sdk_dlls.end(),[&](const auto& pin){return !_wcsicmp(fd.cFileName,pin.name);});
                    if(!known){FindClose(f);return false;}++count;}}while(FindNextFileW(f,&fd));
            bool complete=GetLastError()==ERROR_NO_MORE_FILES;FindClose(f);if(!complete||count!=pinned_sdk_dlls.size()){fprintf(stderr,"SDK count=%u incomplete=%d\n",count,!complete);return false;}
        }
        return !std::any_of(artifacts.begin(),artifacts.end(),[](auto&x){return !x.ok();});
    }
    virtual bool message_identity_ok(){return unchanged();}
    bool pipe_quiet(){DWORD n=0;return connected&&!dead()&&PeekNamedPipe(server.h,nullptr,0,nullptr,&n,nullptr)&&n==0;}
    virtual bool disarm_transport(uint64_t end){
        if(now()>=end||!unchanged())return false;
        sim_mode=sim_play=false;return true;
    }
    // STOP_REQUIRED freezes the renderer. Reply DISARMED only after independent
    // transport readback, never because a mutator returned success. At most
    // one authenticated stop can authorize a disarm attempt.
    bool process_stop(const std::string& l,uint64_t end){
        if(!stop_protocol.receive(l,nonce))return false;
        const auto bound=std::min({end,lease_end,now()+2200});
        bool confirmed=false;
        if(bound>now()&&!dead()&&message_identity_ok())confirmed=disarm_transport(bound);
        if(!stop_protocol.confirm(confirmed)||now()>=bound||dead())return false;
        const bool sent=line("DISARMED "+nonce);stop_protocol.sent(sent);
        printf("stop handshake reason=%s confirmed=%u ack=%u\n",stop_protocol.reason.c_str(),confirmed,sent);fflush(stdout);
        return sent;
    }
    tvled_guard::Read expect(const std::string& s,uint64_t end){
        using R=tvled_guard::Read;std::string l;auto r=read(l,end);
        if(r!=R::ok)return r;
        if(l.rfind("STOP_REQUIRED ",0)==0){
            process_stop(l,end);return R::transport_invalid;
        }
        if(!message_identity_ok())return R::changed_identity;
        return l==s?R::ok:R::bad_message;
    }
public:
    RealMock()=default;
    ~RealMock() override {if(job.ok())job.close();} // kill-on-close even on exception
    uint64_t now()override{return GetTickCount64();}
    bool snapshot(tvled_guard::Snapshot& s)override{
        if(!capture(base)||!base.qualified||!unchanged())return false;
        nonce=token();identity=fields(base.id);
        if(nonce.empty()||identity.empty())return false;
        s.identity=identity;s.valid=true;
        s.mode=U(base.hdr.hdrMode);s.hdr=base.adv.highDynamicRangeUserEnabled;
        s.format=base.color.data.colorFormat;s.range=base.color.data.dynamicRange;s.bpc=U(base.color.data.bpc);
        return true;
    }
    bool same(const tvled_guard::Snapshot&)override{
        Shot s;return capture(s)&&s.id==base.id;
    }
    bool unchanged_timing(const tvled_guard::Snapshot&)override{
        Shot s;return capture(s)&&s.id==base.id&&same_timing(base,s);
    }
    bool prepare(const tvled_guard::Snapshot&,uint64_t)override{
        // Mock must never touch actual current HDR/color state.
        sim_prepared=unchanged();return sim_prepared;
    }
    bool prepared_ok(const tvled_guard::Snapshot&)override{return sim_prepared&&unchanged();}
    bool arm(const tvled_guard::Snapshot&,uint64_t deadline)override{
        if(physical_review)return false;
        if(artifacts.empty()&&!lock_qa_artifacts())return false;
        if(now()>=deadline)return false;lease_end=deadline;
        std::wstring name=L"\\\\.\\pipe\\yu-tvled-guard-"+widen(nonce);
        server=H(CreateNamedPipeW(name.c_str(),PIPE_ACCESS_DUPLEX|FILE_FLAG_FIRST_PIPE_INSTANCE,
            PIPE_TYPE_BYTE|PIPE_READMODE_BYTE|PIPE_NOWAIT|PIPE_REJECT_REMOTE_CLIENTS,1,4096,4096,100,nullptr));
        if(!server.ok())return false;
        // Group only our one child. No handle inheritance, no arbitrary command
        // or shell. Job can never kill another user process.
        if(!job.ok()) job=H(CreateJobObjectW(nullptr,nullptr));if(!job.ok())return false;
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limit{};limit.BasicLimitInformation.LimitFlags=JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE|JOB_OBJECT_LIMIT_ACTIVE_PROCESS;
        limit.BasicLimitInformation.ActiveProcessLimit=physical_review?2:1;
        if(!SetInformationJobObject(job.h,JobObjectExtendedLimitInformation,&limit,sizeof(limit)))return false;
        STARTUPINFOW si{};si.cb=sizeof(si);PROCESS_INFORMATION pi{};
        std::wstring command=quote(exepath)+L" --guarded-mock "+quote(shaderpath)+L" "+quote(sourcepath)+L" --guard-pipe "+quote(name)+L" --nonce "+widen(nonce);
        // Scope dependency search to this child launch; restore process-local PATH.
        const std::wstring bin=std::wstring(qa_root)+L"tvled-offscreen-sdk\\bin";
        wchar_t old[32768]{};
        DWORD len=GetEnvironmentVariableW(L"PATH",old,32768);
        if(len>=32768)return false;
        wchar_t sys[32768],win[32768];if(!GetSystemDirectoryW(sys,32768)||!GetWindowsDirectoryW(win,32768))return false;
        std::wstring path=bin+L";"+sys+L";"+win;
        if(!SetEnvironmentVariableW(L"PATH",path.c_str()))return false;
        BOOL started=CreateProcessW(exepath.c_str(),command.data(),nullptr,nullptr,FALSE,
            CREATE_NO_WINDOW|CREATE_SUSPENDED,nullptr,qa_root.c_str(),&si,&pi);
        SetEnvironmentVariableW(L"PATH",len?old:nullptr);
        if(!started)return false;
        p=H(pi.hProcess);H th(pi.hThread);pid=pi.dwProcessId;
        if(!AssignProcessToJobObject(job.h,p.h)){
            TerminateProcess(p.h,2);WaitForSingleObject(p.h,2000);return false;
        }
        if(ResumeThread(th.h)==DWORD(-1))return false;
        for(;now()<deadline&&!dead();){
            BOOL ok=ConnectNamedPipe(server.h,nullptr);
            DWORD err=ok?ERROR_SUCCESS:GetLastError();
            if(ok||err==ERROR_PIPE_CONNECTED){
                ULONG client=0;
                if(!GetNamedPipeClientProcessId(server.h,&client)||client!=pid){DisconnectNamedPipe(server.h);return false;}
                connected=true;
                return line("ARM "+nonce+" "+identity+" "+std::to_string(deadline));
            }
            if(err!=ERROR_PIPE_LISTENING&&err!=ERROR_NO_DATA)return false;
            Sleep(5);
        }
        return false;
    }
    tvled_guard::Read wait_ready(const tvled_guard::Snapshot&,uint64_t end)override{
        auto rc=expect("READY "+nonce+" "+identity,end);
        // Child performs actual DXGI/FSE/monitor and backbuffer checks. This
        // is an authenticated child attestation and parent timing/target
        // readback, not independent parent examination of its swapchain.
        printf("ready receipt child_authenticated=%u match=%u physical_review=%u fse_dxgi_attested=%u\n",
               connected,rc==tvled_guard::Read::ok,physical_review,physical_review&&rc==tvled_guard::Read::ok);fflush(stdout);
        return rc;
    }
    bool mode7(const tvled_guard::Snapshot&,uint64_t)override{
        sim_mode=sim_prepared&&pipe_quiet()&&unchanged();return sim_mode;
    }
    bool mode7_ok(const tvled_guard::Snapshot&)override{return sim_mode&&unchanged();}
    bool play(uint64_t)override{sim_play=sim_mode&&pipe_quiet()&&line("PLAY "+nonce);return sim_play;}
    tvled_guard::Read wait_present(const tvled_guard::Snapshot&,uint64_t end)override{return expect("FIRST_PRESENT "+nonce,end);}
    tvled_guard::Read wait_end(const tvled_guard::Snapshot&,uint64_t end)override{
        using R=tvled_guard::Read;
        std::string l;auto r=read(l,end);
        if(r!=R::ok)return r;
        if(!process_stop(l,end))return R::transport_invalid;
        r=read(l,end);
        if(r!=R::ok)return r;
        if(!stop_protocol.exit_line(l,nonce)||!message_identity_ok())return R::bad_message;
        child_result=stop_protocol.reason=="NORMAL";
        return child_result?R::ok:R::exited;
    }
    bool stop_and_join(uint64_t end)override{
        if(!p.ok())return true;
        if(!dead()&&!stop_protocol.received&&!child_result)line("STOP "+nonce);
        // On early failure, allow a bounded stop/disarm exchange. Do not
        // extend the original lease, and do not rearm on any late messages.
        const auto handshake_until=std::min({end,lease_end,now()+2600});
        while(connected&&!stop_protocol.ended&&now()<handshake_until){
            std::string l;auto r=read(l,handshake_until);if(r!=tvled_guard::Read::ok)break;
            if(l.rfind("STOP_REQUIRED ",0)==0&&!stop_protocol.received){process_stop(l,handshake_until);continue;}
            if(stop_protocol.exit_line(l,nonce))break;
            if(stop_protocol.abort_line(l,nonce)){abort_receipt=true;break;}
            // A late READY/FIRST_PRESENT after STOP is NOT success; wait
            // only for the pending bounded stop request.
            if(l=="FIRST_PRESENT "+nonce)++late_present;
            else if(l!="READY "+nonce+" "+identity)break;
        }
        auto tick=now();DWORD until=DWORD(end>tick?std::min<uint64_t>(end-tick,300):0);
        if(WaitForSingleObject(p.h,until)!=WAIT_OBJECT_0)TerminateProcess(p.h,2);
        tick=now();DWORD remain=DWORD(end>tick?end-tick:0);
        if(WaitForSingleObject(p.h,remain)!=WAIT_OBJECT_0)return false;
        if(child_result){DWORD code=0;if(!GetExitCodeProcess(p.h,&code)||code!=0||!stop_protocol.ended)child_result=false;}
        return true;
    }
    bool restore(const tvled_guard::Snapshot&,uint64_t)override{
        sim_mode=sim_prepared=sim_play=false;return unchanged();
    }
    bool exact(const tvled_guard::Snapshot&)override{return !sim_mode&&!sim_prepared&&!sim_play&&unchanged();}
    bool child_success()const{return child_result;}
};
// Exercise the real authenticated named pipe and GPU child. Mode7 and color
// are process-local mocks; the test NEVER opens a visible window or sends SET.
class RejectedCarrier final:public RealMock {
    bool stale_play;
    unsigned sent=0;
protected:
    bool disarm_transport(uint64_t end)override{
        if(stale_play){if(!line("PLAY "+nonce))return false;++sent;}
        return RealMock::disarm_transport(end);
    }
public:
    explicit RejectedCarrier(bool stale):stale_play(stale){}
    bool mode7_ok(const tvled_guard::Snapshot&)override{return false;}
    bool ended_without_submit()const{DWORD rc=0;return p.ok()&&GetExitCodeProcess(p.h,&rc)&&rc==1&&
        !sim_play&&!late_present&&abort_receipt&&stop_protocol.ended&&
        stop_protocol.ack&&stop_protocol.reason=="USER_STOP"&&sent==unsigned(stale_play);}
};
static int mock_rejected_carrier(bool stale){
    RejectedCarrier o(stale);auto r=tvled_guard::run(o,15000);
    const bool ok=!r.played&&!r.first_present&&r.stopped&&r.restored&&
        r.status=="mode7-rejected/restored"&&o.ended_without_submit();
    printf("offscreen post-mode7 mismatch: stale_PLAY_after_STOP=%u first_present=%u ended_ack=%u status=%s pass=%u\n",
           unsigned(stale),r.first_present,o.ended_without_submit(),r.status.c_str(),ok);return ok?0:3;
}
static int mock_supervise(){
    RealMock o;
    auto r=tvled_guard::run(o,15000);
    auto ok=r.state==tvled_guard::State::done&&r.first_present&&r.restored&&o.child_success()&&r.status=="child-finished/restored";
    printf("{\"mock_only\":true,\"no_hdmi\":true,\"child_first_present\":%s,\"child_exit_confirmed\":%s,\"snapshot_unchanged\":%s,\"status\":\"%s\",\"passed\":%s}\n",
        r.first_present?"true":"false",r.stopped?"true":"false",r.restored?"true":"false",r.status.c_str(),ok?"true":"false");
    return ok?0:3;
}


struct ArtifactProbe final:RealMock {
    ArtifactProbe(){physical_review=false;}
    bool verify(){return lock_qa_artifacts();}
};
static int artifact_preflight(){
    ArtifactProbe p;bool ok=p.verify();
    printf("{\"read_only\":true,\"physical_child_enabled\":%s,\"fixed_new_child_and_shader_source_lp\":%s,\"sdk_dll_set_and_hashes\":%s,\"count\":%zu}\n",
       v6_live_qualified?"true":"false",ok?"true":"false",ok?"true":"false",pinned_sdk_dlls.size());
    return ok?0:2;
}
