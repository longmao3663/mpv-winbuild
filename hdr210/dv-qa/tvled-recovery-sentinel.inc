#ifdef TVLED_NATIVE_REVIEW
#include <functional>
// Sentinel is a separate process outside the rendering/driver Job. It alone
// authorizes rollback: parent signals normal completion, or the 15-second
// total lease / parent death triggers emergency rollback. No simultaneous
// restore worker and rendering worker may survive.
namespace sentinel_review {
using namespace worker_review;
static bool pid_and_image(HANDLE p,DWORD expected){
    if(GetProcessId(p)!=expected)return false;
    wchar_t actual[32768],self[32768];DWORD n=32768;
    return GetModuleFileNameW(nullptr,self,32768)&&QueryFullProcessImageNameW(p,0,actual,&n)&&!_wcsicmp(actual,self);
}
static bool empty_job(HANDLE job,uint64_t deadline){
    while(GetTickCount64()<deadline){
        JOBOBJECT_BASIC_ACCOUNTING_INFORMATION a{};
        if(!QueryInformationJobObject(job,JobObjectBasicAccountingInformation,&a,sizeof(a),nullptr))return false;
        if(!a.ActiveProcesses)return true;
        Sleep(20);
    }return false;
}
static H create_job(DWORD max_active) {
    H j(CreateJobObjectW(nullptr,nullptr));if(!j.ok())return H{};
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION a{};
    a.BasicLimitInformation.ActiveProcessLimit=max_active;
    a.BasicLimitInformation.LimitFlags=JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE|JOB_OBJECT_LIMIT_ACTIVE_PROCESS;
    if(!SetInformationJobObject(j.h,JobObjectExtendedLimitInformation,&a,sizeof(a)))return H{};
    return j;
}
static H duplicate(HANDLE actual,DWORD access=0){
    HANDLE d=nullptr;
    if(!DuplicateHandle(GetCurrentProcess(),actual,GetCurrentProcess(),&d,access,TRUE,access?0:DUPLICATE_SAME_ACCESS))return H{};
    return H(d);
}
struct Launch {
    H p;
    DWORD pid=0;
};
static Launch launch_self(const std::wstring& suffix,std::vector<HANDLE> handles,HANDLE owned_job=nullptr){
    Launch out;wchar_t self[32768];if(!GetModuleFileNameW(nullptr,self,32768))return out;
    std::wstring cmd=quote(self)+suffix;
    STARTUPINFOEXW si{};si.StartupInfo.cb=sizeof(si);
    trace_inherit(si.StartupInfo,handles);
    Attr attr;
    if(!handles.empty()&&(!attr.ptr||!UpdateProcThreadAttribute(attr.ptr,0,PROC_THREAD_ATTRIBUTE_HANDLE_LIST,handles.data(),
          handles.size()*sizeof(HANDLE),nullptr,nullptr)))return out;
    si.lpAttributeList=attr.ptr;
    PROCESS_INFORMATION pi{};
    if(!CreateProcessW(self,cmd.data(),nullptr,nullptr,!handles.empty(),
           CREATE_SUSPENDED|CREATE_NO_WINDOW|EXTENDED_STARTUPINFO_PRESENT,nullptr,qa_root.c_str(),&si.StartupInfo,&pi))return out;
    H p(pi.hProcess),thread(pi.hThread);
    if((owned_job&&!AssignProcessToJobObject(owned_job,p.h))||ResumeThread(thread.h)==DWORD(-1)){
        TerminateProcess(p.h,2);WaitForSingleObject(p.h,2000);return out;
    }
    out.p=std::move(p);out.pid=pi.dwProcessId;return out;
}
#include "tvled-v7-mode-owner.inc"
struct Watch {
    H p,request,armed,proof,journal;
    v7_mode_owner::Link owner;
    uint64_t deadline=0;
};
static Watch start(const Wire&w,HANDLE job,HANDLE parent,bool mock,
                   v7_mode_owner::Scenario mock_scenario=v7_mode_owner::Scenario::mock_off_ok){
    Watch out;
    if(!mock&&!saved_worker_process&&!wcg_probe_enabled)return out;
    SECURITY_ATTRIBUTES sa{sizeof(sa),nullptr,TRUE};
    H map(CreateFileMappingW(INVALID_HANDLE_VALUE,&sa,PAGE_READWRITE,0,sizeof(Wire),nullptr));
    H dp=duplicate(parent,PROCESS_QUERY_LIMITED_INFORMATION|SYNCHRONIZE);
    H dj=duplicate(job);
    H request(CreateEventW(&sa,TRUE,FALSE,nullptr));
    H armed(CreateEventW(&sa,TRUE,FALSE,nullptr));
    H proof(CreateFileMappingW(INVALID_HANDLE_VALUE,&sa,PAGE_READWRITE,0,sizeof(Proof),nullptr));
    H journal(CreateFileMappingW(INVALID_HANDLE_VALUE,&sa,PAGE_READWRITE,0,sizeof(native_mutators::Journal),nullptr));
    if(!journal.ok()||!map.ok()||!dp.ok()||!dj.ok()||!request.ok()||!armed.ok()||!proof.ok())return out;
    auto*v=static_cast<Wire*>(MapViewOfFile(map.h,FILE_MAP_WRITE,0,0,sizeof(Wire)));
    if(!v)return out;*v=w;UnmapViewOfFile(v);
    out.owner=v7_mode_owner::start(w,parent,journal.h,mock?mock_scenario:v7_mode_owner::Scenario::native);
    if(!out.owner.valid())return Watch{};
    H oj=duplicate(out.owner.job.h),os=duplicate(out.owner.stop.h),om=duplicate(out.owner.map.h);
    if(!oj.ok()||!os.ok()||!om.ok())return Watch{};
    wchar_t args[512]; swprintf_s(args,L" --private-recovery-%ls %llX %llX %llX %llX %llX %llX %llX %llX %llX %llX",
        mock?L"mock":L"driver",(unsigned long long)(uintptr_t)map.h,(unsigned long long)(uintptr_t)dp.h,
        (unsigned long long)(uintptr_t)dj.h,(unsigned long long)(uintptr_t)request.h,(unsigned long long)(uintptr_t)armed.h,(unsigned long long)(uintptr_t)proof.h,(unsigned long long)(uintptr_t)journal.h,
        (unsigned long long)(uintptr_t)oj.h,(unsigned long long)(uintptr_t)os.h,(unsigned long long)(uintptr_t)om.h);
    auto proc=launch_self(args,{map.h,dp.h,dj.h,request.h,armed.h,proof.h,journal.h,oj.h,os.h,om.h});
    if(!proc.p.ok())return out;
    log_owned_role("recovery_sentinel",proc.p.h,proc.pid,0,mock);
    out.p=std::move(proc.p);out.request=std::move(request);out.armed=std::move(armed);out.proof=std::move(proof);out.journal=std::move(journal);out.deadline=w.deadline;
    // readiness is explicit process acknowledgment, never inferred.
    HANDLE waits[]={out.armed.h,out.p.h};
    if(WaitForMultipleObjects(2,waits,FALSE,2000)!=WAIT_OBJECT_0){
        TerminateProcess(out.p.h,2);WaitForSingleObject(out.p.h,1500);return Watch{};
    }
    return out;
}
static int sentinel_main(bool mock,int argc,wchar_t**argv){
    if(argc!=12||(!mock&&!saved_worker_process&&!wcg_probe_enabled))return 64;
    HANDLE map=nullptr,parent=nullptr,job=nullptr,request=nullptr,armed=nullptr,proof=nullptr;
    if(!parse_handle(argv[2],map)||!parse_handle(argv[3],parent)||!parse_handle(argv[4],job)||
       !parse_handle(argv[5],request)||!parse_handle(argv[6],armed)||!parse_handle(argv[7],proof))return 64;
    HANDLE j=nullptr,oj=nullptr,os=nullptr,om=nullptr;
    if(!parse_handle(argv[8],j)||!parse_handle(argv[9],oj)||!parse_handle(argv[10],os)||!parse_handle(argv[11],om))return 64;
    H hm(map),hp(parent),hj(job),hr(request),ha(armed),hproof(proof),hjournal(j),howner_job(oj),howner_stop(os),howner_map(om);
    auto*v=static_cast<const Wire*>(MapViewOfFile(hm.h,FILE_MAP_READ,0,0,sizeof(Wire)));
    if(!v)return 64;Wire w=*v;UnmapViewOfFile(v);
    if(w.magic!=0x59475631||w.version!=1||!pid_and_image(hp.h,w.caller)||GetTickCount64()>=w.deadline||
        w.deadline-GetTickCount64()>15000)return 64;
    JOBOBJECT_BASIC_ACCOUNTING_INFORMATION accounting{};
    if(!QueryInformationJobObject(hj.h,JobObjectBasicAccountingInformation,&accounting,sizeof(accounting),nullptr))return 64;
    // The guard must wait for this acknowledgment before first driver mutation.
    if(!SetEvent(ha.h))return 2;
    HANDLE waits[]={hr.h,hp.h};
    auto now=GetTickCount64();DWORD remaining=(DWORD)(w.deadline>now?w.deadline-now:0);
    DWORD trigger=WaitForMultipleObjects(2,waits,FALSE,remaining);
    if(trigger!=WAIT_TIMEOUT&&trigger!=WAIT_OBJECT_0&&trigger!=WAIT_OBJECT_0+1)return 2;
    if(trace_handle!=INVALID_HANDLE_VALUE)trace_printf("sentinel_direct trigger=%lu mock=%u",trigger,mock);
    // Normal parent finishes playback itself; emergency parent may be dead.
    // Atomic ownership of the *entire* isolated job is enforced by ending it,
    // then observing zero live worker/rendering processes before restoration.
    if(!TerminateJobObject(hj.h,2)||!empty_job(hj.h,GetTickCount64()+2500))return 12;
    // Same mode owner, separate from the terminated renderer job. Even an
    // emergency parent crash cannot transfer the OFF mutation to a new PID.
    // Only the renderer job is terminated, not the mode owner held by this
    // sentinel. No recovery SET until that owner has exited naturally.
    if(!native_mutators::record_stop(hjournal.h,howner_stop.h)||!empty_job(howner_job.h,GetTickCount64()+3500))return 17;
    v7_mode_owner::Shared owner_receipt;
    if(!v7_mode_owner::inspect(howner_map.h,owner_receipt)||owner_receipt.entry_calls>1||
       owner_receipt.off_calls>1||(owner_receipt.off_calls&&owner_receipt.entry_pid!=owner_receipt.off_pid))return 18;
    auto*jv=static_cast<const native_mutators::Journal*>(MapViewOfFile(hjournal.h,FILE_MAP_READ,0,0,sizeof(native_mutators::Journal)));
    if(!jv)return 16;const auto intents=jv->flags;UnmapViewOfFile(jv);
    if(mock){
        const bool correct=(intents&native_mutators::entered)&&
            (intents&native_mutators::off_claimed)&&owner_receipt.entry_calls==1&&
            owner_receipt.off_calls==1&&owner_receipt.off_pid==owner_receipt.entry_pid&&owner_receipt.off.success;
        if(!correct)return 16;
        auto *r=static_cast<Proof*>(MapViewOfFile(hproof.h,FILE_MAP_WRITE,0,0,sizeof(Proof)));
        if(!r)return 16;
        *r=Proof{};r->op=Restore;r->complete=r->success=1;
        r->recovery.phase=tvled_restore::Phase::complete;r->recovery.exact=true;r->recovery.wire_restored=true;
        UnmapViewOfFile(r);return trigger==WAIT_TIMEOUT?20:trigger==WAIT_OBJECT_0+1?21:22;
    }
    // No call to the driver is made until the rendering job is definitively
    // empty. New recovery worker gets a separate job, not the terminated one.
    // On unknown driver state or failure return explicit error code, no retries.
    Wire fresh=w;fresh.deadline=GetTickCount64()+10000;fresh.op=w.op==WcgRestore?WcgRestore:Restore;
    Shot base;if(!unpack(fresh,base))return 13;
    H recovery=create_job(1);
    if(!recovery.ok())return 14;
    // Stable pair of readbacks is required even when rollback needs no SET.
    // The worker returns exact software state only, never physical HDMI proof.
    auto *receipt=static_cast<Proof*>(MapViewOfFile(hproof.h,FILE_MAP_WRITE,0,0,sizeof(Proof)));
    if(!receipt)return 15;
    *receipt=Proof{};
    // Owner is dead; another OFF is forbidden. When entry intent exists,
    // obtain a new, independent strict NV0/SDR0/RGB8-neutral proof even if
    // the earlier STOP handshake already confirmed it. A failed owner OFF
    // is allowed only to settle asynchronously; persistent mode7 blocks HDR.
    const bool entered=intents&native_mutators::entered;
    bool off=entered?call_worker(base,VerifySDR,std::min(fresh.deadline,GetTickCount64()+2200),recovery.h,false,nullptr,hjournal.h):
        (fresh.op==WcgRestore||call_worker(base,Disarm,std::min(fresh.deadline,GetTickCount64()+2000),recovery.h,false,nullptr,hjournal.h));
    bool ok=off&&call_worker(base,Op(fresh.op),fresh.deadline,recovery.h,false,receipt,hjournal.h);
    if(trace_handle!=INVALID_HANDLE_VALUE)trace_printf("sentinel_direct entered=%u intermediate=%u restore=%u",entered,off,ok);
    UnmapViewOfFile(receipt);return ok?0:15;
}
static bool read_recovery_proof(Watch& watch){
    auto *proof=static_cast<const Proof*>(MapViewOfFile(watch.proof.h,FILE_MAP_READ,0,0,sizeof(Proof)));
    if(!proof)return false;
    bool valid=proof->magic==0x59565031&&proof->complete&&(proof->op==Restore||proof->op==WcgRestore);
    if(valid){
        const auto& r=proof->recovery;const auto& b=r.last;
        trace_printf("sentinel proof phase=%u failure=%u hdr_set=%d wcg_set=%d timing_set=%d color_set=%d "
               "reads=%u elapsed=%llu hdr_on=%u wcg=%u mode=%u nv_mode=%u encoding=%u bpc=%u format=%u range=%u nv_bpc=%u "
               "timing=%u color=%u wire=%u exact=%u physical_picture_confirmed=false\n",
               U(r.phase),U(r.failure),r.hdr_set,r.wcg_set,r.timing_set,r.color_set,r.reads,(unsigned long long)r.elapsed,
               b.hdr_on,b.wcg_enabled,b.mode,b.nv_mode,b.encoding,b.bpc,b.format,b.range,b.nv_bpc,b.timing_match,b.color_match,r.wire_restored,r.exact);
        valid=proof->success&&r.exact;
    }else trace_puts("sentinel restore proof incomplete");
    UnmapViewOfFile(proof);fflush(stdout);return valid;
}
static bool mock_test(DWORD expected,int test){
    // Spawn exactly two copies of ourselves which do nothing but sleep: a
    // stand-in for controller and driver/renderer. No user app is touched.
    H j=create_job(1);if(!j.ok())return false;
    auto control=launch_self(L" --mock-sentinel-idle",{});
    auto child=launch_self(L" --mock-sentinel-idle",{},j.h);
    if(!control.p.ok()||!child.p.ok())return false;
    Wire w;w.caller=control.pid;w.deadline=GetTickCount64()+(test==0?2500:10000);
    auto sentinel=start(w,j.h,control.p.h,true,
        test==3?v7_mode_owner::Scenario::mock_off_ignored:v7_mode_owner::Scenario::mock_off_ok);
    if(!sentinel.p.ok()){TerminateProcess(control.p.h,2);return false;}
    auto* jv=static_cast<native_mutators::Journal*>(MapViewOfFile(sentinel.journal.h,FILE_MAP_WRITE,0,0,sizeof(native_mutators::Journal)));
    if(!jv){TerminateProcess(control.p.h,2);return false;}
    if(!v7_mode_owner::activate(sentinel.owner,w.deadline)){
        UnmapViewOfFile(jv);TerminateProcess(control.p.h,2);return false;
    }
    if(test==1)TerminateProcess(control.p.h,88); // controller crash, only OUR child
    if(test==4){
        // Driver-owning process dies unexpectedly before OFF. No new process
        // may fabricate a same-holder OFF receipt or retry the mutation.
        TerminateProcess(sentinel.owner.process.h,91);
        if(WaitForSingleObject(sentinel.owner.process.h,1000)!=WAIT_OBJECT_0){
            UnmapViewOfFile(jv);TerminateProcess(control.p.h,2);return false;
        }
        SetEvent(sentinel.request.h);
    }
    if(test==2||test==3){
        // Verified quiescence simulated; normal STOP awaits the same owner.
        if(!v7_mode_owner::stop_and_join(sentinel.owner,w.deadline)){
            UnmapViewOfFile(jv);TerminateProcess(control.p.h,2);return false;
        }
        SetEvent(sentinel.request.h);
    }
    const auto wait=WaitForSingleObject(sentinel.p.h,12000);
    DWORD code=0;bool ok=wait==WAIT_OBJECT_0&&GetExitCodeProcess(sentinel.p.h,&code)&&code==expected&&
        WaitForSingleObject(child.p.h,1500)==WAIT_OBJECT_0&&empty_job(j.h,GetTickCount64()+500);
    v7_mode_owner::Shared owner_receipt;
    const bool should_off=test!=4;
    const LONG expected_intents=LONG(native_mutators::entered)|LONG(native_mutators::stop_requested)|(should_off?LONG(native_mutators::off_claimed):0);
    ok=ok&&jv->flags==expected_intents&&v7_mode_owner::inspect(sentinel.owner.map.h,owner_receipt)&&
        owner_receipt.entry_pid==sentinel.owner.pid&&
        owner_receipt.off_pid==(should_off?sentinel.owner.pid:0)&&owner_receipt.entry_calls==1&&
        owner_receipt.off_calls==LONG(should_off)&&WaitForSingleObject(sentinel.owner.process.h,0)==WAIT_OBJECT_0;
    UnmapViewOfFile(jv);
    if(ok){auto *r=static_cast<const Proof*>(MapViewOfFile(sentinel.proof.h,FILE_MAP_READ,0,0,sizeof(Proof)));
        if(test<=2)ok=r&&r->magic==0x59565031&&r->op==Restore&&r->complete&&r->success&&r->recovery.exact;
        else ok=r&&!r->complete&&!r->success&&!r->recovery.exact; // ignored OFF/owner death: no rollback receipt
        if(r)UnmapViewOfFile(r);}
    TerminateProcess(control.p.h,2);WaitForSingleObject(control.p.h,1000);
    if(wait!=WAIT_OBJECT_0){TerminateProcess(sentinel.p.h,2);WaitForSingleObject(sentinel.p.h,1000);}
    trace_printf("sentinel test=%d code=%lu only-own-job-empty=%s\n",test,code,ok?"true":"false");return ok;
}
static int run_mock_tests() {
    return mock_test(20,0)&&mock_test(21,1)&&mock_test(22,2)&&mock_test(16,3)&&mock_test(16,4)?0:3;
}

static DWORD allowed_requester=0;
static H requester_handle;
static BOOL CALLBACK check_requester_window(HWND w,LPARAM hidden){
    DWORD pid=0;GetWindowThreadProcessId(w,&pid);
    if(pid==allowed_requester&&IsWindowVisible(w)){*reinterpret_cast<bool*>(hidden)=false;return FALSE;}
    return TRUE;
}
static bool requester_hidden(){
    if(!allowed_requester)return true;
    if(!requester_handle.ok()||WaitForSingleObject(requester_handle.h,0)!=WAIT_TIMEOUT)return false;
    bool hidden=true;
    return EnumWindows(check_requester_window,reinterpret_cast<LPARAM>(&hidden))&&hidden;
}
static bool qualify_requester(const wchar_t* arg){
    if(!arg||!*arg)return false;
    wchar_t* end=nullptr;const unsigned long raw=wcstoul(arg,&end,10);
    if(!raw||!end||*end)return false;
    H h(CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS,0));if(!h.ok())return false;
    PROCESSENTRY32W p{};p.dwSize=sizeof(p);
    if(!Process32FirstW(h.h,&p))return false;
    bool actual_parent=false;
    do {if(p.th32ProcessID==GetCurrentProcessId()){actual_parent=p.th32ParentProcessID==raw;break;}}while(Process32NextW(h.h,&p));
    if(!actual_parent)return false;
    H proc(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION|SYNCHRONIZE,FALSE,raw));
    wchar_t exe[32768];DWORD n=32768;
    if(!proc.ok()||!QueryFullProcessImageNameW(proc.h,0,exe,&n))return false;
    std::wstring path(exe,n),prefix=L"D:\\tvled-workspace\\br_dev_dv\\dist\\";
    auto leaf=path.substr(path.find_last_of(L'\\')+1);
    if(path.size()<=prefix.size()||_wcsnicmp(path.c_str(),prefix.c_str(),prefix.size())||
       (_wcsicmp(leaf.c_str(),L"YUPlayer.exe")&&_wcsicmp(leaf.c_str(),L"yu_player.exe")))return false;
    allowed_requester=raw;requester_handle=std::move(proc);
    for(unsigned i=0;i<60;i++){
        if(requester_hidden())return true;
        Sleep(50);
    }
    return false;
}
static bool no_known_player() {
    if(!requester_hidden())return false;
    H h(CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS,0));if(!h.ok())return false;
    PROCESSENTRY32W p{};p.dwSize=sizeof(p);
    if(!Process32FirstW(h.h,&p))return false;
    do {
        const wchar_t* names[]={L"YUPlayer.exe",L"yu_player.exe",L"mpv.exe",L"vlc.exe",L"kodi.exe",L"PotPlayerMini64.exe",L"ffplay.exe",L"mpc-hc64.exe",L"mpc-be64.exe",
            L"windows-tvled-hdmi-v77-film-live.exe",L"windows-tvled-hdmi-v77-film-review.exe",L"windows-tvled-hdmi-v76-film-live.exe",L"windows-tvled-hdmi-v76-film-review.exe",L"windows-tvled-hdmi-v75-film-live.exe",L"windows-tvled-hdmi-v75-film-review.exe",L"windows-tvled-hdmi-v74-live.exe",L"windows-tvled-hdmi-v74-review.exe",L"windows-tvled-hdmi-v73-live.exe",L"windows-tvled-hdmi-v73-review.exe",L"windows-tvled-hdmi-v72-live.exe",L"windows-tvled-hdmi-v72-review.exe",L"windows-tvled-hdmi-v71-live.exe",L"windows-tvled-hdmi-v71-review.exe",L"windows-tvled-hdmi-v6.exe",L"windows-tvled-hdmi-v6-live.exe",L"windows-tvled-hdmi-v5-live.exe",L"windows-tvled-hdmi-v5.exe",L"windows-tvled-hdmi-v4-live.exe",L"windows-tvled-hdmi-v4.exe",L"windows-tvled-hdmi-live.exe",L"windows-tvled-hdmi-v3.exe",L"windows-tvled-hdmi-v2.exe"};
        for(const auto name:names)if(!_wcsicmp(p.szExeFile,name)&&p.th32ProcessID!=allowed_requester)return false;
    }while(Process32NextW(h.h,&p));
    return GetLastError()==ERROR_NO_MORE_FILES;
}
// Pure read-only user preference preflight. An auto-hide activation strip on
// the ordinary desktop is expected; it is NEVER proof of clear FSE scanout.
// Either known shell policy may be retained. Never change global auto-hide.
// Bind the exact primary taskbar identity and observed policy through consent
// and before any HDR/WCG mutation. The child independently binds its mark
// and retirement wait to its freshly observed policy.
struct TaskbarBaseline {
    HWND tray=nullptr,shell=nullptr,registered=nullptr;
    DWORD tray_pid=0,shell_pid=0;
    UINT edge=UINT_MAX;
    bool auto_hide=false;
    bool operator==(const TaskbarBaseline& b)const{
        return tray==b.tray&&shell==b.shell&&registered==b.registered&&
            tray_pid==b.tray_pid&&shell_pid==b.shell_pid&&edge==b.edge&&auto_hide==b.auto_hide;
    }
};
static bool taskbar_preflight(bool report,TaskbarBaseline* baseline=nullptr){
    DPI_AWARENESS_CONTEXT previous=SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    const HWND tray=FindWindowW(L"Shell_TrayWnd",nullptr),shell=GetShellWindow();
    DWORD tray_pid=0,shell_pid=0;
    if(tray)GetWindowThreadProcessId(tray,&tray_pid);
    if(shell)GetWindowThreadProcessId(shell,&shell_pid);
    const bool owner=previous&&tray&&shell&&tray_pid&&tray_pid==shell_pid&&IsWindow(tray);
    HMONITOR monitor=tray?MonitorFromWindow(tray,MONITOR_DEFAULTTONEAREST):nullptr;
    MONITORINFO mi{sizeof(mi)};
    const bool primary=owner&&GetSystemMetrics(SM_CMONITORS)==1&&monitor&&GetMonitorInfoW(monitor,&mi)&&
        (mi.dwFlags&MONITORINFOF_PRIMARY);
    APPBARDATA a{};a.cbSize=sizeof(a);
    const UINT_PTR state=primary?SHAppBarMessage(ABM_GETSTATE,&a):UINT_PTR(-1);
    const bool state_known=primary&&(state&~UINT_PTR(ABS_AUTOHIDE|ABS_ALWAYSONTOP))==0;
    const bool auto_hide=state_known&&(state&ABS_AUTOHIDE)!=0;
    HWND registered=nullptr;UINT edge=UINT_MAX;
    if(primary)for(UINT i=ABE_LEFT;i<=ABE_BOTTOM;i++){
        APPBARDATA q{};q.cbSize=sizeof(q);q.uEdge=i;q.rc=mi.rcMonitor;
        auto found=(HWND)(uintptr_t)SHAppBarMessage(ABM_GETAUTOHIDEBAREX,&q);
        if(found==tray){registered=found;edge=i;break;}
    }
    DWORD again=0;
    const bool unchanged=tray&&FindWindowW(L"Shell_TrayWnd",nullptr)==tray&&
        GetWindowThreadProcessId(tray,&again)&&again==tray_pid&&IsWindow(tray);
    const bool admitted=primary&&owner&&state_known&&unchanged&&
        (auto_hide ? registered==tray&&registered!=nullptr : registered==nullptr);
    if(admitted&&baseline)*baseline=TaskbarBaseline{tray,shell,registered,tray_pid,shell_pid,edge,auto_hide};
    RECT rect{},overlap{};
    const bool intersect=primary&&GetWindowRect(tray,&rect)&&IntersectRect(&overlap,&rect,&mi.rcMonitor);
    if(previous)SetThreadDpiAwarenessContext(previous); // thread-local only, no OS setting write
    if(report){
        trace_printf("{\"taskbar_preflight\":true,\"state_known\":%s,\"auto_hide\":%s,\"owner_verified\":%s,"
               "\"primary_single\":%s,\"registered_exact\":%s,\"edge\":%u,\"stable_identity\":%s,"
               "\"desktop_geometry_overlap\":%s,\"rect\":[%ld,%ld,%ld,%ld],"
               "\"admitted_before_consumption\":%s,\"physical_scanout_proven\":false}\n",
                state_known?"true":"false",auto_hide?"true":"false",owner?"true":"false",primary?"true":"false",
                registered&&registered==tray?"true":"false",edge,unchanged?"true":"false",
                intersect?"true":"false",rect.left,rect.top,rect.right,rect.bottom,admitted?"true":"false");
        if(!admitted)trace_puts("Unknown, inconsistent or changed primary shell taskbar state. No trial receipt consumed here.");
        else if(!auto_hide)trace_puts("Taskbar auto-hide disabled and retained. Local experiment marks the actual fullscreen window; verified primary Shell/order-only evidence is diagnostic, unknown or foreign overlap rejects.");
        fflush(stdout);
    }
    return admitted;
}
class NativeSupervisor final:public RealMock {
    Watch watch;
    const TaskbarBaseline taskbar_original;
    uint64_t end=0;
    bool restored_by_sentinel=false,restore_requested=false;
    bool work(Op op,uint64_t deadline){
        if(!saved_worker_process||!job.ok()||!watch.p.ok()||WaitForSingleObject(watch.p.h,0)!=WAIT_TIMEOUT)return false;
        trace_printf("driver-worker op=%u start\n",U(op));fflush(stdout);bool ok=call_worker(base,op,std::min(deadline,end),job.h,false,nullptr,watch.journal.h);trace_printf("driver-worker op=%u ok=%u\n",U(op),ok?1:0);fflush(stdout);return ok;
    }
    bool await_sentinel() {
        if(restored_by_sentinel)return true;
        if(!watch.p.ok())return false;
        if(!restore_requested){SetEvent(watch.request.h);restore_requested=true;}
        DWORD wait=WaitForSingleObject(watch.p.h,14000),rc=1;
        restored_by_sentinel=wait==WAIT_OBJECT_0&&GetExitCodeProcess(watch.p.h,&rc)&&rc==0;
        if(wait==WAIT_OBJECT_0){const bool exact=read_recovery_proof(watch);restored_by_sentinel=restored_by_sentinel&&exact;}trace_printf("recovery-sentinel wait=%lu code=%lu exact=%u physical_picture_confirmed=false\n",wait,rc,restored_by_sentinel?1:0);fflush(stdout);
        return restored_by_sentinel;
    }
    bool message_identity_ok()override{return work(Timing,GetTickCount64()+750);}
    bool disarm_transport(uint64_t deadline)override{
        if(!v7_mode_owner::stop_and_join(watch.owner,deadline))return false;
        // Only authenticated STOP_REQUIRED can reach this path while the
        // renderer still exists. The renderer cannot Present again.
        return work(VerifySDR,deadline);
    }
public:
    const char* snapshot_reason="baseline_rejected";
    explicit NativeSupervisor(const TaskbarBaseline& original,const std::wstring& film=L""):taskbar_original(original){physical_review=true;sourcepath=film;}
    ~NativeSupervisor() override{if(watch.p.ok()&&!restored_by_sentinel)await_sentinel();}
    // The first screenshot/identity capture happens before mutation and needs
    // exact known initial mode. Both candidates are fixed, never generic exe.
    bool snapshot(tvled_guard::Snapshot& s)override {
        // Only one of two explicit lab snapshots, not arbitrary Windows HDR.
        snapshot_reason="baseline_rejected";
        if(!no_known_player()||NvAPI_Initialize()!=NVAPI_OK)return false;
        const bool captured=RealMock::snapshot(s)&&accepted_hdr_baseline(base);
        Shot after;Sleep(100);
        const bool stable=captured&&capture(after)&&stable_lab_baseline(base,after)&&
            tvled_v7::classify_baseline(native_mutators::mode_observation(base,base,true))==tvled_v7::Baseline::initial_hdr&&
            tvled_v7::classify_baseline(native_mutators::mode_observation(base,after,true))==tvled_v7::Baseline::initial_hdr;
        NvAPI_Unload();
        if(!stable)return false;
        // All pinned files must be locked BEFORE Windows HDR or driver mutation.
        snapshot_reason="guard_integrity_failed";
        return !artifacts.empty()||lock_qa_artifacts();
    }

