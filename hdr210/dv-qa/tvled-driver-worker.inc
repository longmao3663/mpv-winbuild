// Experimental process isolation for display-driver calls.
// This object is compiled in the guarded review build, but all physical
// admission remains BLOCKED. A future live build must be separately authorized.
#ifdef TVLED_NATIVE_REVIEW
#include <type_traits>
namespace worker_review {
enum Op:U { Same=1,Timing,Prepared,Mode7Okay,Exact,Prepare,SetMode7,Restore,Disarm,WcgPrepare,WcgRestore,VerifySDR };
struct Wire {
    U magic=0x59475631,version=1,op=0,caller=0;
    uint64_t deadline=0;
    LUID source_adapter{},target_adapter{};
    U source=0,target=0,display=0,count=0;
    wchar_t gdi[CCHDEVICENAME]{},monitor[128]{};
    DISPLAYCONFIG_PATH_INFO path{};
    DISPLAYCONFIG_MODE_INFO modes[64]{};
    DISPLAYCONFIG_GET_ADVANCED_COLOR_INFO_2 adv{};
    NV_HDR_COLOR_DATA hdr{}; NV_COLOR_DATA color{};
    NV_HDR_CAPABILITIES caps{};
};
static_assert(std::is_standard_layout_v<Wire> && std::is_trivially_copyable_v<Wire>);
struct Proof {
    U magic=0x59565031, op=0;
    volatile LONG started_phase=0;
    U complete=0,success=0;
    int32_t init_status=NVAPI_ERROR;
    tvled_prepare::Result prep{};
    tvled_restore::Result recovery{};
    native_mutators::ModeProof mode_proof{};
};
static bool pack(Wire &w,const Shot& base,Op op,uint64_t deadline) {
    if(!base.qualified||base.paths.size()!=1||base.modes.empty()||base.modes.size()>64||
       base.id.gdi.empty()||base.id.gdi.size()>=CCHDEVICENAME||base.id.path.empty()||base.id.path.size()>=128)return false;
    w={};w.op=op;w.caller=GetCurrentProcessId();w.deadline=deadline;
    w.source_adapter=base.id.source_adapter;w.target_adapter=base.id.target_adapter;
    w.source=base.id.source;w.target=base.id.target;w.display=base.id.display;
    std::copy(base.id.gdi.begin(),base.id.gdi.end(),w.gdi);
    std::copy(base.id.path.begin(),base.id.path.end(),w.monitor);
    w.path=base.paths[0];w.count=(U)base.modes.size();
    std::copy(base.modes.begin(),base.modes.end(),w.modes);w.adv=base.adv;w.hdr=base.hdr;w.color=base.color;w.caps=base.caps;
    return true;
}
static bool unpack(const Wire& w,Shot& s) {
    if(w.magic!=0x59475631||w.version!=1||w.count<1||w.count>64||
       w.gdi[CCHDEVICENAME-1]||w.monitor[127]||!w.display||w.op<Same||w.op>VerifySDR||w.deadline<=GetTickCount64())return false;
    s.id.source_adapter=w.source_adapter;s.id.target_adapter=w.target_adapter;s.id.source=w.source;s.id.target=w.target;s.id.display=w.display;
    s.id.gdi=w.gdi;s.id.path=w.monitor;s.paths={w.path};
    s.modes.assign(w.modes,w.modes+w.count);s.color=w.color;s.hdr=w.hdr;s.adv=w.adv;s.caps=w.caps;
    s.dc=s.ai=ERROR_SUCCESS;s.di=s.cc=s.hc=s.cap=NVAPI_OK;s.identity=s.qualified=monitor_is_one(s);
    return s.qualified;
}
static bool do_operation(const Wire &w,Proof& proof){
    Shot base,cur;
    if(!unpack(w,base))return false;
    if(!native_mutators::journal)return false;
    if(w.op==VerifySDR){
        InterlockedExchange64(&native_mutators::journal->neutral_verified_tick,0);
        InterlockedExchange(&proof.started_phase,1200);
    }
    if(w.op==Restore||w.op==WcgRestore||w.op==VerifySDR){
        const auto until=std::min(w.deadline,GetTickCount64()+600);
        do{
            if(capture(cur)&&cur.identity){
                if(!(cur.id==base.id)||!cur.target_qualifies)return false;
                break;
            }
            Sleep(50);
        }while(GetTickCount64()<until);
        if(!cur.identity||!(cur.id==base.id)||!cur.target_qualifies)return false;
    } else if(!native_mutators::latest(base,cur)||!cur.target_qualifies)return false;
    // The original approved snapshot is immutable across worker processes;
    // verify actual current identity before using its independently captured
    // HDR/WCG/format flags. Nothing from a prior Windows boot is hardcoded.
    base.target_qualifies=cur.target_qualifies;
    base.hdr_active=base.adv.highDynamicRangeSupported&&base.adv.highDynamicRangeUserEnabled&&
        base.adv.activeColorMode==DISPLAYCONFIG_ADVANCED_COLOR_MODE_HDR&&!base.adv.advancedColorLimitedByPolicy;
    if(!accepted_hdr_baseline(base))return false;
    switch(w.op){
        case Same:return true;
        case Timing:return same_timing(base,cur);
        case Prepared:return native_mutators::rgb8_full(base,cur)&&cur.hdr.hdrMode==NV_HDR_MODE_OFF;
        case Mode7Okay:return native_mutators::flags()&native_mutators::off_claimed?false:
            (native_mutators::flags()&native_mutators::entered)&&
            tvled_mode::evaluate(native_mutators::mode_observation(base,cur,true),7,TVLED_V75_FILM_MANUAL==1)==0&&
            (TVLED_V75_FILM_MANUAL!=1||InterlockedCompareExchange(&native_mutators::journal->mode7_cc_plus_one,0,0)==LONG(cur.color.data.colorimetry+1));
        case Exact:return same_timing(base,cur)&&color_equal(base,cur);
        case WcgPrepare:
            if(lab_baseline(base)!=tvled_lab::Baseline::hdr_42212_wcg_on)return false;
            proof.prep=native_mutators::prepare(base,w.deadline,&proof.started_phase,false);return proof.prep.ok();
        case Prepare:proof.prep=native_mutators::prepare(base,w.deadline,&proof.started_phase);return proof.prep.ok();
        case SetMode7:return native_mutators::mode7_after_exclusive(base,true,w.deadline,proof.mode_proof);
        case WcgRestore:
        case Restore:proof.recovery=native_mutators::restore_after_child_exited(base,true,w.deadline,&proof.started_phase,true);
            return proof.recovery.exact&&proof.recovery.failure==tvled_restore::Failure::none;
        case Disarm:return native_mutators::disarm_while_child_held(base,w.deadline,proof.mode_proof);
        case VerifySDR: {
            // Reserve cleanup/receipt margin before parent hard wait deadline.
            InterlockedExchange(&proof.started_phase,1201);
            const auto now=GetTickCount64();
            const auto inside=w.deadline>now+300?w.deadline-300:now;
            bool verified=native_mutators::verify_post_owner_sdr(base,inside,proof.mode_proof);
            InterlockedExchange(&proof.started_phase,1202);
            return verified;
        }
        default:return false;
    }
}
// Snapshot exists only in anonymous mappings held by the parent. A worker is
// created suspended and inherits exactly those handles through an attribute list.
static bool parse_handle(const wchar_t *p,HANDLE&h) {
    wchar_t*end=nullptr;unsigned long long value=wcstoull(p,&end,16);
    if(!p[0]||*end||!value||value==~0ULL)return false;h=(HANDLE)(uintptr_t)value;return true;
}
// In published source no build option may enable actual display mutation.
static constexpr bool wcg_probe_enabled=false;
#ifndef TVLED_V74_LOCAL_MANUAL
#define TVLED_V74_LOCAL_MANUAL 0
#endif
static constexpr bool saved_worker_process=TVLED_V74_LOCAL_MANUAL==1&&v74_live_qualified;
static bool allow_operation(U op) {
    return saved_worker_process||(wcg_probe_enabled&&(op==WcgPrepare||op==WcgRestore||op==Same||op==Timing||op==Exact));
}
[[maybe_unused]] static int worker_main(const wchar_t *maparg,const wchar_t *parentarg,const wchar_t *proofarg,bool mock=false,const wchar_t* journalarg=nullptr) {
    if(!mock&&!saved_worker_process&&!wcg_probe_enabled)return 64;
    HANDLE map=nullptr,parent=nullptr,receipt=nullptr;
    if(!parse_handle(maparg,map)||!parse_handle(parentarg,parent)||!parse_handle(proofarg,receipt))return 64;
    H map_h(map),parent_h(parent),receipt_h(receipt);
    if(WaitForSingleObject(parent_h.h,0)!=WAIT_TIMEOUT)return 64;
    auto *view=static_cast<const Wire*>(MapViewOfFile(map_h.h,FILE_MAP_READ,0,0,sizeof(Wire)));
    if(!view)return 64;
    Wire w=*view;UnmapViewOfFile(view);
    if(!mock&&(!allow_operation(w.op)||w.op==SetMode7))return 64;
    // Both live caller PID and unexpired lease required. Verify actual executable
    // path of parent matches same restricted guard; handle supplied by parent.
    wchar_t pth[32768],self[32768];DWORD sz=32768;
    if(w.caller!=GetProcessId(parent_h.h)||!GetModuleFileNameW(nullptr,self,32768)||
        !QueryFullProcessImageNameW(parent_h.h,0,pth,&sz)||_wcsicmp(pth,self)||
        GetTickCount64()>=w.deadline)return 64;
    auto *proof=static_cast<Proof*>(MapViewOfFile(receipt_h.h,FILE_MAP_WRITE,0,0,sizeof(Proof)));
    if(!proof||proof->magic!=0x59565031||proof->op!=w.op){if(proof)UnmapViewOfFile(proof);return 64;}
    if(mock) {
        // Deliberately no GPU/driver/display APIs. Exercise the actual
        // cross-process proof mapping, including same pinned worker executable.
        if(w.op!=Prepare){UnmapViewOfFile(proof);return 64;}
        proof->init_status=0;proof->prep.phase=tvled_prepare::Phase::hdr_release_wait;
        proof->prep.failure=tvled_prepare::Failure::hdr_release_timeout;
        proof->prep.windows_set_status=0;proof->prep.color_set_status=-1;
        proof->prep.reads=72;proof->prep.elapsed=3500;
        proof->prep.last.health=tvled_prepare::Health::valid;proof->prep.last.nv_mode=2;
        InterlockedExchange(&proof->started_phase,LONG(proof->prep.phase));
        proof->success=0;proof->complete=1;UnmapViewOfFile(proof);return 3;
    }
    if(w.op==Prepare||w.op==WcgPrepare)proof->prep.failure=tvled_prepare::Failure::baseline_unqualified;
    if(w.op==VerifySDR)InterlockedExchange(&proof->started_phase,1199);
    proof->init_status=NvAPI_Initialize();
    if(proof->init_status!=NVAPI_OK){proof->complete=1;UnmapViewOfFile(proof);return 2;}
    HANDLE j=nullptr;
    if(!journalarg||!parse_handle(journalarg,j)){NvAPI_Unload();UnmapViewOfFile(proof);return 64;}
    H hj(j);
    auto* journal=static_cast<native_mutators::Journal*>(MapViewOfFile(j,FILE_MAP_WRITE,0,0,sizeof(native_mutators::Journal)));
    if(!journal){NvAPI_Unload();UnmapViewOfFile(proof);return 64;}
    native_mutators::journal=journal;
    auto ok=do_operation(w,*proof);
    native_mutators::journal=nullptr;UnmapViewOfFile(journal);
    if(w.op==VerifySDR)InterlockedExchange(&proof->started_phase,1203);
    NvAPI_Unload();
    if(w.op==VerifySDR)InterlockedExchange(&proof->started_phase,1204);
    proof->success=ok?1:0;proof->complete=1;UnmapViewOfFile(proof);return ok?0:3;
}
struct Attr {
    std::vector<char> mem;
    LPPROC_THREAD_ATTRIBUTE_LIST ptr=nullptr;
    Attr(){SIZE_T n=0;InitializeProcThreadAttributeList(nullptr,1,0,&n);mem.resize(n);
        auto p=(LPPROC_THREAD_ATTRIBUTE_LIST)mem.data();if(n&&InitializeProcThreadAttributeList(p,1,0,&n))ptr=p;}
    ~Attr(){if(ptr)DeleteProcThreadAttributeList(ptr);}
};
[[maybe_unused]] static bool call_worker(const Shot& base,Op operation,uint64_t deadline,HANDLE owned_job,bool mock=false,Proof* copy_out=nullptr,HANDLE journal=nullptr){
    // Separate build-time and runtime capability gates exist. This review source
    // cannot launch destructive API calls or hand out the worker's mapping.
    if((!allow_operation(operation)&&!mock)||operation==SetMode7||GetTickCount64()>=deadline)return false;
    SECURITY_ATTRIBUTES inheritable{sizeof(inheritable),nullptr,TRUE};
    H map(CreateFileMappingW(INVALID_HANDLE_VALUE,&inheritable,PAGE_READWRITE,0,sizeof(Wire),nullptr));
    if(!map.ok())return false;
    auto *view=static_cast<Wire*>(MapViewOfFile(map.h,FILE_MAP_WRITE,0,0,sizeof(Wire)));
    if(!view)return false;
    Wire w;if(mock){w.op=Prepare;w.caller=GetCurrentProcessId();w.deadline=deadline;}else if(!pack(w,base,operation,deadline)){UnmapViewOfFile(view);return false;}
    *view=w;UnmapViewOfFile(view);
    HANDLE dup=nullptr;
    if(!DuplicateHandle(GetCurrentProcess(),GetCurrentProcess(),GetCurrentProcess(),&dup,
        PROCESS_QUERY_LIMITED_INFORMATION|SYNCHRONIZE,TRUE,0))return false;
    H parent(dup);
    H receipt(CreateFileMappingW(INVALID_HANDLE_VALUE,&inheritable,PAGE_READWRITE,0,sizeof(Proof),nullptr));
    if(!receipt.ok())return false;
    auto *pv=static_cast<Proof*>(MapViewOfFile(receipt.h,FILE_MAP_WRITE,0,0,sizeof(Proof)));
    if(!pv)return false;Proof initial;initial.op=operation;*pv=initial;UnmapViewOfFile(pv);
    if(!mock&&!journal)return false;
    std::vector<HANDLE> handles{map.h,parent.h,receipt.h};if(!mock)handles.push_back(journal);
    STARTUPINFOEXW si{};si.StartupInfo.cb=sizeof(si);
    trace_inherit(si.StartupInfo,handles);
    Attr attr;if(!attr.ptr||!UpdateProcThreadAttribute(attr.ptr,0,PROC_THREAD_ATTRIBUTE_HANDLE_LIST,handles.data(),handles.size()*sizeof(HANDLE),nullptr,nullptr))return false;
    wchar_t self[32768];if(!GetModuleFileNameW(nullptr,self,32768))return false;
    wchar_t arg[160];swprintf_s(arg,L" %ls %llX %llX %llX",
        mock?L"--private-prepare-proof-mock":L"--private-driver-worker",(unsigned long long)(uintptr_t)map.h,(unsigned long long)(uintptr_t)parent.h,(unsigned long long)(uintptr_t)receipt.h);
    std::wstring command=quote(self)+arg;
    if(!mock){wchar_t j[32];swprintf_s(j,L" %llX",(unsigned long long)(uintptr_t)journal);command+=j;}
    si.lpAttributeList=attr.ptr;
    PROCESS_INFORMATION pi{};
    if(!CreateProcessW(self,command.data(),nullptr,nullptr,TRUE,EXTENDED_STARTUPINFO_PRESENT|CREATE_NO_WINDOW|CREATE_SUSPENDED,
       nullptr,qa_root.c_str(),&si.StartupInfo,&pi))return false;
    H p(pi.hProcess),th(pi.hThread);
    log_owned_role("driver_worker",p.h,pi.dwProcessId,U(operation),mock);
    if(!AssignProcessToJobObject(owned_job,p.h)||ResumeThread(th.h)==DWORD(-1)){
        TerminateProcess(p.h,2);WaitForSingleObject(p.h,2000);return false;}
    bool verified_sdr=false;
    auto emit_proof=[&](bool exited){
        if(operation!=Prepare&&operation!=WcgPrepare&&operation!=Restore&&operation!=WcgRestore&&operation!=SetMode7&&operation!=Disarm&&operation!=VerifySDR)return;
        auto *r=static_cast<const Proof*>(MapViewOfFile(receipt.h,FILE_MAP_READ,0,0,sizeof(Proof)));
        if(!r){trace_puts("prepare proof missing");fflush(stdout);return;}
        if(r->magic!=0x59565031||r->op!=operation||!exited||!r->complete){
            trace_printf("driver proof incomplete last_phase=%ld exited=%d\n",(long)r->started_phase,exited);UnmapViewOfFile(r);fflush(stdout);return;
        }
        if(copy_out)memcpy(copy_out,r,sizeof(Proof));
        if(operation==SetMode7||operation==Disarm||operation==VerifySDR){
            const auto& m=r->mode_proof;const auto& p=m.poll;
            verified_sdr=operation==VerifySDR && r->success==1 && r->init_status==NVAPI_OK &&
                p.exact && !p.fatal && !p.timed_out && !p.last_mask && p.stable>=2 &&
                tvled_v7::neutral_sdr(p.last);
            trace_printf("mode proof op=%u set_status=%d elapsed=%llu pre_mask=0x%05X reads=%u first_mask=0x%05X last_mask=0x%05X "
                   "ever_mask=0x%05X stable=%u exact=%u fatal=%u timeout=%u success=%u\n",
                   operation,m.set_status,(unsigned long long)m.elapsed,m.pre_mask,p.reads,p.first_mask,p.last_mask,p.ever_mask,
                   p.stable,p.exact,p.fatal,p.timed_out,r->success);
            native_mutators::print_mode_observation("base",m.baseline,0);
            native_mutators::print_mode_observation("pre",m.before,m.pre_mask);
            if(p.reads){native_mutators::print_mode_observation("first",p.first,p.first_mask);
                native_mutators::print_mode_observation("last",p.last,p.last_mask);}
            UnmapViewOfFile(r);fflush(stdout);return;
        }
        if(operation==Restore||operation==WcgRestore){
            const auto& a=r->recovery;const auto& b=a.last;
            trace_printf("restore proof phase=%u failure=%u hdr_set=%d wcg_set=%d timing_set=%d color_set=%d "
                   "reads=%u elapsed=%llu health=%u hdr_on=%u wcg=%u active_mode=%u mode=%u "
                   "encoding=%u os_bpc=%u format=%u range=%u nv_bpc=%u timing_match=%u color_match=%u "
                   "wire_restored=%u exact=%u physical_picture_confirmed=false\n",
                   U(a.phase),U(a.failure),a.hdr_set,a.wcg_set,a.timing_set,a.color_set,a.reads,
                   (unsigned long long)a.elapsed,U(b.health),b.hdr_on,b.wcg_enabled,b.mode,b.nv_mode,
                   b.encoding,b.bpc,b.format,b.range,b.nv_bpc,b.timing_match,b.color_match,a.wire_restored,a.exact);
            UnmapViewOfFile(r);fflush(stdout);return;
        }
        const auto& a=r->prep;const auto& b=a.last;
        trace_printf("prepare proof phase=%u failure=%u windows_set=%d color_set=%d wcg_set=%d nvapi_init=%d reads=%u elapsed=%llu health=%u "
               "dc=%d adv=%d nv_hdr_get=%d nv_color_get=%d hdr_enabled=%u hdr_active=%u advanced_mode=%u mode=%u wcg_supported=%u wcg_user_enabled=%u "
               "os_encoding=%u os_bpc=%u format=%u colorimetry=%u range=%u bpc_enum=%u "
               "desktop=%ux%u signal=%ux%u hz=%u/%u desktop_pixel_format=%u\n",
               U(a.phase),U(a.failure),a.windows_set_status,a.color_set_status,a.wcg_set_status,r->init_status,a.reads,
               (unsigned long long)a.elapsed,U(b.health),b.dc_status,b.advanced_status,b.nv_hdr_status,b.nv_color_status,
               b.hdr_enabled,b.hdr_active,b.active_advanced_mode,b.nv_mode,b.wcg_supported,b.wcg_user_enabled,b.os_encoding,b.os_bpc,
               b.nv_format,b.nv_colorimetry,b.nv_range,b.nv_bpc,b.desktop_w,b.desktop_h,b.signal_w,b.signal_h,b.hz_num,b.hz_den,b.desktop_pixel_format);
        UnmapViewOfFile(r);fflush(stdout);
    };
    auto now=GetTickCount64();auto remain=(DWORD)(deadline>now?deadline-now:0);
    if(WaitForSingleObject(p.h,remain)!=WAIT_OBJECT_0){
        TerminateProcess(p.h,2);
        // A stuck kernel call may not terminate within this deadline. Caller
        // must mark uncertain and never start competing NVAPI SET recovery.
        bool gone=WaitForSingleObject(p.h,1500)==WAIT_OBJECT_0;emit_proof(gone);return false;
    }
    emit_proof(true);DWORD rc=0;if(!GetExitCodeProcess(p.h,&rc))return false;
    trace_printf("v7.2 process role=driver_worker_exit t=%llu pid=%lu op=%u exit=%lu\n",
        (unsigned long long)GetTickCount64(),pi.dwProcessId,U(operation),rc);fflush(stdout);
    if(mock){
        auto *r=static_cast<const Proof*>(MapViewOfFile(receipt.h,FILE_MAP_READ,0,0,sizeof(Proof)));if(!r)return false;
        bool correct=rc==3&&r->magic==0x59565031&&r->op==Prepare&&r->complete&&r->prep.phase==tvled_prepare::Phase::hdr_release_wait&&
            r->prep.failure==tvled_prepare::Failure::hdr_release_timeout&&r->prep.windows_set_status==0&&r->prep.color_set_status==-1&&
            r->prep.last.nv_mode==2&&r->prep.reads==72;
        UnmapViewOfFile(r);return correct;
    }
    return rc==0 && (operation!=VerifySDR || verified_sdr);
}
} // namespace worker_review
#endif
