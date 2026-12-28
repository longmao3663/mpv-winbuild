// SPDX-License-Identifier: GPL-2.0-or-later
// REAL Win32 process/identity/IPC/ownership QA, SIMULATED device only.
// This file has no display API, no GPU/driver bindings, and no path to physical authority.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <bcrypt.h>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <string>
#include <vector>
#include <algorithm>
#include <array>
#include <cstddef>

namespace qa {
constexpr uint32_t magic=0x56384952, version=1;
enum Role { controller=0, owner=1, observer=2, sentinel=3 };
enum Scenario { normal, committed_death, intent_death, no_receipt_death,
    observer_loss, sentinel_bad_nonce, mutex_conflict, bad_birth,
    expiry, changed_topology, early_request, stale_observer };
enum Exit : DWORD { good=0, bad_identity=10, not_ready=11, no_lock=12,
    bad_journal=13, observer_unavailable=14, unsafe_snapshot=15,
    owner_still_alive=16, failed_restore=17, setup_failed=18,
    timeout=19, forced_death=71 };
struct Handle {
    HANDLE h{};
    Handle()=default; explicit Handle(HANDLE p):h(p){}
    ~Handle(){reset();}
    Handle(Handle&& x) noexcept:h(x.h){x.h=nullptr;}
    Handle& operator=(Handle&& x) noexcept {if(this!=&x){reset();h=x.h;x.h=nullptr;}return *this;}
    Handle(const Handle&)=delete;Handle& operator=(const Handle&)=delete;
    bool ok()const{return h&&h!=INVALID_HANDLE_VALUE;}
    void reset(){if(ok())CloseHandle(h);h=nullptr;}
};
struct Identity {uint64_t pid{},birth{},session{};};
bool equal(const Identity&a,const Identity&b){return a.pid==b.pid&&a.birth==b.birth&&a.session==b.session;}
Identity identity(HANDLE p){
    FILETIME birth{},exit{},ker{},user{}; DWORD sess{},pid=GetProcessId(p);
    if(!pid||!GetProcessTimes(p,&birth,&exit,&ker,&user)||!ProcessIdToSessionId(pid,&sess))return {};
    return {pid,(uint64_t(birth.dwHighDateTime)<<32)|birth.dwLowDateTime,sess};
}
bool valid(const Identity&i){return i.pid&&i.birth;}
bool image_is_self(HANDLE p) {
    wchar_t image[32768]{},self[32768]{};
    DWORD n=32768,m=GetModuleFileNameW(nullptr,self,32768);
    return m&&m<32768&&QueryFullProcessImageNameW(p,0,image,&n)&&_wcsicmp(image,self)==0;
}
bool matches(HANDLE p,const Identity& id) {
    return p&&valid(id)&&equal(identity(p),id)&&image_is_self(p);
}
bool alive(HANDLE p){return p&&WaitForSingleObject(p,0)==WAIT_TIMEOUT;}
bool exited(HANDLE p){return p&&WaitForSingleObject(p,0)==WAIT_OBJECT_0;}
// At launch the live handle was authenticated against image and session.
// After death, PID-based session/image queries can lose their backing process.
// Use the SAME retained process-object handle and its immutable birth token.
bool dead_matches(HANDLE p,const Identity& id) {
    FILETIME birth{},exit{},kernel{},user{};
    return exited(p)&&GetProcessId(p)==id.pid&&
        GetProcessTimes(p,&birth,&exit,&kernel,&user)&&
        ((uint64_t(birth.dwHighDateTime)<<32)|birth.dwLowDateTime)==id.birth;
}
bool terminate_owned(HANDLE p,const Identity&id,DWORD reason=forced_death) {
    if(exited(p))return dead_matches(p,id);
    if(!matches(p,id))return false;
    if(!alive(p)||!TerminateProcess(p,reason))return false;
    return WaitForSingleObject(p,2000)==WAIT_OBJECT_0;
}
struct Nonce {uint64_t a{},b{};};
bool same(Nonce a,Nonce b){return a.a==b.a&&a.b==b.b;}
std::wstring hex_nonce(Nonce n) {
    wchar_t s[33]{}; std::swprintf(s,33,L"%016llx%016llx",
        static_cast<unsigned long long>(n.a),static_cast<unsigned long long>(n.b));return s;
}
Nonce create_nonce() {
    Nonce n{}; if(BCryptGenRandom(nullptr,reinterpret_cast<PUCHAR>(&n),sizeof(n),
        BCRYPT_USE_SYSTEM_PREFERRED_RNG)<0)return {};
    return n;
}
struct Snapshot {Nonce nonce{}; Identity witness{};uint64_t sequence{},endpoint{},state{};};
struct Shared {
    uint32_t tag{},rev{}; Nonce nonce{}; uint64_t generation{},deadline{};
    Identity ids[4]{};uint32_t scenario{};
    volatile LONG ready_mask{},request_seq{},snapshot_seq{},topology{},device{},apply_count{},
        restore_count{},commit_ack{},recover_ack{};
    Snapshot snap{};
};
// Record is append-only in a separate file, not a volatile Boolean receipt.
// The mock commit_ack is set only after the durable record write returns.
struct Record {
    uint32_t tag{},rev{},action{},kind{};
    Nonce nonce{};uint64_t generation{};Identity actor{};
    uint64_t endpoint{},state{},count{},time{},checksum{};
};
static_assert(sizeof(Record)==104);
uint64_t checksum(Record r) {
    r.checksum=0;const auto* p=reinterpret_cast<const unsigned char*>(&r);
    uint64_t h=14695981039346656037ull;
    for(size_t i=0;i<sizeof(r);++i)h=(h^p[i])*1099511628211ull;
    return h;
}
Record record(const Shared&s,Role role,uint32_t action,uint32_t kind,uint64_t state,uint64_t count) {
    Record r{};r.tag=magic;r.rev=version;r.action=action;r.kind=kind;r.nonce=s.nonce;
    r.generation=s.generation;r.actor=s.ids[role];r.endpoint=uint64_t(s.topology);
    r.state=state;r.count=count;r.time=GetTickCount64();r.checksum=checksum(r);return r;
}
bool append(HANDLE f,const Record&r) {
    LARGE_INTEGER z{};DWORD n{};
    return SetFilePointerEx(f,z,nullptr,FILE_END)&&
        WriteFile(f,&r,sizeof(r),&n,nullptr)&&n==sizeof(r)&&FlushFileBuffers(f);
}
bool records(HANDLE f,std::vector<Record>&out) {
    LARGE_INTEGER size{},z{};DWORD n{};
    if(!GetFileSizeEx(f,&size)||size.QuadPart<0||size.QuadPart>4*sizeof(Record)||
        size.QuadPart%sizeof(Record)||!SetFilePointerEx(f,z,nullptr,FILE_BEGIN))return false;
    out.resize(static_cast<size_t>(size.QuadPart)/sizeof(Record));
    if(out.empty())return true;
    DWORD bytes=static_cast<DWORD>(size.QuadPart);
    return ReadFile(f,out.data(),bytes,&n,nullptr)&&n==bytes;
}
bool record_is(const Record&r,const Shared&s,Role role,uint32_t action,uint32_t kind,
               uint64_t state,uint64_t count) {
    return r.tag==magic&&r.rev==version&&same(r.nonce,s.nonce)&&
        r.generation==s.generation&&equal(r.actor,s.ids[role])&&r.action==action&&r.kind==kind&&
        r.endpoint==0x314&&r.state==state&&r.count==count&&r.time&&r.checksum==checksum(r);
}
bool committed(HANDLE f,const Shared&s) {
    std::vector<Record> j;
    return s.commit_ack==1&&records(f,j)&&j.size()==2&&
        record_is(j[0],s,owner,1,1,0,0)&&record_is(j[1],s,owner,1,2,1,1)&&
        j[0].time<=j[1].time;
}
struct Mapping {
    Shared* p{};
    explicit Mapping(HANDLE h):p(static_cast<Shared*>(MapViewOfFile(h,FILE_MAP_ALL_ACCESS,0,0,sizeof(Shared)))){}
    ~Mapping(){if(p)UnmapViewOfFile(p);}
};
struct OwnedMutex {
    HANDLE h{}; DWORD wait=WAIT_FAILED;
    OwnedMutex(HANDLE m,DWORD ms):h(m),wait(WaitForSingleObject(m,ms)){}
    ~OwnedMutex(){if(acquired())ReleaseMutex(h);}
    bool acquired()const{return wait==WAIT_OBJECT_0||wait==WAIT_ABANDONED;}
};
bool base_valid(const Shared&s,const std::wstring& nonce,Role role,HANDLE cp) {
    if(s.tag!=magic||s.rev!=version||hex_nonce(s.nonce)!=nonce||!s.generation||s.scenario>stale_observer||
        !matches(cp,s.ids[controller])||!alive(cp)||!equal(identity(GetCurrentProcess()),s.ids[role]))return false;
    for(unsigned i=0;i<4;++i) {
        if(!valid(s.ids[i])||s.ids[i].session!=s.ids[controller].session)return false;
        for(unsigned j=0;j<i;++j)if(s.ids[i].pid==s.ids[j].pid)return false;
    }
    return true;
}
HANDLE harg(const wchar_t* t) {
    wchar_t* end=nullptr;const auto v=std::wcstoull(t,&end,10);
    if(!v||!end||*end||v>UINTPTR_MAX)return nullptr;
    return reinterpret_cast<HANDLE>(static_cast<uintptr_t>(v));
}
DWORD run_owner(Shared&s,HANDLE file,HANDLE mutex,HANDLE start,HANDLE stage,HANDLE hold) {
    if(WaitForSingleObject(start,4000)!=WAIT_OBJECT_0)return timeout;
    if((s.ready_mask&((1<<observer)|(1<<sentinel)))!=((1<<observer)|(1<<sentinel)))return not_ready;
    OwnedMutex lock(mutex,450);
    if(lock.wait!=WAIT_OBJECT_0)return no_lock;
    if(GetTickCount64()>=s.deadline||s.topology!=0x314||s.device||s.commit_ack)return not_ready;
    std::vector<Record> old;if(!records(file,old)||!old.empty())return bad_journal;
    if(!append(file,record(s,owner,1,1,0,0)))return bad_journal;
    if(s.scenario==intent_death) {SetEvent(stage);WaitForSingleObject(hold,8000);return timeout;}
    if(GetTickCount64()>=s.deadline)return timeout;
    // Mock only. No native driver or display API is linked or called.
    InterlockedExchange(&s.device,1);InterlockedIncrement(&s.apply_count);
    if(s.scenario==no_receipt_death){SetEvent(stage);WaitForSingleObject(hold,8000);return timeout;}
    if(!append(file,record(s,owner,1,2,1,1)))return bad_journal;
    InterlockedExchange(&s.commit_ack,1);
    if(!SetEvent(stage))return setup_failed;
    return WaitForSingleObject(hold,8000)==WAIT_OBJECT_0?good:timeout;
}
DWORD run_observer(Shared&s,HANDLE request,HANDLE done,HANDLE stop) {
    InterlockedOr(&s.ready_mask,1<<observer);
    HANDLE waits[]{request,stop};
    for(;;) {
        DWORD rc=WaitForMultipleObjects(2,waits,FALSE,8000);
        if(rc==WAIT_OBJECT_0+1)return good;
        if(rc!=WAIT_OBJECT_0)return timeout;
        LONG seq=s.request_seq;
        Snapshot shot{s.nonce,s.ids[observer],static_cast<uint64_t>(seq),
            static_cast<uint64_t>(s.topology),static_cast<uint64_t>(s.device)};
        if(s.scenario==stale_observer)shot.sequence=0;
        s.snap=shot;MemoryBarrier();InterlockedExchange(&s.snapshot_seq,seq);
        if(!SetEvent(done))return setup_failed;
    }
}
bool independent_snapshot(Shared& s,HANDLE ob,HANDLE req,HANDLE done,uint64_t state,uint64_t until) {
    const auto now=GetTickCount64();
    if(now>=until)return false;
    if(!matches(ob,s.ids[observer])||!alive(ob))return false;
    const LONG seq=InterlockedIncrement(&s.request_seq);
    if(!SetEvent(req))return false;
    HANDLE waits[]{done,ob};
    if(WaitForMultipleObjects(2,waits,FALSE,static_cast<DWORD>(std::min<uint64_t>(700,until-now)))!=WAIT_OBJECT_0||!alive(ob)||GetTickCount64()>=until)return false;
    MemoryBarrier();const auto shot=s.snap;
    return s.snapshot_seq==seq&&shot.sequence==static_cast<uint64_t>(seq)&&same(shot.nonce,s.nonce)&&
        equal(shot.witness,s.ids[observer])&&shot.endpoint==0x314&&shot.state==state;
}
// Recovery authorization is deliberately backend=mock, never a physical grant.
// All predicates are established independently of owner controls.
struct RecoveryGate {
    bool owner_exited{},lock_owned{},journal_committed{},independent_observer{};
    bool mock_allowed()const {
        return owner_exited&&lock_owned&&journal_committed&&independent_observer;
    }
    static constexpr bool physical_output_enabled=false;
};
DWORD run_sentinel(Shared&s,HANDLE file,HANDLE mutex,HANDLE ob,HANDLE own,
                  HANDLE req,HANDLE done,HANDLE recover,HANDLE control) {
    if(!matches(own,s.ids[owner])||!matches(ob,s.ids[observer])||!alive(ob))return bad_identity;
    InterlockedOr(&s.ready_mask,1<<sentinel);
    const auto now=GetTickCount64();
    if(now>=s.deadline)return timeout;
    // Owner death is independently observable: the controller does not
    // need to send a message, and timeout does not require it to be alive.
    HANDLE waits[]{own,recover,control};
    DWORD trigger=WaitForMultipleObjects(3,waits,FALSE,static_cast<DWORD>(s.deadline-now));
    if(trigger!=WAIT_OBJECT_0&&trigger!=WAIT_OBJECT_0+1&&trigger!=WAIT_OBJECT_0+2&&trigger!=WAIT_TIMEOUT)
        return setup_failed;
    const auto recovery_until=GetTickCount64()+4000;
    if(alive(own)) {
        if(trigger!=WAIT_OBJECT_0+2&&(trigger!=WAIT_TIMEOUT||GetTickCount64()<s.deadline))
            return owner_still_alive;
        // Only our authenticated mock child. No foreign application can be
        // terminated by this path; its exact process handle is retained.
        if(!terminate_owned(own,s.ids[owner]))return owner_still_alive;
    }
    RecoveryGate gate{};
    gate.owner_exited=dead_matches(own,s.ids[owner]);
    if(!gate.owner_exited||GetTickCount64()>=recovery_until)return owner_still_alive;
    OwnedMutex lock(mutex,450);gate.lock_owned=lock.acquired();
    if(!gate.lock_owned)return no_lock;
    gate.journal_committed=committed(file,s);
    if(!gate.journal_committed)return bad_journal;
    if(!alive(ob))return observer_unavailable;
    gate.independent_observer=independent_snapshot(s,ob,req,done,1,recovery_until)&&
        independent_snapshot(s,ob,req,done,1,recovery_until);
    if(!gate.mock_allowed())return unsafe_snapshot;
    if(s.device!=1||s.topology!=0x314||s.recover_ack||GetTickCount64()>=recovery_until)return unsafe_snapshot;
    if(!append(file,record(s,sentinel,2,1,1,0))||GetTickCount64()>=recovery_until)return failed_restore;
    // Only a pair of matching independent observations + exact committed
    // journal + dead owner + kernel mutex can arrive here.
    InterlockedExchange(&s.device,0);InterlockedIncrement(&s.restore_count);
    if(!append(file,record(s,sentinel,2,2,0,1)))return failed_restore;
    if(!independent_snapshot(s,ob,req,done,0,recovery_until)||!independent_snapshot(s,ob,req,done,0,recovery_until))
        return failed_restore;
    InterlockedExchange(&s.recover_ack,1);return good;
}
DWORD child(int argc,wchar_t** argv) {
    if(argc<6)return bad_identity;
    Role role=std::wcscmp(argv[2],L"owner")==0?owner:
        std::wcscmp(argv[2],L"observer")==0?observer:std::wcscmp(argv[2],L"sentinel")==0?sentinel:controller;
    if(role==controller)return bad_identity;
    Mapping view(harg(argv[4]));if(!view.p)return bad_identity;
    auto& s=*view.p;if(!base_valid(s,argv[3],role,harg(argv[5])))return bad_identity;
    if(role==owner&&argc==11)return run_owner(s,harg(argv[6]),harg(argv[7]),harg(argv[8]),harg(argv[9]),harg(argv[10]));
    if(role==observer&&argc==9)return run_observer(s,harg(argv[6]),harg(argv[7]),harg(argv[8]));
    if(role==sentinel&&argc==13)return run_sentinel(s,harg(argv[6]),harg(argv[7]),harg(argv[8]),
        harg(argv[9]),harg(argv[10]),harg(argv[11]),harg(argv[12]),harg(argv[5]));
    return bad_identity;
}
struct Process {Handle process,thread;Identity id{};};
bool launch(Process&out,const wchar_t* role,Nonce nonce,std::vector<HANDLE> handles) {
    wchar_t self[32768]{};DWORD len=GetModuleFileNameW(nullptr,self,32768);
    if(!len||len>=32768)return false;
    for(HANDLE h:handles)if(!h||h==INVALID_HANDLE_VALUE||!SetHandleInformation(h,HANDLE_FLAG_INHERIT,HANDLE_FLAG_INHERIT))return false;
    std::wstring command=L"\""+std::wstring(self)+L"\" --child "+role+L" "+hex_nonce(nonce);
    for(HANDLE h:handles)command+=L" "+std::to_wstring(reinterpret_cast<uintptr_t>(h));
    SIZE_T size{}; InitializeProcThreadAttributeList(nullptr,1,0,&size);
    if(!size)return false;
    std::vector<unsigned char> storage(size);
    auto* list=reinterpret_cast<PPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
    if(!InitializeProcThreadAttributeList(list,1,0,&size))return false;
    bool ok=UpdateProcThreadAttribute(list,0,PROC_THREAD_ATTRIBUTE_HANDLE_LIST,handles.data(),
        handles.size()*sizeof(HANDLE),nullptr,nullptr)!=FALSE;
    STARTUPINFOEXW startup{};startup.StartupInfo.cb=sizeof(startup);startup.lpAttributeList=list;
    PROCESS_INFORMATION p{};std::vector<wchar_t> mutable_cmd(command.begin(),command.end());mutable_cmd.push_back(0);
    if(ok)ok=CreateProcessW(self,mutable_cmd.data(),nullptr,nullptr,TRUE,
        CREATE_SUSPENDED|EXTENDED_STARTUPINFO_PRESENT|CREATE_NO_WINDOW,nullptr,nullptr,&startup.StartupInfo,&p)!=FALSE;
    DeleteProcThreadAttributeList(list);
    for(HANDLE h:handles)SetHandleInformation(h,HANDLE_FLAG_INHERIT,0);
    if(!ok)return false;
    out.process=Handle(p.hProcess);out.thread=Handle(p.hThread);out.id=identity(p.hProcess);
    return valid(out.id);
}
Handle event(bool manual=false){return Handle(CreateEventW(nullptr,manual?TRUE:FALSE,FALSE,nullptr));}
bool resume(Process&p){return ResumeThread(p.thread.h)!=DWORD(-1);}
DWORD exitcode(Process&p){
    DWORD code=STILL_ACTIVE;
    if(!exited(p.process.h)||!GetExitCodeProcess(p.process.h,&code))return STILL_ACTIVE;
    return code;
}
bool wait_ready(Shared&s,LONG bits,DWORD ms){
    const uint64_t end=GetTickCount64()+ms;
    do{if((s.ready_mask&bits)==bits)return true;Sleep(5);}while(GetTickCount64()<end);
    return false;
}
struct Fixture {
    Handle file,map,mutex,cp,start,stage,hold,req,done,stop,recover,owner_job;
    Process own,ob,sen;std::wstring file_path;
    ~Fixture() {
        for(Process* p:{&own,&ob,&sen})
            if(p->process.ok()&&alive(p->process.h))terminate_owned(p->process.h,p->id);
    }
};
struct Case {const wchar_t*name;Scenario scenario;DWORD sentinel_exit;LONG applied,restored,final_state;size_t journal_size;};
const std::array<Case,12> cases{{
    {L"normal",normal,good,1,1,0,4},
    {L"owner-committed-death",committed_death,good,1,1,0,4},
    {L"owner-intent-death",intent_death,bad_journal,0,0,0,1},
    {L"owner-no-receipt-death",no_receipt_death,bad_journal,1,0,1,1},
    {L"observer-loss",observer_loss,observer_unavailable,1,0,1,2},
    {L"sentinel-bad-nonce",sentinel_bad_nonce,bad_identity,0,0,0,0},
    {L"mutex-conflict",mutex_conflict,no_lock,0,0,0,0},
    {L"bad-process-birth",bad_birth,bad_identity,0,0,0,0},
    {L"lease-expiry",expiry,good,1,1,0,4},
    {L"external-topology-drift",changed_topology,unsafe_snapshot,1,0,1,2},
    {L"owner-still-alive",early_request,owner_still_alive,1,0,1,2},
    {L"observer-stale-sequence",stale_observer,unsafe_snapshot,1,0,1,2}
}};
bool testcase(const std::wstring& out,const Case& c) {
    Fixture f;
    const auto nonce=create_nonce();if(!nonce.a&&!nonce.b)return false;
    f.file_path=out+L"\\v8-independent-"+hex_nonce(nonce)+L"-"+c.name+L".journal.bin";
    f.file=Handle(CreateFileW(f.file_path.c_str(),GENERIC_READ|GENERIC_WRITE,FILE_SHARE_READ,nullptr,CREATE_NEW,
        FILE_ATTRIBUTE_NORMAL|FILE_FLAG_WRITE_THROUGH,nullptr));
    f.map=Handle(CreateFileMappingW(INVALID_HANDLE_VALUE,nullptr,PAGE_READWRITE,0,sizeof(Shared),nullptr));
    f.mutex=Handle(CreateMutexW(nullptr,FALSE,nullptr));
    f.cp=Handle(OpenProcess(SYNCHRONIZE|PROCESS_QUERY_LIMITED_INFORMATION,FALSE,GetCurrentProcessId()));
    f.start=event();f.stage=event();f.hold=event();f.req=event();f.done=event();f.stop=event();f.recover=event();
    f.owner_job=Handle(CreateJobObjectW(nullptr,nullptr));
    if(!f.file.ok()||!f.map.ok()||!f.mutex.ok()||!f.cp.ok()||!f.start.ok()||!f.stage.ok()||!f.hold.ok()||
        !f.req.ok()||!f.done.ok()||!f.stop.ok()||!f.recover.ok()||!f.owner_job.ok())return false;
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags=JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE|JOB_OBJECT_LIMIT_ACTIVE_PROCESS;
    limits.BasicLimitInformation.ActiveProcessLimit=1;
    if(!SetInformationJobObject(f.owner_job.h,JobObjectExtendedLimitInformation,&limits,sizeof(limits)))return false;
    Mapping view(f.map.h);if(!view.p)return false;
    auto&s=*view.p;std::memset(&s,0,sizeof(s));s.tag=magic;s.rev=version;s.nonce=nonce;s.generation=1;s.scenario=c.scenario;
    s.topology=0x314;s.ids[controller]=identity(f.cp.h);
    if(!launch(f.own,L"owner",nonce,{f.map.h,f.cp.h,f.file.h,f.mutex.h,f.start.h,f.stage.h,f.hold.h})||
        !AssignProcessToJobObject(f.owner_job.h,f.own.process.h)||
        !launch(f.ob,L"observer",nonce,{f.map.h,f.cp.h,f.req.h,f.done.h,f.stop.h}))return false;
    Nonce sentinel_nonce=nonce;if(c.scenario==sentinel_bad_nonce)sentinel_nonce.b^=1;
    if(!launch(f.sen,L"sentinel",sentinel_nonce,{f.map.h,f.cp.h,f.file.h,f.mutex.h,
        f.ob.process.h,f.own.process.h,f.req.h,f.done.h,f.recover.h}))return false;
    s.ids[owner]=f.own.id;s.ids[observer]=f.ob.id;s.ids[sentinel]=f.sen.id;
    if(c.scenario==bad_birth)++s.ids[owner].birth;
    s.deadline=GetTickCount64()+(c.scenario==expiry?3000:6500);
    MemoryBarrier();
    const bool conflict=c.scenario==mutex_conflict;
    if(conflict&&WaitForSingleObject(f.mutex.h,0)!=WAIT_OBJECT_0)return false;
    bool lock_held=conflict;
    auto unlock=[&](){if(lock_held){ReleaseMutex(f.mutex.h);lock_held=false;}};
    if(!resume(f.ob)||!resume(f.sen)||!resume(f.own)){unlock();return false;}
    const bool prebad=c.scenario==sentinel_bad_nonce||c.scenario==bad_birth;
    LONG bits=(1<<observer)|(prebad?0:1<<sentinel);
    if(!wait_ready(s,bits,1800)){unlock();return false;}
    if(prebad&&WaitForSingleObject(f.sen.process.h,1500)!=WAIT_OBJECT_0){unlock();return false;}
    if(!SetEvent(f.start.h)){unlock();return false;}
    if(prebad||conflict) {
        if(WaitForSingleObject(f.own.process.h,1800)!=WAIT_OBJECT_0){unlock();return false;}
    }else if(WaitForSingleObject(f.stage.h,1800)!=WAIT_OBJECT_0){unlock();return false;}
    bool forced=c.scenario==committed_death||c.scenario==intent_death||c.scenario==no_receipt_death;
    if(forced&&!terminate_owned(f.own.process.h,f.own.id)){unlock();return false;}
    if(c.scenario==observer_loss&&!terminate_owned(f.ob.process.h,f.ob.id)){unlock();return false;}
    if(c.scenario==changed_topology)InterlockedExchange(&s.topology,0x315);
    if(!prebad&&!conflict&&!forced&&c.scenario!=expiry&&c.scenario!=early_request) {
        if(!SetEvent(f.hold.h)||WaitForSingleObject(f.own.process.h,1500)!=WAIT_OBJECT_0){unlock();return false;}
    }
    // Only early_request injects a manual premature signal. Every actual
    // owner death (including normal exit) and expiry is handled autonomously.
    if(c.scenario==early_request&&!SetEvent(f.recover.h)){unlock();return false;}
    if(WaitForSingleObject(f.sen.process.h,8000)!=WAIT_OBJECT_0){unlock();return false;}
    unlock();
    if(c.scenario==early_request&&!terminate_owned(f.own.process.h,f.own.id))return false;
    if(WaitForSingleObject(f.own.process.h,1200)!=WAIT_OBJECT_0)return false;
    if(alive(f.ob.process.h)&&(!SetEvent(f.stop.h)||WaitForSingleObject(f.ob.process.h,1200)!=WAIT_OBJECT_0))return false;
    std::vector<Record> log;const bool journal_ok=records(f.file.h,log);
    const auto oc=exitcode(f.own),bc=exitcode(f.ob),sc=exitcode(f.sen);
    bool ok=journal_ok&&log.size()==c.journal_size&&sc==c.sentinel_exit&&
        s.apply_count==c.applied&&s.restore_count==c.restored&&s.device==c.final_state&&s.recover_ack==c.restored;
    if(forced||c.scenario==expiry||c.scenario==early_request)ok=ok&&oc==forced_death;
    else if(prebad)ok=ok&&(oc==bad_identity||oc==not_ready);
    else if(conflict)ok=ok&&oc==no_lock;
    else ok=ok&&oc==good;
    ok=ok&&(c.scenario==observer_loss?bc==forced_death:bc==good);
    if(c.restored)ok=ok&&log.size()==4&&record_is(log[2],s,sentinel,2,1,1,0)&&record_is(log[3],s,sentinel,2,2,0,1);
    std::wprintf(L"%ls %ls backend=mock physical_authority=0 controller=%llu owner=%llu observer=%llu sentinel=%llu "
        L"owner_rc=%lu observer_rc=%lu sentinel_rc=%lu journal=%zu apply=%ld restore=%ld state=%ld ack=%ld "
        L"journal_file=%ls\n",c.name,ok?L"PASS":L"FAIL",
        static_cast<unsigned long long>(s.ids[controller].pid),static_cast<unsigned long long>(f.own.id.pid),
        static_cast<unsigned long long>(f.ob.id.pid),static_cast<unsigned long long>(f.sen.id.pid),
        static_cast<unsigned long>(oc),static_cast<unsigned long>(bc),static_cast<unsigned long>(sc),
        log.size(),s.apply_count,s.restore_count,s.device,s.recover_ack,f.file_path.c_str());std::fflush(stdout);
    return ok;
}
} // namespace qa

int wmain(int argc,wchar_t** argv) {
    if(argc>=2&&std::wcscmp(argv[1],L"--child")==0)return int(qa::child(argc,argv));
    if(argc!=3||std::wcscmp(argv[1],L"--selftest-mock-processes")!=0)return 64;
    // Existing output directory only; no external executables are launched.
    if(GetFileAttributesW(argv[2])==INVALID_FILE_ATTRIBUTES||
        !(GetFileAttributesW(argv[2])&FILE_ATTRIBUTE_DIRECTORY))return 64;
    unsigned passed=0;
    for(const auto& c:qa::cases) {if(!qa::testcase(argv[2],c))return 1;++passed;}
    std::printf("independent_os_process_cases=%u physical_setter_calls=0 physical_authority=0\n",passed);
    return 0;
}