    bool prepare(const tvled_guard::Snapshot&,uint64_t deadline)override {
        TaskbarBaseline checked;
        if(!saved_worker_process||!no_known_player()||!taskbar_preflight(true,&checked)||!(checked==taskbar_original))return false;
        end=deadline;job=create_job(2);if(!job.ok())return false;
        Wire w;if(!pack(w,base,Restore,deadline))return false;
        watch=start(w,job.h,GetCurrentProcess(),false);
        if(!watch.p.ok())return false;
        trace_puts("independent recovery sentinel armed");fflush(stdout);return work(Prepare,deadline);
    }
    bool same(const tvled_guard::Snapshot&)override {
        if(!watch.p.ok()){
            if(NvAPI_Initialize()!=NVAPI_OK)return false;
            const bool ok=RealMock::same({});NvAPI_Unload();return ok;
        }
        // No direct driver read in live phase, to avoid blocking guard. If
        // deadline elapsed, independent sentinel owns identity-bound restore.
        return restored_by_sentinel||work(Same,GetTickCount64()+750);
    }
    bool unchanged_timing(const tvled_guard::Snapshot&)override {
        if(!watch.p.ok()){
            if(NvAPI_Initialize()!=NVAPI_OK)return false;
            const bool ok=RealMock::unchanged_timing({});NvAPI_Unload();return ok;
        }
        return restored_by_sentinel||work(Timing,GetTickCount64()+750);
    }
    bool prepared_ok(const tvled_guard::Snapshot&)override{return work(Prepared,GetTickCount64()+750);}
    bool mode7(const tvled_guard::Snapshot&,uint64_t deadline)override{
        return requester_hidden()&&pipe_quiet()&&v7_mode_owner::activate(watch.owner,deadline);
    }
    bool mode7_ok(const tvled_guard::Snapshot&)override{
        return requester_hidden()&&watch.owner.valid()&&WaitForSingleObject(watch.owner.process.h,0)==WAIT_TIMEOUT&&
            WaitForSingleObject(watch.owner.stop.h,0)==WAIT_TIMEOUT&&work(Mode7Okay,GetTickCount64()+750);
    }
    bool play(uint64_t deadline)override{
        if(!requester_hidden()||GetTickCount64()>=deadline||!pipe_quiet()||!watch.owner.valid()||
           WaitForSingleObject(watch.owner.process.h,0)!=WAIT_TIMEOUT||
           WaitForSingleObject(watch.owner.stop.h,0)!=WAIT_TIMEOUT)return false;
        if(!v75_film_qualified)return line("PLAY "+nonce);
        auto*j=static_cast<native_mutators::Journal*>(MapViewOfFile(watch.journal.h,FILE_MAP_WRITE,0,0,sizeof(native_mutators::Journal)));
        if(!j)return false;
        const LONG cc=InterlockedCompareExchange(&j->mode7_cc_plus_one,0,0);
        const LONG intents=InterlockedCompareExchange(&j->flags,0,0);UnmapViewOfFile(j);
        v7_mode_owner::Shared proof;
        if((cc!=1&&cc!=9)||!(intents&native_mutators::entered)||
            (intents&(native_mutators::off_claimed|native_mutators::stop_requested))||
            !v7_mode_owner::inspect(watch.owner.map.h,proof)||proof.phase!=v7_mode_owner::held||
            !proof.entry.complete||!proof.entry.success||!proof.entry.mode_proof.poll.exact||
            proof.entry_pid!=watch.owner.pid||proof.entry.mode_proof.poll.last.colorimetry!=U(cc-1)||
            GetTickCount64()>=deadline||!pipe_quiet()||WaitForSingleObject(watch.owner.stop.h,0)!=WAIT_TIMEOUT)return false;
        granted_cc=U(cc-1);
        return line("PLAY "+nonce+" "+std::to_string(granted_cc));
    }

