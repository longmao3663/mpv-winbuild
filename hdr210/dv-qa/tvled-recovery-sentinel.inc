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
    Attr attr;
    if(!handles.empty()&&(!attr.ptr||!UpdateProcThreadAttribute(attr.ptr,0,PROC_THREAD_ATTRIBUTE_HANDLE_LIST,handles.data(),
          handles.size()*sizeof(HANDLE),nullptr,nullptr)))return out;
    STARTUPINFOEXW si{};si.StartupInfo.cb=sizeof(si);si.lpAttributeList=attr.ptr;
    PROCESS_INFORMATION pi{};
    if(!CreateProcessW(self,cmd.data(),nullptr,nullptr,!handles.empty(),
           CREATE_SUSPENDED|CREATE_NO_WINDOW|EXTENDED_STARTUPINFO_PRESENT,nullptr,qa_root.c_str(),&si.StartupInfo,&pi))return out;
    H p(pi.hProcess),thread(pi.hThread);
    if((owned_job&&!AssignProcessToJobObject(owned_job,p.h))||ResumeThread(thread.h)==DWORD(-1)){
        TerminateProcess(p.h,2);WaitForSingleObject(p.h,2000);return out;
    }
    out.p=std::move(p);out.pid=pi.dwProcessId;return out;
}
struct Watch {
    H p,request,armed,proof,journal;
    uint64_t deadline=0;
};
static Watch start(const Wire&w,HANDLE job,HANDLE parent,bool mock){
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
    wchar_t args[256]; swprintf_s(args,L" --private-recovery-%ls %llX %llX %llX %llX %llX %llX %llX",
        mock?L"mock":L"driver",(unsigned long long)(uintptr_t)map.h,(unsigned long long)(uintptr_t)dp.h,
        (unsigned long long)(uintptr_t)dj.h,(unsigned long long)(uintptr_t)request.h,(unsigned long long)(uintptr_t)armed.h,(unsigned long long)(uintptr_t)proof.h,(unsigned long long)(uintptr_t)journal.h);
    auto proc=launch_self(args,{map.h,dp.h,dj.h,request.h,armed.h,proof.h,journal.h});
    if(!proc.p.ok())return out;
    out.p=std::move(proc.p);out.request=std::move(request);out.armed=std::move(armed);out.proof=std::move(proof);out.journal=std::move(journal);out.deadline=w.deadline;
    // readiness is explicit process acknowledgment, never inferred.
    HANDLE waits[]={out.armed.h,out.p.h};
    if(WaitForMultipleObjects(2,waits,FALSE,2000)!=WAIT_OBJECT_0){
        TerminateProcess(out.p.h,2);WaitForSingleObject(out.p.h,1500);return Watch{};
    }
    return out;
}
static int sentinel_main(bool mock,int argc,wchar_t**argv){
    if(argc!=9||(!mock&&!saved_worker_process&&!wcg_probe_enabled))return 64;
    HANDLE map=nullptr,parent=nullptr,job=nullptr,request=nullptr,armed=nullptr,proof=nullptr;
    if(!parse_handle(argv[2],map)||!parse_handle(argv[3],parent)||!parse_handle(argv[4],job)||
       !parse_handle(argv[5],request)||!parse_handle(argv[6],armed)||!parse_handle(argv[7],proof))return 64;
    HANDLE j=nullptr;if(!parse_handle(argv[8],j))return 64;
    H hm(map),hp(parent),hj(job),hr(request),ha(armed),hproof(proof),hjournal(j);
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
    // Normal parent finishes playback itself; emergency parent may be dead.
    // Atomic ownership of the *entire* isolated job is enforced by ending it,
    // then observing zero live worker/rendering processes before restoration.
    if(!TerminateJobObject(hj.h,2)||!empty_job(hj.h,GetTickCount64()+2500))return 12;
    if(mock){
        auto* journal=static_cast<native_mutators::Journal*>(MapViewOfFile(hjournal.h,FILE_MAP_WRITE,0,0,sizeof(native_mutators::Journal)));
        if(!journal)return 16;
        native_mutators::journal=journal;const auto before=native_mutators::flags();
        // Normal shutdown may already have consumed OFF; after a crash/timeout
        // only this same anonymous mapping can claim it. No real driver calls.
        const bool off=(before&native_mutators::entered)&&native_mutators::claim(native_mutators::off_claimed);
        const bool correct=bool(before&native_mutators::entered)&&off==!(before&native_mutators::off_claimed)&&!native_mutators::claim(native_mutators::off_claimed);
        native_mutators::journal=nullptr;UnmapViewOfFile(journal);if(!correct)return 16;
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
    // Renderer and old workers are dead. Never put Windows HDR on top of an
    // unknown/foreign mode7. Even if the parent died mid-SET, only this
    // target/lease can claim OFF once. Disarm only reads if OFF was claimed.
    bool off=fresh.op==WcgRestore||call_worker(base,Disarm,std::min(fresh.deadline,GetTickCount64()+2000),recovery.h,false,nullptr,hjournal.h);
    bool ok=off&&call_worker(base,Op(fresh.op),fresh.deadline,recovery.h,false,receipt,hjournal.h);
    UnmapViewOfFile(receipt);return ok?0:15;
}
static bool read_recovery_proof(Watch& watch){
    auto *proof=static_cast<const Proof*>(MapViewOfFile(watch.proof.h,FILE_MAP_READ,0,0,sizeof(Proof)));
    if(!proof)return false;
    bool valid=proof->magic==0x59565031&&proof->complete&&(proof->op==Restore||proof->op==WcgRestore);
    if(valid){
        const auto& r=proof->recovery;const auto& b=r.last;
        printf("sentinel proof phase=%u failure=%u hdr_set=%d wcg_set=%d timing_set=%d color_set=%d "
               "reads=%u elapsed=%llu hdr_on=%u wcg=%u mode=%u nv_mode=%u encoding=%u bpc=%u format=%u range=%u nv_bpc=%u "
               "timing=%u color=%u wire=%u exact=%u physical_picture_confirmed=false\n",
               U(r.phase),U(r.failure),r.hdr_set,r.wcg_set,r.timing_set,r.color_set,r.reads,(unsigned long long)r.elapsed,
               b.hdr_on,b.wcg_enabled,b.mode,b.nv_mode,b.encoding,b.bpc,b.format,b.range,b.nv_bpc,b.timing_match,b.color_match,r.wire_restored,r.exact);
        valid=proof->success&&r.exact;
    }else puts("sentinel restore proof incomplete");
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
    auto sentinel=start(w,j.h,control.p.h,true);
    if(!sentinel.p.ok()){TerminateProcess(control.p.h,2);return false;}
    auto* jv=static_cast<native_mutators::Journal*>(MapViewOfFile(sentinel.journal.h,FILE_MAP_WRITE,0,0,sizeof(native_mutators::Journal)));
    if(!jv){TerminateProcess(control.p.h,2);return false;}
    InterlockedExchange(&jv->flags,LONG(native_mutators::entered)|(test==2?LONG(native_mutators::off_claimed):0));
    if(test==1)TerminateProcess(control.p.h,88); // controller crash, only OUR child
    if(test==2)SetEvent(sentinel.request.h);    // normal restoration request
    const auto wait=WaitForSingleObject(sentinel.p.h,12000);
    DWORD code=0;bool ok=wait==WAIT_OBJECT_0&&GetExitCodeProcess(sentinel.p.h,&code)&&code==expected&&
        WaitForSingleObject(child.p.h,1500)==WAIT_OBJECT_0&&empty_job(j.h,GetTickCount64()+500);
    ok=ok&&jv->flags==LONG(native_mutators::entered|native_mutators::off_claimed);
    UnmapViewOfFile(jv);
    if(ok){auto *r=static_cast<const Proof*>(MapViewOfFile(sentinel.proof.h,FILE_MAP_READ,0,0,sizeof(Proof)));
        ok=r&&r->magic==0x59565031&&r->op==Restore&&r->complete&&r->success&&r->recovery.exact;if(r)UnmapViewOfFile(r);}
    TerminateProcess(control.p.h,2);WaitForSingleObject(control.p.h,1000);
    if(wait!=WAIT_OBJECT_0){TerminateProcess(sentinel.p.h,2);WaitForSingleObject(sentinel.p.h,1000);}
    printf("sentinel test=%d code=%lu only-own-job-empty=%s\n",test,code,ok?"true":"false");return ok;
}
static int run_mock_tests() {
    return mock_test(20,0)&&mock_test(21,1)&&mock_test(22,2)?0:3;
}

static bool no_known_player() {
    H h(CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS,0));if(!h.ok())return false;
    PROCESSENTRY32W p{};p.dwSize=sizeof(p);
    if(!Process32FirstW(h.h,&p))return false;
    do {
        const wchar_t* names[]={L"YUPlayer.exe",L"mpv.exe",L"vlc.exe",L"kodi.exe",L"PotPlayerMini64.exe",L"ffplay.exe",L"mpc-hc64.exe",L"mpc-be64.exe",
            L"windows-tvled-hdmi-v6.exe",L"windows-tvled-hdmi-v6-live.exe",L"windows-tvled-hdmi-v5-live.exe",L"windows-tvled-hdmi-v5.exe",L"windows-tvled-hdmi-v4-live.exe",L"windows-tvled-hdmi-v4.exe",L"windows-tvled-hdmi-live.exe",L"windows-tvled-hdmi-v3.exe",L"windows-tvled-hdmi-v2.exe"};
        for(const auto name:names)if(!_wcsicmp(p.szExeFile,name))return false;
    }while(Process32NextW(h.h,&p));
    return GetLastError()==ERROR_NO_MORE_FILES;
}
class NativeSupervisor final:public RealMock {
    Watch watch;
    uint64_t end=0;
    bool restored_by_sentinel=false,restore_requested=false;
    bool work(Op op,uint64_t deadline){
        if(!saved_worker_process||!job.ok()||!watch.p.ok()||WaitForSingleObject(watch.p.h,0)!=WAIT_TIMEOUT)return false;
        printf("driver-worker op=%u start\n",U(op));fflush(stdout);bool ok=call_worker(base,op,std::min(deadline,end),job.h,false,nullptr,watch.journal.h);printf("driver-worker op=%u ok=%u\n",U(op),ok?1:0);fflush(stdout);return ok;
    }
    bool await_sentinel() {
        if(restored_by_sentinel)return true;
        if(!watch.p.ok())return false;
        if(!restore_requested){SetEvent(watch.request.h);restore_requested=true;}
        DWORD wait=WaitForSingleObject(watch.p.h,14000),rc=1;
        restored_by_sentinel=wait==WAIT_OBJECT_0&&GetExitCodeProcess(watch.p.h,&rc)&&rc==0;
        if(wait==WAIT_OBJECT_0){const bool exact=read_recovery_proof(watch);restored_by_sentinel=restored_by_sentinel&&exact;}printf("recovery-sentinel wait=%lu code=%lu exact=%u physical_picture_confirmed=false\n",wait,rc,restored_by_sentinel?1:0);fflush(stdout);
        return restored_by_sentinel;
    }
    bool message_identity_ok()override{return work(Timing,GetTickCount64()+750);}
    bool disarm_transport(uint64_t deadline)override{return work(Disarm,deadline);}
public:
    NativeSupervisor(){physical_review=true;}
    ~NativeSupervisor() override{if(watch.p.ok()&&!restored_by_sentinel)await_sentinel();}
    // The first screenshot/identity capture happens before mutation and needs
    // exact known initial mode. Both candidates are fixed, never generic exe.
    bool snapshot(tvled_guard::Snapshot& s)override {
        // Only one of two explicit lab snapshots, not arbitrary Windows HDR.
        if(!no_known_player()||!RealMock::snapshot(s)||!accepted_hdr_baseline(base))return false;
        Shot after;Sleep(100);
        if(!capture(after)||!stable_lab_baseline(base,after))return false;
        // All pinned files must be locked BEFORE Windows HDR or driver mutation.
        return lock_qa_artifacts();
    }

