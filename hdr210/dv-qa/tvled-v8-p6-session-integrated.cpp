// SPDX-License-Identifier: GPL-2.0-or-later
// Integrated P6 timing-only session. Default executable is a true GET-only
// production transport preflight; physical branch is compiled separately only
// as an audit target and never executes without per-session operator consent.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <bcrypt.h>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <algorithm>
#include <filesystem>
#include <vector>
#include "tvled-v8-p6-owner-session.h"
#include "tvled-v8-p6-qa-operator-grant.h"
#include "tvled-v8-p6-session-observer.h"
#include "tvled-v8-p6-session-device.h"
#ifndef TVLED_P6_MANUAL_QUALIFIED
#define TVLED_P6_MANUAL_QUALIFIED 0
#endif
namespace {
namespace ow=tvled_v8::p6_owner_session;
namespace ob=tvled_v8::p6_session_observer;
namespace nt=tvled_v8::p6_native_timing;

namespace dev=tvled_v8::p6_session_device;
using tvled_v8::HdmiLinkState;
using tvled_v8::p6::exact_snapshot;
constexpr uint64_t entry_duration=15000,recovery_duration=8000;
volatile LONG cancel_requested=0;
SRWLOCK ctrl_lock=SRWLOCK_INIT;
volatile LONG* active_word{};
struct ConsoleStop {
    explicit ConsoleStop(ow::OwnerSession& session){
        AcquireSRWLockExclusive(&ctrl_lock);active_word=session.dispatch_word();
        ReleaseSRWLockExclusive(&ctrl_lock);
    }
    ~ConsoleStop(){
        AcquireSRWLockExclusive(&ctrl_lock);active_word=nullptr;ReleaseSRWLockExclusive(&ctrl_lock);
    }
};
BOOL WINAPI console_control(DWORD kind){
    if(kind==CTRL_C_EVENT||kind==CTRL_BREAK_EVENT){
        AcquireSRWLockExclusive(&ctrl_lock);
        if(active_word)InterlockedExchange(active_word,-1);
        InterlockedExchange(&cancel_requested,1);
        ReleaseSRWLockExclusive(&ctrl_lock);return TRUE;
    }
    return FALSE; // Cannot guarantee recovery if the console/process is killed.
}
bool cancelled(){return InterlockedCompareExchange(&cancel_requested,0,0)!=0;}
std::wstring own_image(){
    std::wstring s(32768,L'\0');DWORD n=GetModuleFileNameW(nullptr,s.data(),DWORD(s.size()));
    if(!n||n>=s.size())return {};s.resize(n);return s;
}
std::string image_sha(const std::wstring&path){
    ow::Handle f(CreateFileW(path.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr));
    LARGE_INTEGER size{};if(!f.ok()||!GetFileSizeEx(f.h,&size)||size.QuadPart<=0||size.QuadPart>32*1024*1024)return {};
    std::vector<unsigned char> bytes(size_t(size.QuadPart));DWORD got{};
    if(!ReadFile(f.h,bytes.data(),DWORD(bytes.size()),&got,nullptr)||got!=bytes.size())return {};
    ow::Bytes32 h{};if(!ow::sha256(bytes.data(),bytes.size(),h))return {};
    auto hs=ow::hex_digest(h);std::string out;for(auto ch:hs)out.push_back(static_cast<char>(ch));return out;
}
nt::Actor actor(const ow::Identity&a){return {a.pid,a.birth,a.session};}
ow::Identity actor(const nt::Actor&a){return {a.pid,a.birth,a.session};}
bool same_metadata(const obs::Result&r,const ob::SampleMeta&m){
    auto match=[](const obs::Calls&c,const ob::TargetCalls&x){return c.active_paths==x.active_paths&&
        c.sizes==x.sizes&&c.paths==x.paths&&c.source_name==x.source_name&&c.target_name==x.target_name&&c.display_id==x.display_id;};
    // Owner retains NVAPI; observer uses its own lifetime. Compare each call
    // status and endpoint field, allow optional unload only as lifetime evidence.
    return r.init==m.init&&(!r.unload||r.unload==0)&&(!m.unload||m.unload==0)&&
        r.reason==m.reason&&match(r.first,m.first)&&match(r.last,m.last);
}
bool digest_endpoint(const HdmiLinkState&s,ow::Bytes32&out){
    if(!dev::sony_target(s))return false;const auto&i=*s.identity.value;
    // Explicit stable endpoint identity; include complete GDI/device path.
    std::string v=std::to_string(i.adapter_hi)+"|"+std::to_string(i.adapter_lo)+"|"+std::to_string(i.source_id)+
        "|"+std::to_string(i.target_id)+"|"+std::to_string(i.nv_id)+"|"+i.gdi+"|"+i.path;
    return ow::sha256(v.data(),v.size(),out);
}
nt::Binding contract_binding(const ow::Binding&b){
    return {b.nonce.hi,b.nonce.lo,b.generation,b.entry_until,b.recovery_until,actor(b.owner),actor(b.observer),actor(b.sentinel)};
}
bool append_pair(ow::EvidenceJournal&journal,ow::Kind kind,uint64_t op,const nt::Pair&p,const ob::CaptureMeta&m,
                 uint64_t until,uint64_t&flushed){
    if(m.canonical_wire.empty())return false;
    return journal.append(kind,op,kind==ow::Kind::intent?ow::current_identity():actor(p.second.reader),p.first.value.begin_ms,p.second.value.end_ms,
        m.canonical_wire.data(),m.canonical_wire.size(),until,flushed);
}
bool capture(ob::Session&watch,dev::TimingOnlyDevice&device,uint64_t op,uint64_t deadline,
             nt::Pair&p,ob::CaptureMeta&m,const HdmiLinkState*exact=nullptr,std::optional<nt::Action> transition={},bool rejected=false){
    if(!watch.live())return false;
    if(transition){
        if(!watch.transition(op,*transition,rejected,deadline,p,m))return false;
    }else if(op==1){
        if(!watch.capture(op,nt::Profile::original_hdr,deadline,p,exact,&m))return false;
    }else if(!watch.capture_any(op,deadline,p,exact,&m))return false;
    obs::Result own{};
    return (!exact||exact_snapshot(*exact,p.second.value))&&device.read_obs(own)&&exact_snapshot(p.second.value,own.link)&&
           same_metadata(own,m.first)&&same_metadata(own,m.second)&&watch.live();
}
int report(const char*reason,bool physical_attempted=false){
    std::printf("P6 session stopped: %s; physical_attempted=%d physical_picture_confirmed=false\n",reason,physical_attempted?1:0);
    std::fflush(stdout);return physical_attempted?3:64;
}
struct Ticket {
    ow::Identity controller,owner;
    ow::Nonce nonce;
    uint64_t generation,entry,recovery;
    DWORD manual;
    wchar_t qa_request[33];
};
int owner(HANDLE controller_handle,HANDLE ticket_handle){
    ow::Handle ctrl(controller_handle),pipe(ticket_handle);
    Ticket t{};DWORD bytes{};
    if(GetFileType(pipe.h)!=FILE_TYPE_PIPE||!ReadFile(pipe.h,&t,sizeof(t),&bytes,nullptr)||bytes!=sizeof(t)||
       !(ow::current_identity()==t.owner)||!(ow::identify(ctrl.h)==t.controller)||t.manual>2||t.qa_request[32]||
       (t.manual==2?!tvled_v8::p6_qa_grant::request(t.qa_request):t.qa_request[0]!=0)||
       t.generation>GetTickCount64()||t.entry!=t.generation+entry_duration||
       t.recovery!=t.entry+recovery_duration||GetTickCount64()>=t.entry)return report("controller_ticket");
    const bool real=t.manual!=0;
    if(real&&!TVLED_P6_MANUAL_QUALIFIED)return report("physical_compile_gate_closed");
    BOOL in_job{};
    if(real&&(!IsProcessInJob(GetCurrentProcess(),nullptr,&in_job)||in_job))return report("owner_job");
    if(!SetConsoleCtrlHandler(console_control,TRUE))return report("control_handler");
    auto control=ow::RetainedProcess::adopt_verified(std::move(ctrl),t.controller);
    if(!control.live())return report("controller_identity");
    const auto image=own_image(),roles=image+L".roles.exe";
    const auto pin=image_sha(roles);
    if(image.empty()||pin.size()!=64||_stricmp(pin.c_str(),TVLED_P63_PIN))return report("role_image_pin");
    const auto nonce=t.nonce;
    const auto generation=t.generation,entry_until=t.entry,recovery_until=t.recovery;
#ifdef TVLED_P63_FAKE
    if(!obs::connect(nonce.hi,nonce.lo,true))return report("simulation_mapping");
#endif
    ow::OwnerSession authority;
    dev::TimingOnlyDevice device;obs::Result initial{};
    if(!device.read_obs(initial)||!nt::profile(initial.link,nt::Profile::original_hdr))return report("sony_hdr_preflight");
    ow::Bytes32 endpoint{};if(!digest_endpoint(initial.link,endpoint))return report("endpoint");
    ob::Session watch;
    if(!watch.start(roles,pin,nonce.hi,nonce.lo,generation,recovery_until))return report("observer_start");
    ow::Handle watch_handle(static_cast<HANDLE>(watch.duplicate_observer_handle()));
    auto obs_process=ow::RetainedProcess::adopt_verified(std::move(watch_handle),actor(watch.actor()),roles);
    if(!obs_process.live())return report("retained_observer");
    if(!authority.start(std::move(control),std::move(obs_process),endpoint,nonce,generation,entry_until,recovery_until,roles))
        return report("sentinel_or_owner_lock");
    ConsoleStop handler(authority);
    const auto&b=authority.binding();
    if(!(b.nonce==nonce)||b.generation!=generation||b.entry_until!=entry_until||b.recovery_until!=recovery_until||
       !(actor(b.observer)==watch.actor()))return report("binding_mismatch");
    ow::EvidenceJournal journal;const auto journal_path=(std::filesystem::path(image).parent_path()/
        (L"v8-p6-integrated-"+ow::hex_nonce(nonce)+L".journal")).wstring();
    if(!journal.create_new(journal_path,b))return report("durable_journal");
    uint64_t op=1,flushed{};
    if(!journal.append(ow::Kind::session,op,b.owner,b.start_ms,b.start_ms,&b,sizeof(b),entry_until,flushed))
        return report("binding_journal");
    nt::Pair base{};ob::CaptureMeta bm{};
    nt::Transaction tx(contract_binding(b));
    if(!authority.entry_ready()||!capture(watch,device,op,entry_until,base,bm,&initial.link)||
       !tx.begin(base,op,GetTickCount64())||
       !append_pair(journal,ow::Kind::baseline,op,base,bm,entry_until,flushed))
        return report("baseline_unproven");
    std::printf("P6 baseline owner=%llu observer=%llu sentinel=%llu controller=%llu native_full_pair=1 journal=1\n",
        (unsigned long long)b.owner.pid,(unsigned long long)b.observer.pid,
        (unsigned long long)b.sentinel.pid,(unsigned long long)b.controller.pid);std::fflush(stdout);

    if(real){
        std::puts("One Sony timing experiment: HDR off, SDR, public Try, Revert, original HDR. Ctrl+C stops entry. Driver hang or owner loss can require manual recovery. No picture guarantee.");
        std::fflush(stdout);
        const bool approved=t.manual==2?
            journal.consume_qa_once(image,t.qa_request,image_sha(image),pin,entry_until,flushed):
            journal.consume_console_once(entry_until,flushed);
        if(!approved||!authority.entry_ready()||cancelled())
            return report("one_shot_consent_missing_or_expired");
    }else if(!journal.consume_mock_once(ow::EvidenceJournal::consent_text(nonce),entry_until,flushed))
        return report("readonly_marker");
    auto stop=[&](){
        ow::StopWire wire{};
        // Do not turn an already expired lease into a synthetic user cancel.
        // The retained monitor owns the absolute deadline and its credential.
        if(GetTickCount64()<entry_until&&!authority.request_stop())return false;
        if(!authority.wait_stop(wire,recovery_until))return false;
#ifdef TVLED_P63_FAKE
        if(obs::fault==L"expiry"&&(wire.trigger!=ow::StopTrigger::lease_expired||wire.issued_ms<entry_until))return false;
        if(obs::fault==L"controller-death"&&wire.trigger!=ow::StopTrigger::control_dead)return false;
#endif
        // Persist authenticated STOP evidence before any recovery write.
        uint64_t f{};
        if(!journal.append(ow::Kind::stop,++op,b.sentinel,wire.issued_ms,wire.issued_ms,
                          &wire,sizeof(wire),recovery_until,f))return false;
        if(!tx.stop(actor(b.sentinel),true,GetTickCount64()))return false;
        return true;
    };
#ifndef TVLED_P63_FAKE
    if(!real){
        nt::Pair check{};ob::CaptureMeta cm{};
        if(!capture(watch,device,++op,entry_until,check,cm,&base.second.value)||
           !append_pair(journal,ow::Kind::observation,op,check,cm,entry_until,flushed)||!stop())
            return report("readonly_stop_or_full_snapshot");
        nt::Pair final{};ob::CaptureMeta fm{};
        if(!capture(watch,device,++op,recovery_until,final,fm,&base.second.value)||
           !append_pair(journal,ow::Kind::observation,op,final,fm,recovery_until,flushed)||
           !authority.acknowledge())return report("readonly_restore_snapshot");
        std::puts("P6 integrated GET-only actual four-process preflight PASS: durable full snapshots, exact baseline, STOP/ACK; setters=0 physical_authority=0");
        return 0;
    }
#endif
    static_assert(NVAPI_INVALID_DISPLAY_ID==-187&&NVAPI_NOT_SUPPORTED==-104&&NVAPI_INVALID_ARGUMENT==-5);
    using A=nt::Action;
    using P=nt::Phase;
    bool attempted=false,stopped=false;
    auto allowed=[&](bool recovery){
#ifdef TVLED_P63_FAKE
        if(real||!journal.consent_recorded()||journal.operator_consent_recorded())return false;
#else
        if(!real||!TVLED_P6_MANUAL_QUALIFIED||!journal.operator_consent_recorded())return false;
#endif
        return watch.live()&&WTSGetActiveConsoleSessionId()==b.owner.session&&
            (recovery?authority.recovery_ready():authority.entry_ready()&&!cancelled());
    };
    auto terminal=[&](const char*message,int rc){
        const auto now=GetTickCount64();
        if(!journal.append(ow::Kind::terminal,++op,b.owner,now,now,message,std::strlen(message),recovery_until,flushed))
            return report("terminal_log_failed; restore_uncertain",attempted);
        std::printf("P6 %s rc=%d physical_attempted=%d physical_picture_confirmed=false\n",message,rc,real&&attempted);
        return rc;
    };
    auto uncertain=[&](){
        if(!stopped&&authority.request_stop()){
            ow::StopWire wire{};
            if(authority.wait_stop(wire,recovery_until))
                journal.append(ow::Kind::stop,++op,b.sentinel,wire.issued_ms,wire.issued_ms,
                               &wire,sizeof(wire),recovery_until,flushed);
        }
        // A diagnostic GET never authorizes follow-up writes.
        nt::Pair check{};ob::CaptureMeta cm{};
        if(watch.live()&&capture(watch,device,++op,recovery_until,check,cm))
            append_pair(journal,ow::Kind::observation,op,check,cm,recovery_until,flushed);
        return terminal("restore_uncertain; manual_recovery; no_retry",3);
    };
    auto run=[&](A action)->bool{
        const bool recovery=action==A::revert_timing||action==A::restore_hdr;
        const uint64_t until=recovery?recovery_until:entry_until;
        if(!allowed(recovery)||(!recovery&&GetTickCount64()+1200>=entry_until))return false;
        nt::Pair pre{};ob::CaptureMeta meta{};
        if(!capture(watch,device,++op,until,pre,meta))return false;
        const auto observed=GetTickCount64(),id=op;
        // Prefix the complete canonical preimage with a stable action ID.
        meta.canonical_wire.insert(meta.canonical_wire.begin(),uint8_t(action));
        if(!append_pair(journal,ow::Kind::intent,id,pre,meta,until,flushed))return false;
        // Disk latency cannot extend proof freshness. Always re-read after flush,
        // matching both the persisted intent and the exact current owner GET.
        nt::Pair fresh{};ob::CaptureMeta proof{};
        if(!capture(watch,device,++op,until,fresh,proof,&pre.second.value)||
           !tx.issue(action,pre,id,observed,actor(ow::current_identity()),ow::current_identity()==b.owner,
                    WaitForSingleObject(authority.sentinel_handle(),0)==WAIT_TIMEOUT,flushed,GetTickCount64(),&fresh))return false;
        uint64_t dispatch{};
        auto commit=[&](){
#ifdef TVLED_P63_FAKE
            if((action==A::hdr_off&&obs::fault==L"stop-off")||
               (action==A::try_timing&&obs::fault==L"stop-try"))authority.request_stop();
#endif
            if(!allowed(recovery))return false;
            dispatch=GetTickCount64();
            return dispatch<until&&dispatch-fresh.second.value.end_ms<=250&&
                (recovery||authority.commit_entry(action==A::hdr_off?1:2));
        };
        auto result=device.dispatch(action,pre.second.value,commit);
        if(!result){
            const auto now=GetTickCount64();
            if(!recovery&&journal.append(ow::Kind::not_dispatched,id,b.owner,now,now,
                                         &action,sizeof(action),recovery_until,flushed))
                tx.cancel_reservation(id);
            return false;
        }
        attempted=true;
        const auto returned=GetTickCount64();
        struct Receipt {uint64_t dispatch,returned;unsigned action;int status;};
        Receipt receipt{dispatch,returned,unsigned(action),*result};
#ifdef TVLED_P63_FAKE
        if(action==A::try_timing&&obs::fault==L"lost")return false;
        if(action==A::try_timing&&obs::fault==L"controller-death"){
            ow::Handle crash(OpenEventW(EVENT_MODIFY_STATE,FALSE,(L"Local\\P63.Crash."+ow::hex_nonce(nonce)).c_str()));
            if(!crash.ok()||!SetEvent(crash.h)||WaitForSingleObject(controller_handle,1000)!=WAIT_OBJECT_0)return false;
        }
#endif
        const bool durable=journal.append(ow::Kind::receipt,id,b.owner,dispatch,returned,
            &receipt,sizeof(receipt),recovery_until,flushed);
        uint64_t proof_flushed{};
        if(!durable||!append_pair(journal,ow::Kind::dispatch_proof,fresh.first.op_id,fresh,proof,
                                  recovery_until,proof_flushed))return false;
        if(!tx.receipt(id,actor(ow::current_identity()),result,returned,flushed,durable,ow::current_identity()==b.owner))
            return false;
        nt::Pair post{};ob::CaptureMeta pm{};
        const auto settle_until=std::min<uint64_t>(recovery_until,returned+3500);
        if(!capture(watch,device,++op,settle_until,post,pm,nullptr,action,*result!=0))return false;
        const auto observed_at=GetTickCount64();
        if(!append_pair(journal,ow::Kind::observation,op,post,pm,recovery_until,flushed)||
           !tx.settle(post,op,observed_at))return false;
        if(action==A::hdr_off&&!device.prepare(post.second.value))return false;
        return true;
    };
    if(!run(A::hdr_off)){
        if(!attempted){
            if(stop())authority.acknowledge();
            return terminal("hdr_off_not_dispatched",64);
        }
        if(tx.phase()!=P::ordinary)return uncertain();
    }else if(!run(A::try_timing)&&tx.phase()!=P::ordinary)return uncertain();
    const bool tag=tx.phase()==P::tagged;
#ifdef TVLED_P63_FAKE
    if(obs::fault==L"observer-loss")watch.close();
    if(obs::fault==L"sentinel-loss"){
        TerminateProcess(authority.sentinel_handle(),93);
        WaitForSingleObject(authority.sentinel_handle(),500);
    }
    if(obs::fault==L"expiry"){
        while(GetTickCount64()<entry_until)Sleep(10);
    }
#endif
    if(!stop())return uncertain();
    stopped=true;
    if((tag||tx.phase()==P::untagged_trial)&&!run(A::revert_timing))return uncertain();
    if(!run(A::restore_hdr)||tx.phase()!=P::restored||!authority.acknowledge())return uncertain();
    return terminal(tag?"tag_observed; baseline_exact":"no_tag_or_cancel; baseline_exact",tag?0:2);
}
#ifdef TVLED_P63_FAKE
int test_qa_consent(){
    namespace q=tvled_v8::p6_qa_grant;
    ow::Nonce n{};if(!ow::random_nonce(n))return 1;const auto id=ow::hex_nonce(n);
    const auto dir=std::filesystem::path(own_image()).parent_path(),stem=dir/(L"p6-qa-fixture-"+id);
    ow::Binding b{};const auto a=ow::current_identity();b.owner=a;b.nonce=n;b.generation=b.start_ms=GetTickCount64();
    b.entry_until=b.start_ms+15000;b.recovery_until=b.entry_until+8000;b.endpoint.fill(1);
    b.controller={a.pid+3,1,a.session};b.observer={a.pid+1,1,a.session};b.sentinel={a.pid+2,1,a.session};
    const std::string i(64,'a'),r(64,'b'),p=q::prefix(id,i,r,q::machine(),a.session);
    uint64_t x{};const auto now=q::seconds();const auto payload=p+std::to_string(now)+"\n";
    unsigned count=0;bool ok=true;auto chk=[&](bool yes){++count;ok=ok&&yes;if(!yes)std::printf("failed grant case %u\n",count);};
    chk(!q::request(L"..\\x"));chk(!q::parse(p+std::to_string(now-60)+"\n",p,now,x));chk(!q::parse(p+std::to_string(now+1)+"\n",p,now,x));
    chk(!q::parse(payload+"x",p,now,x));chk(!q::parse(payload,"other scope",now,x));chk(q::parse(payload,p,now,x)&&x==now);
    std::string out;chk(!q::take(dir,id,i,r,b,out,true)); // absent / operator cancelled
    if(!q::persist_new(stem.wstring()+L".permit",payload))return 1;
    chk(!q::take(dir,id,std::string(64,'c'),r,b,out,true));chk(!q::take(dir,id,i,std::string(64,'c'),b,out,true));
    chk(q::take(dir,id,i,r,b,out,true)&&out.find("nonce=")!=out.npos);chk(!q::take(dir,id,i,r,b,out,true));
    DeleteFileW((stem.wstring()+L".permit").c_str());DeleteFileW((stem.wstring()+L".used").c_str());
    std::printf("offline QA grant tests count=%u result=%s setters=0\n",count,ok?"PASS":"FAIL");return ok?0:1;
}
#endif
int controller(bool real,const wchar_t* qa=nullptr){
    if(real&&!TVLED_P6_MANUAL_QUALIFIED)return report("physical_compile_gate_closed");
    if(!SetConsoleCtrlHandler(console_control,TRUE))return report("controller_handler");
    const auto image=own_image();if(image.empty())return report("self_image");
    HANDLE temp{},r{},w{};
    if(!DuplicateHandle(GetCurrentProcess(),GetCurrentProcess(),GetCurrentProcess(),&temp,
                        PROCESS_QUERY_LIMITED_INFORMATION|SYNCHRONIZE,FALSE,0))return report("controller_handle");
    ow::Handle self(temp);
    if(!CreatePipe(&r,&w,nullptr,0))return report("ticket_pipe");
    ow::Handle input(r),output(w);
    Ticket t{};t.controller=ow::current_identity();t.manual=real;
    if(qa){if(!real||!tvled_v8::p6_qa_grant::request(qa))return report("bad_qa_request");
        t.manual=2;std::wmemcpy(t.qa_request,qa,32);}
    if(!ow::random_nonce(t.nonce))return report("nonce");
    t.generation=GetTickCount64();t.entry=t.generation+entry_duration;t.recovery=t.entry+recovery_duration;
#ifdef TVLED_P63_FAKE
    std::printf("SIM fault=%ls nonce=%ls\n",obs::fault.c_str(),ow::hex_nonce(t.nonce).c_str());std::fflush(stdout);
#endif
    ow::LaunchedRole role;
    auto args=L"--p6-integrated-owner "+ow::handle_argument(temp)+L" "+ow::handle_argument(r);
#ifdef TVLED_P63_FAKE
    args+=L" "+obs::fault;
    ow::Handle crash;
    if(obs::fault==L"controller-death"){
        crash=ow::Handle(CreateEventW(nullptr,TRUE,FALSE,(L"Local\\P63.Crash."+ow::hex_nonce(t.nonce)).c_str()));
        if(!crash.ok()||GetLastError()==ERROR_ALREADY_EXISTS)return 64;
    }
#endif
    if(!ow::launch_suspended(image,args,{temp,r},role,real))return report("owner_launch");
    t.owner=role.actor;DWORD bytes{};
    if(cancelled()||!WriteFile(w,&t,sizeof(t),&bytes,nullptr)||bytes!=sizeof(t)||ResumeThread(role.thread.h)==DWORD(-1)){
        TerminateProcess(role.process.h,64);return report("suspended_owner_start");
    }
    input.reset();output.reset();
#ifdef TVLED_P63_FAKE
    if(crash.ok()&&WaitForSingleObject(crash.h,10000)==WAIT_OBJECT_0)ExitProcess(92);
#endif
    const auto now=GetTickCount64();
    if(now>=t.recovery||WaitForSingleObject(role.process.h,DWORD(t.recovery-now+1000))!=WAIT_OBJECT_0){
        report("owner_timeout; restore_uncertain; no_retry",real);return 3;
    }
    DWORD ec{};if(!GetExitCodeProcess(role.process.h,&ec))return report("owner_exit",real);
    std::printf("P6 controller exit=%lu physical_requested=%d physical_picture_confirmed=false nonce=%ls\n",
        ec,real?1:0,ow::hex_nonce(t.nonce).c_str());
    if(ec!=0&&ec!=2&&ec!=64)std::puts("restore_uncertain; manual_recovery; no_retry");
    return int(ec);
}
}
int wmain(int argc,wchar_t**argv){
#ifdef TVLED_P63_FAKE
    if(argc==2&&!std::wcscmp(argv[1],L"--qa-consent-selftest"))return test_qa_consent();
    if(argc==3&&!std::wcscmp(argv[1],L"--p63-sim")){
        obs::fault=argv[2];
        if(obs::fault.empty()||obs::fault.find_first_not_of(L"abcdefghijklmnopqrstuvwxyz-")!=std::wstring::npos)return 64;
        return controller(false);
    }
    if(argc==5)obs::fault=argv[4];
    constexpr int owner_args=5;
#else
    constexpr int owner_args=4;
    if(argc==2&&!std::wcscmp(argv[1],L"--p6-integrated-status")){
        std::printf("P6 timing-only physical_compile_gate=%d original_HDR_required=1 no_mode7=1\n",TVLED_P6_MANUAL_QUALIFIED);
        return 0;
    }
    if(argc==2&&!std::wcscmp(argv[1],L"--p6-integrated-readonly"))return controller(false);
    if(argc==2&&!std::wcscmp(argv[1],L"--p6-integrated-manual"))return controller(true);
    if(argc==3&&!std::wcscmp(argv[1],L"--p6-integrated-qa-once"))return controller(true,argv[2]);
#endif
    if(argc==owner_args&&!std::wcscmp(argv[1],L"--p6-integrated-owner")){
        auto parse=[](const wchar_t*s)->HANDLE{
            wchar_t*end{};auto n=std::wcstoull(s,&end,10);
            return n&&end!=s&&!*end?reinterpret_cast<HANDLE>(uintptr_t(n)):nullptr;
        };
        return owner(parse(argv[2]),parse(argv[3]));
    }
    return report("unrecognized_entry; no_display_write");
}