    bool owner_regrant(U desired,uint64_t deadline)override{
        if(TVLED_V77_FILM_MANUAL!=1||!requester_hidden()||!watch.owner.valid()||
           !pipe_quiet()||GetTickCount64()>=deadline||WaitForSingleObject(watch.p.h,0)!=WAIT_TIMEOUT||
           WaitForSingleObject(watch.owner.stop.h,0)!=WAIT_TIMEOUT)return false;
        if(!v7_mode_owner::requalify(watch.owner,desired,deadline))return false;
        // Independent journal proof, same owner alive, child still held. No
        // additional mode setter or another lease is admitted after this.
        return requester_hidden()&&pipe_quiet()&&GetTickCount64()<deadline&&
           WaitForSingleObject(watch.p.h,0)==WAIT_TIMEOUT&&
           WaitForSingleObject(watch.owner.stop.h,0)==WAIT_TIMEOUT&&
           WaitForSingleObject(watch.owner.process.h,0)==WAIT_TIMEOUT;
    }
    bool restore(const tvled_guard::Snapshot&,uint64_t)override{return await_sentinel();}
    bool exact(const tvled_guard::Snapshot&)override{return restored_by_sentinel;}
    bool stopped_and_restored(){return await_sentinel();}
    bool probe_selected_film(){
        if(!v75_film_qualified||artifacts.empty()||sourcepath.empty())return false;
        // Exact pinned child, only source metadata probe. Controlled dependency
        // dirs; no interpreter, no display, bounded isolated job.
        auto j=create_job(1);if(!j.ok())return false;
        STARTUPINFOW si{};si.cb=sizeof(si);PROCESS_INFORMATION pi{};
        auto command=quote(exepath)+L" --film-probe "+quote(sourcepath);
        wchar_t old[32768]{},sys[32768],win[32768];
        DWORD n=GetEnvironmentVariableW(L"PATH",old,32768);
        if(n>=32768||!GetSystemDirectoryW(sys,32768)||!GetWindowsDirectoryW(win,32768))return false;
        auto restricted=qa_root+L"win-dv-sony-hdr-sdk\\bin;"+sys+L";"+win;
        if(!SetEnvironmentVariableW(L"PATH",restricted.c_str()))return false;
        BOOL launched=CreateProcessW(exepath.c_str(),command.data(),nullptr,nullptr,FALSE,CREATE_NO_WINDOW|CREATE_SUSPENDED,
            nullptr,qa_root.c_str(),&si,&pi);
        SetEnvironmentVariableW(L"PATH",n?old:nullptr);
        if(!launched)return false;
        H proc(pi.hProcess),thread(pi.hThread);
        if(!AssignProcessToJobObject(j.h,proc.h)||ResumeThread(thread.h)==DWORD(-1)){
            TerminateProcess(proc.h,2);WaitForSingleObject(proc.h,1500);return false;
        }
        if(WaitForSingleObject(proc.h,TVLED_V76_FILM_MANUAL==1?9000:5000)!=WAIT_OBJECT_0){
            trace_puts("film probe timed out");
            TerminateJobObject(j.h,2);WaitForSingleObject(proc.h,1500);return false;
        }
        DWORD code=1;const bool ok=GetExitCodeProcess(proc.h,&code)&&code==0;trace_printf("film probe exit=%lu qualified=%u no_hdmi=1\n",code,ok);return ok;
    }
};
// Separate private operator entry. No pre-generated approval or auto-retry.
// Require a real interactive console and explicit live user acknowledgement.
// A fixed CREATE_NEW receipt consumes the single candidate attempt permanently
// (independent of outcome); the file is not created by build or mock tests.
static int manual_supervise_v74(){
    if(!saved_worker_process||!v74_live_qualified)return 64;
    // The operator's PowerShell and any platform console host remain separate
    // from the CREATE_NO_WINDOW guard-owned worker/sentinel. Do not steal focus.
    log_owned_role("interactive_controller",GetCurrentProcess(),GetCurrentProcessId(),0,false);
    DWORD foreground_pid=0,console_pid=0;
    if(HWND foreground=GetForegroundWindow())GetWindowThreadProcessId(foreground,&foreground_pid);
    if(HWND console=GetConsoleWindow())GetWindowThreadProcessId(console,&console_pid);
    trace_printf("v7.2 process role=console_snapshot t=%llu foreground_pid=%lu console_owner_pid=%lu\n",
        (unsigned long long)GetTickCount64(),foreground_pid,console_pid);fflush(stdout);
    if(!no_known_player()){trace_puts("Close all other players first.");return 3;}
    TaskbarBaseline initial,confirmed;
    if(!taskbar_preflight(true,&initial))return 3; // no confirmation consumed
    const HANDLE in=GetStdHandle(STD_INPUT_HANDLE);
    DWORD cm=0;
    if(!GetConsoleMode(in,&cm))return 64;
    trace_puts("EXPERIMENT: Sony 4K23.976 TV-led, six synthetic P7 FEL frames only, maximum 15-second display lease.");
    trace_puts("V7.4 LOCAL experiment: confirmed DXGI FSE and exact target remain mandatory; known primary Shell/order-only evidence is diagnostic, NOT zero external composition proof.");
    trace_puts("HDMI can lose signal; even successful API readback does not prove picture restore. You may need to reboot.");
    trace_puts("Keep the experiment window focused and do not move the mouse after it becomes visible. No forced foreground activation.");
    trace_puts("No retry. Close this console to cancel, or type exactly: I ACCEPT ONE V7.4 TEST");
    fflush(stdout);
    wchar_t phrase[128]{};DWORD read=0;
    if(!ReadConsoleW(in,phrase,127,&read,nullptr))return 64;
    while(read&&(phrase[read-1]==L'\n'||phrase[read-1]==L'\r'))phrase[--read]=0;
    if(std::wstring(phrase,read)!=L"I ACCEPT ONE V7.4 TEST")return 64;
    if(!no_known_player()||!taskbar_preflight(true,&confirmed)||!(initial==confirmed)){
        trace_puts("Primary shell identity or taskbar policy changed; no trial receipt consumed.");return 3;
    }
    const auto file=qa_root+L"tvled-v74-manual-attempt.consumed";
    H once(CreateFileW(file.c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,
        FILE_ATTRIBUTE_NORMAL|FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
    if(!once.ok()){trace_puts("Single attempt already consumed or receipt unavailable; no switch.");return 64;}
    const char rec[]="YU-TVLED-V74-ONE-SHOT-CONSUMED\n";
    DWORD count=0;
    if(!WriteFile(once.h,rec,sizeof(rec)-1,&count,nullptr)||count!=sizeof(rec)-1||!FlushFileBuffers(once.h))return 64;
    NativeSupervisor lease(initial);
    auto r=tvled_guard::run(lease,15000);
    bool restored=lease.stopped_and_restored();
    trace_printf("{\"experimental\":true,\"local_shell_diagnostic\":true,\"no_external_composition_attested\":false,\"present_confirmed\":%s,\"software_recovery_verified\":%s,\"physical_picture_confirmed\":false,\"status\":\"%s\"}\n",
        r.first_present?"true":"false",restored?"true":"false",r.status.c_str());
    return restored&&r.first_present?0:4;
}
// Local movie is a real ordinary disk file (not UNC, stream, pipe, directory,
// device, reparse or alias). Keep its ancestor directories and file open
// without delete sharing until the entire guard/rollback scope has returned.
struct FilmLock {
    std::wstring path;
    std::vector<H> parents;
    H file;
    BY_HANDLE_FILE_INFORMATION original{};
    bool checked(){
        BY_HANDLE_FILE_INFORMATION i{};
        return file.ok()&&GetFileInformationByHandle(file.h,&i)&&
            i.dwVolumeSerialNumber==original.dwVolumeSerialNumber&&
            i.nFileIndexHigh==original.nFileIndexHigh&&i.nFileIndexLow==original.nFileIndexLow&&
            i.nFileSizeHigh==original.nFileSizeHigh&&i.nFileSizeLow==original.nFileSizeLow&&
            CompareFileTime(&i.ftLastWriteTime,&original.ftLastWriteTime)==0&&
            !(i.dwFileAttributes&(FILE_ATTRIBUTE_REPARSE_POINT|FILE_ATTRIBUTE_DIRECTORY));
    }
    bool open(const wchar_t* s){
        path=s?s:L"";
        if(TVLED_V76_FILM_MANUAL==1){
            const auto dot=path.find_last_of(L'.');
            if(dot==std::wstring::npos)return false;
            const auto ext=path.substr(dot);
            if(_wcsicmp(ext.c_str(),L".mkv")&&_wcsicmp(ext.c_str(),L".mp4")&&_wcsicmp(ext.c_str(),L".m2ts"))return false;
        }
        if(path.size()<4||path.size()>=32760||!iswalpha(path[0])||path[1]!=L':'||path[2]!=L'\\'||
            path.find(L':',2)!=std::wstring::npos||path.find(L'/')!=std::wstring::npos||
            path.find_first_of(L"\"\r\n")!=std::wstring::npos||path.back()==L'\\')return false;
        for(wchar_t c:path)if(c<32)return false;
        wchar_t canon[32768];
        DWORD n=GetFullPathNameW(path.c_str(),32768,canon,nullptr);
        if(!n||n>=32768||_wcsicmp(path.c_str(),canon))return false;
        const auto root=path.substr(0,3);
        const auto drive=GetDriveTypeW(root.c_str());
        if(drive!=DRIVE_FIXED&&drive!=DRIVE_REMOVABLE){
            const auto dot=path.find_last_of(L'.');
            if(dot==std::wstring::npos)return false;
            const auto ext=path.substr(dot);
            DWORD fs_flags=0;
            if(TVLED_V76_FILM_MANUAL!=1||drive!=DRIVE_CDROM||_wcsicmp(ext.c_str(),L".m2ts")||
               !GetVolumeInformationW(root.c_str(),nullptr,0,nullptr,nullptr,&fs_flags,nullptr,0)||
               !(fs_flags&FILE_READ_ONLY_VOLUME))return false;
        }
        // Reject reserved path segments and lock parents against a swap/rename.
        for(size_t i=3;i<path.size();){
            size_t e=path.find(L'\\',i);auto segment=path.substr(i,e==std::wstring::npos?e:e-i);
            if(segment.empty()||segment==L"."||segment==L".."||segment.back()==L'.'||segment.back()==L' ')return false;
            if(e==std::wstring::npos)break;
            auto dir=path.substr(0,e);
            H h(CreateFileW(dir.c_str(),FILE_READ_ATTRIBUTES,FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_EXISTING,
                FILE_FLAG_BACKUP_SEMANTICS|FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
            BY_HANDLE_FILE_INFORMATION info{};
            if(!h.ok()||!GetFileInformationByHandle(h.h,&info)||!(info.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY)||
                info.dwFileAttributes&FILE_ATTRIBUTE_REPARSE_POINT)return false;
            parents.emplace_back(std::move(h));i=e+1;
        }
        file=H(CreateFileW(path.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,
            FILE_ATTRIBUTE_NORMAL|FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
        wchar_t physical[32768]; const auto expected=L"\\\\?\\"+path;
        DWORD m=file.ok()?GetFinalPathNameByHandleW(file.h,physical,32768,FILE_NAME_NORMALIZED):0;
        if(!file.ok()||GetFileType(file.h)!=FILE_TYPE_DISK||!m||m>=32768||_wcsicmp(expected.c_str(),physical)||
            !GetFileInformationByHandle(file.h,&original)||(!original.nFileSizeHigh&&!original.nFileSizeLow))return false;
        return checked();
    }
};
static int film_source_lock_selftest(){
    const auto fixture=qa_root+L"fixtures\\cb1-p7fel.mp4";
    FilmLock a,b,c,d,e,f;
    if(!a.open(fixture.c_str())||!a.checked()||
        b.open(L"..\\cb1-p7fel.mp4")||c.open(L"\\\\server\\share\\video.mkv")||
        d.open((fixture+L":ads").c_str())||e.open((qa_root+L"fixtures").c_str())||
        f.open((qa_root+L"fixtures\\..\\fixtures\\cb1-p7fel.mp4").c_str()))return 3;
    H read_again(CreateFileW(fixture.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr));
    if(!read_again.ok()||!a.checked())return 3;
    trace_puts("film source lock 7/7 checks passed; no HDMI/GPU");
    return 0;
}
static int manual_supervise_v75_film(const wchar_t* film,bool gui,const wchar_t* requester=nullptr){
    auto status=[&](const char* name,int rc){
        if(TVLED_V77_FILM_MANUAL==1&&gui){printf("native status: %s\n",name);fflush(stdout);}
        trace_printf("native status=%s rc=%d",name,rc);return rc;
    };
    if(!v75_film_qualified||!saved_worker_process)return status("guard_integrity_failed",64);
    trace_puts("film admission begin");
    FilmLock locked;
    if(!locked.open(film)){trace_fputs("Local film path/identity/file lock rejected. No trial consumed.\n",stderr);return status("source_rejected",3);}
    // Application exits after handing over its selected local file. Do not kill
    // it, allow it to terminate normally; other players stay forbidden.
    if(gui&&!qualify_requester(requester)){trace_puts("film requester rejected");return status("requester_rejected",3);}
    TaskbarBaseline initial,confirmed;
    if(!no_known_player()||!taskbar_preflight(true,&initial)){trace_puts("film other player or taskbar rejected");return status("guard_preflight_rejected",3);}
    NativeSupervisor lease(initial,locked.path);tvled_guard::Snapshot check{};
    const bool baseline=lease.snapshot(check)&&check.valid;
    const bool still_locked=baseline&&locked.checked();
    const bool probe=still_locked&&lease.probe_selected_film();
    if(!probe){
        trace_puts("film baseline/pin/source/probe rejected before receipt");
        if(gui)MessageBoxW(nullptr,L"Unsupported local P7 film, unqualified HDR10 baseline, or probe/pin failure. No display change attempted.",
            L"YU Player TV-led",MB_OK|MB_ICONWARNING);
        return status(!baseline?lease.snapshot_reason:!still_locked?"source_rejected":"source_probe_rejected",3);
    }
    const wchar_t* warning=L"Experimental TV-led local P7 FEL playback: first 15 seconds total lease, no audio or overlays. "
        L"Previous tests can leave the driver in Dolby Vision mode after exit, lose HDMI signal, or require a reboot. "
        L"One attempt only. No automatic retry. Keep the full-screen window focused. Proceed?";
    if(gui){
        if(MessageBoxW(nullptr,warning,TVLED_V77_FILM_MANUAL==1?L"YU Player TV-led V7.7 - one experimental attempt":TVLED_V76_FILM_MANUAL==1?L"YU Player TV-led V7.6 - one experimental attempt":L"YU Player TV-led V7.5 - one experimental attempt",
            MB_YESNO|MB_ICONWARNING|MB_DEFBUTTON2|MB_SETFOREGROUND)!=IDYES)return status("consent_declined",64);
    }else{
        const HANDLE in=GetStdHandle(STD_INPUT_HANDLE);DWORD cm=0;
        if(!GetConsoleMode(in,&cm))return 64;
        wprintf(L"%ls\nType exactly: I ACCEPT ONE V7.5 FILM TEST\n",warning);fflush(stdout);
        wchar_t phrase[128]{};DWORD read=0;
        if(!ReadConsoleW(in,phrase,127,&read,nullptr))return 64;
        while(read&&(phrase[read-1]==L'\n'||phrase[read-1]==L'\r'))phrase[--read]=0;
        if(std::wstring(phrase,read)!=L"I ACCEPT ONE V7.5 FILM TEST")return 64;
    }
    if(!locked.checked()||!no_known_player()||!taskbar_preflight(true,&confirmed)||!(initial==confirmed))return status("guard_preflight_rejected",3);
    // Validate actual clean HDR10 baseline and exact pinned artifacts before
    // consuming receipt or preparing any OS/NV output state.
    if(!lease.snapshot(check)||!check.valid||!locked.checked()){trace_puts("film recheck denied");return status("guard_preflight_rejected",3);}
    if(TVLED_V76_FILM_MANUAL==1&&!trace_ok)return status("guard_integrity_failed",64);
    const auto receipt_path=qa_root+(TVLED_V77_FILM_MANUAL==1?L"tvled-v77-film-manual-attempt.consumed":TVLED_V76_FILM_MANUAL==1?L"tvled-v76-film-manual-attempt.consumed":L"tvled-v75-film-manual-attempt.consumed");
    H once(CreateFileW(receipt_path.c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,
        FILE_ATTRIBUTE_NORMAL|FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
    if(!once.ok()){trace_puts("Single film attempt already consumed or receipt unavailable.");return status("attempt_consumed_or_unavailable",64);}
    const std::string rec=TVLED_V77_FILM_MANUAL==1?"YU-TVLED-V77-FILM-ONE-SHOT-CONSUMED\n":TVLED_V76_FILM_MANUAL==1?"YU-TVLED-V76-FILM-ONE-SHOT-CONSUMED\n":"YU-TVLED-V75-FILM-ONE-SHOT-CONSUMED\n";DWORD count=0;
    if(!WriteFile(once.h,rec.data(),DWORD(rec.size()),&count,nullptr)||count!=rec.size()||!FlushFileBuffers(once.h))return status("attempt_consumed_or_unavailable",64);
    trace_puts("film one-shot receipt committed; lease begin");
    auto r=tvled_guard::run(lease,15000);
    bool restored=lease.stopped_and_restored();
    trace_printf("{\"experimental\":true,\"local_user_film\":true,\"present_confirmed\":%s,\"software_recovery_verified\":%s,\"physical_picture_confirmed\":false,\"status\":\"%s\"}\n",
        r.first_present?"true":"false",restored?"true":"false",r.status.c_str());
    if(restored)return r.first_present?status("submitted_restored",0):status("no_submission_restored",5);
    // Never display a dialog/window while mode7 may still be active.
    trace_fputs("Software restoration NOT verified; keep Flutter hidden; no retry.\n",stderr);
    return status("restore_uncertain",4);
}
// The reference NativeSupervisor and restoration implementation are kept for
// code review. Actual transport activation and one-shot approval plumbing
// belong to private, separately validated lab builds, not this public QA.

}
#endif