    bool prepare(const tvled_guard::Snapshot&,uint64_t deadline)override {
        if(!saved_worker_process||!no_known_player())return false;
        end=deadline;job=create_job(2);if(!job.ok())return false;
        Wire w;if(!pack(w,base,Restore,deadline))return false;
        watch=start(w,job.h,GetCurrentProcess(),false);
        if(!watch.p.ok())return false;
        puts("independent recovery sentinel armed");fflush(stdout);return work(Prepare,deadline);
    }
    bool same(const tvled_guard::Snapshot&)override {
        if(!watch.p.ok())return RealMock::same({});
        // No direct driver read in live phase, to avoid blocking guard. If
        // deadline elapsed, independent sentinel owns identity-bound restore.
        return restored_by_sentinel||work(Same,GetTickCount64()+750);
    }
    bool unchanged_timing(const tvled_guard::Snapshot&)override {
        if(!watch.p.ok())return RealMock::unchanged_timing({});
        return restored_by_sentinel||work(Timing,GetTickCount64()+750);
    }
    bool prepared_ok(const tvled_guard::Snapshot&)override{return work(Prepared,GetTickCount64()+750);}
    bool mode7(const tvled_guard::Snapshot&,uint64_t deadline)override{return pipe_quiet()&&work(SetMode7,deadline);}
    bool mode7_ok(const tvled_guard::Snapshot&)override{return work(Mode7Okay,GetTickCount64()+750);}
    bool play(uint64_t deadline)override{return GetTickCount64()<deadline&&pipe_quiet()&&line("PLAY "+nonce);}
    bool restore(const tvled_guard::Snapshot&,uint64_t)override{return await_sentinel();}
    bool exact(const tvled_guard::Snapshot&)override{return restored_by_sentinel;}
    bool stopped_and_restored(){return await_sentinel();}
};
// The reference NativeSupervisor and restoration implementation are kept for
// code review. Actual transport activation and one-shot approval plumbing
// belong to private, separately validated lab builds, not this public QA.

}
#endif
