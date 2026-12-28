// Only the fixed, SHA256-pinned, default-disarmed child is admitted here.
// No display mutator is linked. Mock changes are process-local variables.
#include "tvled-transaction.h"
#include "tvled-stop-contract.h"
#include <bcrypt.h>
#include <cwctype>
#include <sstream>
#include <iomanip>
#include <memory>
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
    if(!h.ok()){trace_fwprintf(stderr,L"fixed artifact open denied: %ls code=%lu\n",path.substr(path.find_last_of(L"\\")+1).c_str(),GetLastError());return H{};}
    if(!GetFileInformationByHandle(h.h,&info)||info.dwFileAttributes&FILE_ATTRIBUTE_REPARSE_POINT||
       info.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY||!GetFinalPathNameByHandleW(h.h,resolved,32768,FILE_NAME_NORMALIZED)||
       _wcsicmp(expected.c_str(),resolved)||!hash_file(h.h,sha)){trace_fwprintf(stderr,L"fixed artifact path or hash mismatch: %ls\n",path.substr(path.find_last_of(L"\\")+1).c_str());return H{};}
    return h;
}
static std::string token(){
    unsigned char bytes[16];if(BCryptGenRandom(nullptr,bytes,sizeof(bytes),BCRYPT_USE_SYSTEM_PREFERRED_RNG)<0)return "";
    char s[33]{};for(unsigned i=0;i<16;i++)sprintf_s(s+i*2,3,"%02x",bytes[i]);return s;
}
// Correlate owned processes with transient overlay PIDs/HWND observations.
// Report role, PID and filetime only, never process command lines or paths.
static void log_owned_role(const char*role,HANDLE process,DWORD pid,unsigned op,bool mock){
    FILETIME start{},exit{},kernel{},user{};
    const bool got=process&&GetProcessTimes(process,&start,&exit,&kernel,&user);
    const uint64_t created=got?((uint64_t(start.dwHighDateTime)<<32)|start.dwLowDateTime):0;
    trace_printf("v7.2 process role=%s t=%llu parent_pid=%lu pid=%lu start_filetime=%llu op=%u mock=%u\n",
        role,(unsigned long long)GetTickCount64(),GetCurrentProcessId(),pid,
        (unsigned long long)created,op,mock?1:0);fflush(stdout);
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
static const std::wstring qa_root=L"D:\\tvled-workspace\\br_dev_dv\\qa\\";
static bool init_qa_root(){
    wchar_t module[32768];
    if(!GetModuleFileNameW(nullptr,module,32768))return false;
    const std::wstring file(module);
    return file.rfind(qa_root,0)==0&&file.find(L'\\',qa_root.size())==std::wstring::npos;
}
// Dedicated V7.4 build accepts only the newly reviewed, pinned V7.4 live child.
#ifndef TVLED_V74_LIVE_ONE_SHOT
#define TVLED_V74_LIVE_ONE_SHOT 0
#endif
static constexpr bool v74_live_qualified=TVLED_V74_LIVE_ONE_SHOT==1;
static constexpr char v74_live_child_sha[]="993CEDDAA210445529C82FC349231726FD217FDD1D52E7A17A552C57F3495D59";
static constexpr bool v75_film_qualified=TVLED_V75_FILM_MANUAL==1&&v74_live_qualified;
static constexpr char v75_film_live_sha[]="6AC01234D3B231E9225B577DDAF4ED485792CAF8D2A546CDF269DA3AC02ED69C";
static constexpr char v75_film_review_sha[]="8339E2EE60DDAD77D566003DDAC0A1D7D63F919333C1502CAFDC08FD61803AB1";
static constexpr char v76_film_live_sha[]="876F0DF48C4CF723AF0D8403569E8DC1B86C233E4F8A73D508FCEE5A2BFC7639";
static constexpr char v76_film_review_sha[]="E4EA4E2C093788D571330731DFB28CB5CDC50E2DC26F85E3570022C991EC9040";
static constexpr char v77_film_live_sha[]="64D1D53E3A9FC4EA930816946A84A77CF18C484DDAA63FE3D513D2626727C4D5";
static constexpr char v77_film_review_sha[]="2BDAB253644AEA974B84EF7505AB9961978419177E56E1DF9A08808BC4583F3E";
class RealMock:public tvled_guard::Ops {
protected:
    bool physical_review=false;
    bool film_mock=false,film_cc_mismatch_mock=false;
    unsigned film_regrant_mock=0;bool regrant_used=false;U granted_cc=~0u;
    // 1 stable, 2 transient, 3 unknown overlap, 4 timeout, 5 pre-READY STOP, 6 non-rendering.
    unsigned ready_mock_case=0;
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
        if(physical_review&&!v74_live_qualified)return false;
        const bool selected_mock=TVLED_V76_SELECTED_MOCK==1&&film_mock&&!physical_review&&!sourcepath.empty();
        // Only this separately disarmed test binary may pin the actual live child
        // with a source locked by the caller and the exclusive mock IPC route.
        if(selected_mock&&(v74_live_qualified||TVLED_V76_FILM_MANUAL!=1))return false;
        // The armed build also runs its OWN exact live child as --guarded-mock.
        exepath=std::wstring(qa_root)+(TVLED_V75_FILM_MANUAL==1?
            ((v75_film_qualified||selected_mock)?(TVLED_V77_FILM_MANUAL==1?L"windows-tvled-hdmi-v77-film-live.exe":TVLED_V76_FILM_MANUAL==1?L"windows-tvled-hdmi-v76-film-live.exe":L"windows-tvled-hdmi-v75-film-live.exe"):(TVLED_V77_FILM_MANUAL==1?L"windows-tvled-hdmi-v77-film-review.exe":TVLED_V76_FILM_MANUAL==1?L"windows-tvled-hdmi-v76-film-review.exe":L"windows-tvled-hdmi-v75-film-review.exe")):
            (v74_live_qualified?L"windows-tvled-hdmi-v74-live.exe":L"windows-tvled-hdmi-v74-review.exe"));
        shaderpath=std::wstring(qa_root)+L"tvled-hdmi-carrier.hlsl";
        if(!(physical_review&&v75_film_qualified)&&!selected_mock){sourcepath=std::wstring(qa_root)+L"fixtures\\cb1-p7fel.mp4";}
        else if(sourcepath.empty())return false;
        const std::wstring lp=std::wstring(qa_root)+L"libplacebo-tvled-candidate.dll";
        artifacts.emplace_back(lock_artifact(exepath,TVLED_V75_FILM_MANUAL==1?
            (TVLED_V77_FILM_MANUAL==1?((v75_film_qualified||selected_mock)?v77_film_live_sha:v77_film_review_sha):TVLED_V76_FILM_MANUAL==1?((v75_film_qualified||selected_mock)?v76_film_live_sha:v76_film_review_sha):(v75_film_qualified?v75_film_live_sha:v75_film_review_sha)):
            (v74_live_qualified?v74_live_child_sha:"3676DD9028130C49582818C4429155AF9D9D970BF95868CC342459E9D087A3BC")));
        artifacts.emplace_back(lock_artifact(shaderpath,"565688460A9F882DFC9AC89382E927648966071513D4F62749407695186C7DC1"));
        if(!(physical_review&&v75_film_qualified)&&!selected_mock)artifacts.emplace_back(lock_artifact(sourcepath,"9AC11F06E3001CC7A7D4714D022A3235C406E5E8AE95FE72854769D1D813891D"));
        artifacts.emplace_back(lock_artifact(lp,"DD7CD006306109D4DAFBA467A5722BE5AB86B436E5D0F1E30C502317CD3CBA81"));
        {
            WIN32_FIND_DATAW rootfd{}; HANDLE rootf=FindFirstFileW((std::wstring(qa_root)+L"*.dll").c_str(),&rootfd);if(rootf==INVALID_HANDLE_VALUE)return false;
            bool rootok=true;unsigned rootcount=0; do{const auto e=wcsrchr(rootfd.cFileName,L'.');if(e&&!_wcsicmp(e,L".dll")&&!(rootfd.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY)){++rootcount;rootok=rootok&&!_wcsicmp(rootfd.cFileName,L"libplacebo-tvled-candidate.dll");}}while(FindNextFileW(rootf,&rootfd));
            DWORD rooterr=GetLastError();bool validname=rootok;rootok=rootok&&rootcount==1&&rooterr==ERROR_NO_MORE_FILES;FindClose(rootf);if(!rootok){trace_fprintf(stderr,"root DLL count=%u validname=%d err=%lu\n",rootcount,validname,rooterr);return false;}
            const auto bin=std::wstring(qa_root)+L"win-dv-sony-hdr-sdk\\bin\\";
            for(const auto& pin:pinned_sdk_dlls)artifacts.emplace_back(lock_artifact(bin+pin.name,pin.hash));
            WIN32_FIND_DATAW fd{};HANDLE f=FindFirstFileW((bin+L"*.dll").c_str(),&fd);if(f==INVALID_HANDLE_VALUE)return false;
            unsigned count=0;do{const auto e=wcsrchr(fd.cFileName,L'.');if(e&&!_wcsicmp(e,L".dll")){if(fd.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY){FindClose(f);return false;}++count;}}while(FindNextFileW(f,&fd));
            bool complete=GetLastError()==ERROR_NO_MORE_FILES;FindClose(f);if(!complete||count!=sizeof(pinned_sdk_dlls)/sizeof(pinned_sdk_dlls[0])){trace_fprintf(stderr,"SDK count=%u incomplete=%d\n",count,!complete);return false;}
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
        trace_printf("stop handshake reason=%s confirmed=%u ack=%u\n",stop_protocol.reason.c_str(),confirmed,sent);fflush(stdout);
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
    explicit RealMock(bool fm,bool mismatch=false,const std::wstring& selected=L"",unsigned regrant_mock=0):film_mock(fm),film_cc_mismatch_mock(mismatch),film_regrant_mock(regrant_mock){if(TVLED_V76_SELECTED_MOCK==1)sourcepath=selected;}
    ~RealMock() override {if(job.ok())job.close();} // kill-on-close even on exception
    uint64_t now()override{return GetTickCount64();}
    bool snapshot(tvled_guard::Snapshot& s)override{
        if(!capture(base))return false;
        // Film mock has no native mode owner or setters: it can prove its own
        // untouched complete readback even while an earlier DV mode is sticky.
        // Never relax the real NativeSupervisor or ordinary mock admission.
        if(film_mock&&!physical_review&&TVLED_V75_FILM_MANUAL==1){
            if(!base.identity||!base.target_qualifies||base.ai!=ERROR_SUCCESS||
                base.adv.advancedColorLimitedByPolicy||base.hc!=NVAPI_OK||base.cc!=NVAPI_OK||
                base.cap!=NVAPI_OK||!source_mode(base)||!target_signal(base)||
                !(base.qualified||base.hdr.hdrMode==NV_HDR_MODE_DOLBY_VISION))return false;
            Sleep(100);
            if(!unchanged())return false;
            trace_printf("film mock captured stable actual read-only target; actual_NV_mode=%u; no physical setters\n",U(base.hdr.hdrMode));fflush(stdout);
        }else if(!base.qualified||!unchanged())return false;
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
        STARTUPINFOEXW si{};si.StartupInfo.cb=sizeof(si);PROCESS_INFORMATION pi{};
        // Bind stdout/stderr to a new per-lease evidence file. Never inherit
        // arbitrary parent handles or attach a diagnostic console to the TV.
        SECURITY_ATTRIBUTES sa{sizeof(sa),nullptr,TRUE};
        H childlog,childin;std::vector<char> attr_mem;
        const bool capture_log=physical_review||ready_mock_case!=0||film_mock;
        if(capture_log){
            const auto filename=std::wstring(qa_root)+(physical_review?(v75_film_qualified?(TVLED_V77_FILM_MANUAL==1?L"tvled-v77-film-child-":TVLED_V76_FILM_MANUAL==1?L"tvled-v76-film-child-":L"tvled-v75-film-child-"):L"tvled-v74-one-shot-child-"):L"tvled-v74-ready-mock-")+widen(nonce)+L".log";
            childlog=H(CreateFileW(filename.c_str(),GENERIC_WRITE,FILE_SHARE_READ,&sa,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr));
            childin=H(CreateFileW(L"NUL",GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE,&sa,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr));
            if(!childlog.ok()||!childin.ok())return false;
            SIZE_T n=0;InitializeProcThreadAttributeList(nullptr,1,0,&n);attr_mem.resize(n);
            if(!n)return false;si.lpAttributeList=(LPPROC_THREAD_ATTRIBUTE_LIST)attr_mem.data();
            if(!InitializeProcThreadAttributeList(si.lpAttributeList,1,0,&n)){si.lpAttributeList=nullptr;return false;}
        }
        struct AttrCleanup{LPPROC_THREAD_ATTRIBUTE_LIST p;~AttrCleanup(){if(p)DeleteProcThreadAttributeList(p);}} cleanup{si.lpAttributeList};
        HANDLE child_handles[]={childlog.h,childin.h};
        if(capture_log){
            if(!UpdateProcThreadAttribute(si.lpAttributeList,0,PROC_THREAD_ATTRIBUTE_HANDLE_LIST,child_handles,sizeof(child_handles),nullptr,nullptr))return false;
            si.StartupInfo.dwFlags|=STARTF_USESTDHANDLES;
            si.StartupInfo.hStdInput=childin.h;si.StartupInfo.hStdOutput=si.StartupInfo.hStdError=childlog.h;
            trace_printf("child evidence: %s%s.log\n",physical_review?(v75_film_qualified?(TVLED_V77_FILM_MANUAL==1?"tvled-v77-film-child-":TVLED_V76_FILM_MANUAL==1?"tvled-v76-film-child-":"tvled-v75-film-child-"):"tvled-v74-one-shot-child-"):"tvled-v74-ready-mock-",nonce.c_str());fflush(stdout);
        }
        static const wchar_t* mock_modes[]={L" --guarded-mock ",L" --guarded-mock-ready-stable ",
            L" --guarded-mock-ready-transient ",L" --guarded-mock-ready-overlap ",L" --guarded-mock-ready-timeout ",
            L" --guarded-mock-ready-stop ",L" --guarded-mock-ready-nonrendering ",
            L" --guarded-mock-taskbar-clear ",L" --guarded-mock-taskbar-mark-fail ",L" --guarded-mock-taskbar-remains ",
            L" --guarded-mock-order-diagnostic ",L" --guarded-mock-order-unknown ",L" --guarded-mock-order-foreign ",
            L" --guarded-mock-order-fse-drift ",L" --guarded-mock-shell-diagnostic "};
        if(ready_mock_case>=std::size(mock_modes)||physical_review&&ready_mock_case)return false;
        std::wstring command=quote(exepath)+(physical_review?(v75_film_qualified?L" --guarded-film ":L" --guarded-hdmi "):(film_mock?(film_regrant_mock==1?L" --guarded-film-regrant-8-to-0-mock ":film_regrant_mock==2?L" --guarded-film-regrant-0-to-8-mock ":film_cc_mismatch_mock?L" --guarded-film-cc-mismatch-mock ":L" --guarded-film-mock "):mock_modes[ready_mock_case]))+quote(shaderpath)+L" "+quote(sourcepath)+L" --guard-pipe "+quote(name)+L" --nonce "+widen(nonce);
        // Scope dependency search to this child launch; restore process-local PATH.
        const std::wstring bin=std::wstring(qa_root)+L"win-dv-sony-hdr-sdk\\bin";
        wchar_t old[32768]{};
        DWORD len=GetEnvironmentVariableW(L"PATH",old,32768);
        if(len>=32768)return false;
        wchar_t sys[32768],win[32768];if(!GetSystemDirectoryW(sys,32768)||!GetWindowsDirectoryW(win,32768))return false;
        std::wstring path=bin+L";"+sys+L";"+win;
        if(!SetEnvironmentVariableW(L"PATH",path.c_str()))return false;
        if(!capture_log)si.StartupInfo.cb=sizeof(STARTUPINFOW);
        BOOL started=CreateProcessW(exepath.c_str(),command.data(),nullptr,nullptr,capture_log,
            (capture_log?EXTENDED_STARTUPINFO_PRESENT:0)|CREATE_NO_WINDOW|CREATE_SUSPENDED,
            nullptr,qa_root.c_str(),&si.StartupInfo,&pi);
        SetEnvironmentVariableW(L"PATH",len?old:nullptr);
        if(!started)return false;
        p=H(pi.hProcess);H th(pi.hThread);pid=pi.dwProcessId;
        log_owned_role("renderer_child",p.h,pid,0,!physical_review);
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
        trace_printf("ready receipt child_authenticated=%u match=%u physical_review=%u fse_dxgi_attested=%u\n",
               connected,rc==tvled_guard::Read::ok,physical_review,physical_review&&rc==tvled_guard::Read::ok);fflush(stdout);
        return rc;
    }
    bool mode7(const tvled_guard::Snapshot&,uint64_t)override{
        sim_mode=sim_prepared&&pipe_quiet()&&unchanged();return sim_mode;
    }
    bool mode7_ok(const tvled_guard::Snapshot&)override{return sim_mode&&unchanged();}

    bool play(uint64_t)override{
        granted_cc=(film_cc_mismatch_mock||film_regrant_mock==1)?8:0;
        sim_play=sim_mode&&pipe_quiet()&&line("PLAY "+nonce+(film_mock?" "+std::to_string(granted_cc):""));
        return sim_play;
    }
    virtual bool owner_regrant(U desired,uint64_t until){
        // Mock only: no native calls or setters. Hold for the same lower bound.
        if(!film_mock||!sim_play||!film_regrant_mock||physical_review||now()+350>=until)return false;
        const auto start=now();
        while(now()-start<300){if(!unchanged()||!pipe_quiet())return false;Sleep(50);}
        return unchanged()&&pipe_quiet()&&now()<until&&desired==(film_regrant_mock==1?0u:8u);
    }
    tvled_guard::Read wait_present(const tvled_guard::Snapshot&,uint64_t end)override{
        using R=tvled_guard::Read;std::string l;
        auto r=read(l,end);if(r!=R::ok)return r;
        if(l.rfind("STOP_REQUIRED ",0)==0){process_stop(l,end);return R::transport_invalid;}
        if(TVLED_V77_FILM_MANUAL==1&&l.rfind("HOLD ",0)==0){
            const bool eligible=(film_mock||physical_review)&&!regrant_used&&(granted_cc==0||granted_cc==8);
            const U desired=granted_cc==0?8u:0u;
            // Exact authenticated nonce, generation and opposite allowed CC.
            if(!eligible||!tvled_mode::valid_hold(l,nonce,granted_cc,regrant_used)||!pipe_quiet())return R::bad_message;
            regrant_used=true;
            const auto until=std::min(end,now()+1300);
            trace_printf("V77 HOLD old_cc=%u requested_cc=%u generation=1 prior_commit=0",granted_cc,desired);
            if(!owner_regrant(desired,until)||now()>=until||!pipe_quiet())return R::transport_invalid;
            if(!line("REGRANT "+nonce+" 1 "+std::to_string(desired)))return R::transport_invalid;
            granted_cc=desired;trace_printf("V77 REGRANT cc=%u generation=1 writes=0",desired);
            return expect("FIRST_PRESENT "+nonce,end);
        }
        if(!message_identity_ok())return R::changed_identity;
        return l=="FIRST_PRESENT "+nonce?R::ok:R::bad_message;
    }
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
        DWORD exit_code=0;GetExitCodeProcess(p.h,&exit_code);
        trace_printf("v7.2 process role=renderer_exit t=%llu pid=%lu exit=%lu\n",
            (unsigned long long)GetTickCount64(),pid,exit_code);fflush(stdout);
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
    trace_printf("offscreen post-mode7 mismatch: stale_PLAY_after_STOP=%u first_present=%u ended_ack=%u status=%s pass=%u\n",
           unsigned(stale),r.first_present,o.ended_without_submit(),r.status.c_str(),ok);return ok?0:3;
}
static int mock_supervise(bool film=false,bool mismatch=false,const std::wstring& selected=L"",unsigned regrant_mock=0){
    RealMock o(film,mismatch,selected,regrant_mock);
    auto r=tvled_guard::run(o,15000);
    auto ok=r.state==tvled_guard::State::done&&r.first_present&&r.restored&&o.child_success()&&r.status=="child-finished/restored";
    if(mismatch)ok=!r.first_present&&r.played&&r.stopped&&r.restored&&r.status=="present-unconfirmed/restored";
    trace_printf("{\"mock_only\":true,\"no_hdmi\":true,\"child_first_present\":%s,\"child_exit_confirmed\":%s,\"snapshot_unchanged\":%s,\"status\":\"%s\",\"passed\":%s}\n",
        r.first_present?"true":"false",r.stopped?"true":"false",r.restored?"true":"false",r.status.c_str(),ok?"true":"false");
    return ok?0:3;
}


// The new child executes the same C readiness gate with synthetic observations
// over its real authenticated no-window IPC. No native mode owner is started.
class ReadyCase final:public RealMock {
    unsigned mode_attempts=0,play_attempts=0;
public:
    explicit ReadyCase(unsigned which){ready_mock_case=which;}
    bool arm(const tvled_guard::Snapshot& s,uint64_t deadline)override{
        if(!RealMock::arm(s,deadline))return false;
        return ready_mock_case!=5||line("STOP "+nonce);
    }
    bool mode7(const tvled_guard::Snapshot&s,uint64_t deadline)override{
        ++mode_attempts;return RealMock::mode7(s,deadline);
    }
    bool play(uint64_t deadline)override{++play_attempts;return RealMock::play(deadline);}
    bool verify(const tvled_guard::Result&r){
        const bool good=ready_mock_case<=2||ready_mock_case==6||ready_mock_case==7||ready_mock_case==10||ready_mock_case==14;DWORD code=0;
        const bool exited=p.ok()&&GetExitCodeProcess(p.h,&code);
        const bool pass=good?(r.state==tvled_guard::State::done&&r.played&&r.first_present&&r.restored&&r.stopped&&
            child_success()&&exited&&code==0&&mode_attempts==1&&play_attempts==1):
            (!r.played&&!r.first_present&&r.restored&&r.stopped&&!late_present&&exited&&code==1&&
            r.status=="ready-rejected/restored"&&mode_attempts==0&&play_attempts==0);
        trace_printf("V7.4 joint READY case=%u passed=%u mock_mode_attempts=%u PLAY=%u FIRST_PRESENT=%u child_exit=%lu status=%s no_hdmi=1\n",
             ready_mock_case,pass,mode_attempts,play_attempts,r.first_present,code,r.status.c_str());fflush(stdout);
        return pass;
    }
};
static int ready_mock_selftest(){
    for(unsigned i=10;i<=14;i++){
        ReadyCase c(i);auto r=tvled_guard::run(c,15000);
        if(!c.verify(r))return 3;
    }
    return 0;
}
struct ArtifactProbe final:RealMock {
    ArtifactProbe(){physical_review=false;}
    bool verify(){return lock_qa_artifacts();}
};
static int artifact_preflight(){
    ArtifactProbe p;bool ok=p.verify();
    trace_printf("{\"read_only\":true,\"physical_child_enabled\":%s,\"fixed_new_child_and_shader_source_lp\":%s,\"sdk_dll_set_and_hashes\":%s,\"count\":%zu}\n",
       v74_live_qualified?"true":"false",ok?"true":"false",ok?"true":"false",sizeof(pinned_sdk_dlls)/sizeof(pinned_sdk_dlls[0]));
    return ok?0:2;
}
