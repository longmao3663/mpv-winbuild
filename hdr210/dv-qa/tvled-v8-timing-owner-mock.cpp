// SPDX-License-Identifier: GPL-2.0-or-later
// Independent OS same-owner timing trial/revert rehearsal. Mock integer only.
#define wmain v8_legacy_independent_recovery_main
#include "tvled-v8-independent-recovery.cpp"
#undef wmain
namespace timing_qa {
using namespace qa;
constexpr DWORD owner_died_unreverted=20;
enum Op : LONG { ordinary_before=1, tagged_after=2, tagged_before_revert=3, ordinary_after=4 };
struct TimedSnapshot {Snapshot value{};LONG op{};uint64_t begin{},end{};};
struct TimingShared {
    Shared common{};
    uint64_t recovery_until{};
    volatile LONG request_op{},stop_published{},trigger{};
    Identity stop_issuer{};Nonce stop_nonce{};
    uint64_t stop_time{},trial_intent_flushed{},trial_receipt_flushed{},revert_intent_flushed{},revert_receipt_flushed{};
    TimedSnapshot observed{};
};
struct View {
    TimingShared* p{};
    explicit View(HANDLE h):p(static_cast<TimingShared*>(MapViewOfFile(h,FILE_MAP_ALL_ACCESS,0,0,sizeof(TimingShared)))){}
    ~View(){if(p)UnmapViewOfFile(p);}
};
bool before(uint64_t until){return GetTickCount64()<until;}
DWORD remaining(uint64_t until,DWORD cap) {
    auto now=GetTickCount64();return until>now?static_cast<DWORD>(std::min<uint64_t>(until-now,cap)):0;
}
bool wait_event(HANDLE h,uint64_t until) {return before(until)&&WaitForSingleObject(h,remaining(until,MAXDWORD-1))==WAIT_OBJECT_0&&before(until);}
Handle verified_live(const Identity&id) {
    Handle h(OpenProcess(SYNCHRONIZE|PROCESS_QUERY_LIMITED_INFORMATION,FALSE,static_cast<DWORD>(id.pid)));
    return h.ok()&&matches(h.h,id)&&alive(h.h)?std::move(h):Handle{};
}
DWORD observe(TimingShared& t,HANDLE request,HANDLE done,HANDLE stop) {
    auto&s=t.common;InterlockedOr(&s.ready_mask,1<<observer);HANDLE waits[]{request,stop};
    for(;;){
        const DWORD rc=WaitForMultipleObjects(2,waits,FALSE,remaining(t.recovery_until+2000,15000));
        if(rc==WAIT_OBJECT_0+1)return good;
        if(rc!=WAIT_OBJECT_0)return timeout;
        TimedSnapshot shot{};shot.begin=GetTickCount64();
        LONG seq=s.request_seq;shot.op=t.request_op;
        shot.value={s.nonce,s.ids[observer],static_cast<uint64_t>(seq),
                    static_cast<uint64_t>(s.topology),static_cast<uint64_t>(s.device)};
        shot.end=GetTickCount64();t.observed=shot;MemoryBarrier();InterlockedExchange(&s.snapshot_seq,seq);
        if(!SetEvent(done))return setup_failed;
    }
}
bool sample(TimingShared&t,HANDLE ob,HANDLE req,HANDLE done,Op op,uint64_t state,uint64_t until,
            TimedSnapshot& result) {
    auto&s=t.common;
    if(!before(until)||!alive(ob))return false;
    const auto requested=GetTickCount64();
    InterlockedExchange(&t.request_op,op);
    const LONG seq=InterlockedIncrement(&s.request_seq);
    if(!SetEvent(req))return false;
    HANDLE waits[]{done,ob};
    if(WaitForMultipleObjects(2,waits,FALSE,remaining(until,700))!=WAIT_OBJECT_0||!alive(ob)||!before(until))return false;
    MemoryBarrier();result=t.observed;const auto now=GetTickCount64();
    return s.snapshot_seq==seq&&result.op==op&&result.value.sequence==static_cast<uint64_t>(seq)&&
        same(result.value.nonce,s.nonce)&&equal(result.value.witness,s.ids[observer])&&
        result.value.endpoint==0x314&&result.value.state==state&&result.begin>=requested&&
        result.end>=result.begin&&result.end<=now&&now-result.end<=250;
}
bool pair(TimingShared&t,HANDLE ob,HANDLE req,HANDLE done,Op op,uint64_t state,uint64_t until) {
    TimedSnapshot a{},b{};
    if(!sample(t,ob,req,done,op,state,until,a)||remaining(until,150)<150)return false;
    Sleep(110);
    return sample(t,ob,req,done,op,state,until,b)&&b.begin>=a.end&&b.begin-a.end>=100&&
        b.value.sequence==a.value.sequence+1;
}
bool flush_record(HANDLE f,const Record&r,uint64_t until,uint64_t& tick) {
    if(!before(until)||!append(f,r))return false;
    tick=GetTickCount64();return tick>=r.time&&tick<until;
}
bool stop_proof(const TimingShared&t,HANDLE sen) {
    const auto&s=t.common;
    return t.stop_published==1&&alive(sen)&&same(t.stop_nonce,s.nonce)&&
        equal(t.stop_issuer,s.ids[sentinel])&&t.stop_time<=GetTickCount64()&&
        t.stop_time<t.recovery_until&&t.trigger>=1&&t.trigger<=3;
}
DWORD owner_run(TimingShared&t,HANDLE file,HANDLE mutex,HANDLE start,HANDLE stage,HANDLE stop,
                HANDLE req,HANDLE done) {
    auto&s=t.common;
    if(!wait_event(start,s.deadline)||(s.ready_mask&12)!=12)return not_ready;
    Handle ob=verified_live(s.ids[observer]),sen=verified_live(s.ids[sentinel]);
    if(!ob.ok()||!sen.ok())return not_ready;
    OwnedMutex lock(mutex,450);if(lock.wait!=WAIT_OBJECT_0)return no_lock;
    if(!pair(t,ob.h,req,done,ordinary_before,0,s.deadline))return unsafe_snapshot;
    // Owner is the sole actor allowed to append and execute BOTH mock actions.
    if(!flush_record(file,record(s,owner,1,1,0,0),s.deadline,t.trial_intent_flushed))return bad_journal;
    if(s.scenario==intent_death){SetEvent(stage);wait_event(stop,t.recovery_until);return bad_journal;}
    if(!before(s.deadline))return timeout;
    InterlockedExchange(&s.device,1);InterlockedIncrement(&s.apply_count);
    if(s.scenario==no_receipt_death){SetEvent(stage);wait_event(stop,t.recovery_until);return bad_journal;}
    if(!flush_record(file,record(s,owner,1,2,1,1),s.deadline,t.trial_receipt_flushed))return bad_journal;
    InterlockedExchange(&s.commit_ack,1);
    if(!pair(t,ob.h,req,done,tagged_after,1,s.deadline)||!SetEvent(stage))return unsafe_snapshot;
    // Do not revert merely because owner observes its own deadline. The
    // independent, authenticated sentinel must publish the stop proof.
    if(!wait_event(stop,t.recovery_until)||!stop_proof(t,sen.h))return timeout;
    if(!alive(ob.h))return observer_unavailable;
    if(!before(t.recovery_until)||!committed(file,s)||!pair(t,ob.h,req,done,tagged_before_revert,1,t.recovery_until))
        return unsafe_snapshot;
    if(!flush_record(file,record(s,owner,2,1,1,0),t.recovery_until,t.revert_intent_flushed))return failed_restore;
    if(!before(t.recovery_until)||!stop_proof(t,sen.h))return failed_restore;
    InterlockedExchange(&s.device,0);InterlockedIncrement(&s.restore_count);
    if(!flush_record(file,record(s,owner,2,2,0,1),t.recovery_until,t.revert_receipt_flushed))return failed_restore;
    if(!pair(t,ob.h,req,done,ordinary_after,0,t.recovery_until))return failed_restore;
    InterlockedExchange(&s.recover_ack,1);return good;
}
bool final_journal(const TimingShared&t,HANDLE f){
    auto&s=t.common;std::vector<Record> j;
    return t.trial_intent_flushed&&t.trial_receipt_flushed&&t.revert_intent_flushed&&t.revert_receipt_flushed&&
        s.commit_ack==1&&s.recover_ack==1&&records(f,j)&&j.size()==4&&
        record_is(j[0],s,owner,1,1,0,0)&&record_is(j[1],s,owner,1,2,1,1)&&
        record_is(j[2],s,owner,2,1,1,0)&&record_is(j[3],s,owner,2,2,0,1)&&
        j[0].time<=t.trial_intent_flushed&&t.trial_intent_flushed<=j[1].time&&
        j[1].time<=t.trial_receipt_flushed&&t.trial_receipt_flushed<s.deadline&&
        t.trial_receipt_flushed<=j[2].time&&j[2].time<=t.revert_intent_flushed&&
        t.revert_intent_flushed<=j[3].time&&j[3].time<=t.revert_receipt_flushed&&
        t.revert_receipt_flushed<t.recovery_until;
}
DWORD sentinel_run(TimingShared&t,HANDLE file,HANDLE mutex,HANDLE ob,HANDLE own,
                   HANDLE req,HANDLE done,HANDLE cancel,HANDLE stop,HANDLE control){
    auto&s=t.common;
    if(!matches(own,s.ids[owner])||!matches(ob,s.ids[observer])||!alive(own)||!alive(ob))return bad_identity;
    InterlockedOr(&s.ready_mask,1<<sentinel);
    HANDLE waits[]{own,cancel,control};
    DWORD triggered=WaitForMultipleObjects(3,waits,FALSE,remaining(s.deadline,MAXDWORD-1));
    if(triggered==WAIT_OBJECT_0||exited(own))return owner_died_unreverted; // no cross-owner revoke
    if(triggered!=WAIT_OBJECT_0+1&&triggered!=WAIT_OBJECT_0+2&&triggered!=WAIT_TIMEOUT)return setup_failed;
    if(!before(t.recovery_until)||!alive(own)||!matches(own,s.ids[owner]))return owner_died_unreverted;
    // Freeze trigger and authenticate it to owner. Never acquire owner mutex
    // to dispatch a revert. Sentinel does NOT mutate device or journal.
    t.stop_nonce=s.nonce;t.stop_issuer=s.ids[sentinel];t.stop_time=GetTickCount64();
    t.trigger=triggered==WAIT_TIMEOUT?2:triggered==WAIT_OBJECT_0+2?3:1;
    InterlockedExchange(&t.stop_published,1);
    if(!SetEvent(stop)||WaitForSingleObject(own,remaining(t.recovery_until,MAXDWORD-1))!=WAIT_OBJECT_0||
        !dead_matches(own,s.ids[owner]))return timeout;
    DWORD oc{};if(!GetExitCodeProcess(own,&oc))return bad_identity;
    if(oc==observer_unavailable)return observer_unavailable;
    if(oc!=good)return owner_died_unreverted;
    OwnedMutex lock(mutex,remaining(t.recovery_until,450));
    if(lock.wait!=WAIT_OBJECT_0||!before(t.recovery_until)||!final_journal(t,file))return bad_journal;
    if(!pair(t,ob,req,done,ordinary_after,0,t.recovery_until))return unsafe_snapshot;
    return good;
}
DWORD child_entry(int argc,wchar_t**argv){
    if(argc<6)return bad_identity;
    Role role=std::wcscmp(argv[2],L"owner")==0?owner:
        std::wcscmp(argv[2],L"observer")==0?observer:std::wcscmp(argv[2],L"sentinel")==0?sentinel:controller;
    View view(harg(argv[4]));if(!view.p||role==controller)return bad_identity;
    auto&t=*view.p;
    if(!base_valid(t.common,argv[3],role,harg(argv[5]))||t.recovery_until<=t.common.deadline||
        t.recovery_until-t.common.deadline!=5000)return bad_identity;
    if(role==owner&&argc==13)return owner_run(t,harg(argv[6]),harg(argv[7]),harg(argv[8]),harg(argv[9]),harg(argv[10]),harg(argv[11]),harg(argv[12]));
    if(role==observer&&argc==9)return observe(t,harg(argv[6]),harg(argv[7]),harg(argv[8]));
    if(role==sentinel&&argc==14)return sentinel_run(t,harg(argv[6]),harg(argv[7]),harg(argv[8]),harg(argv[9]),
        harg(argv[10]),harg(argv[11]),harg(argv[12]),harg(argv[13]),harg(argv[5]));
    return bad_identity;
}
struct TrialCase {const wchar_t*name;Scenario scenario;DWORD own_rc,sen_rc;LONG apply,revert,state,trigger;size_t journal_count;};
constexpr TrialCase trials[]{
    {L"normal-same-owner",normal,good,good,1,1,0,1,4},
    {L"cancel-same-owner",early_request,good,good,1,1,0,1,4},
    {L"expiry-same-owner",expiry,good,good,1,1,0,2,4},
    {L"dead-owner-committed",committed_death,forced_death,owner_died_unreverted,1,0,1,0,2},
    {L"dead-owner-intent",intent_death,forced_death,owner_died_unreverted,0,0,0,0,1},
    {L"dead-owner-unknown-receipt",no_receipt_death,forced_death,owner_died_unreverted,1,0,1,0,1},
    {L"observer-loss",observer_loss,observer_unavailable,observer_unavailable,1,0,1,1,2}
};
bool test_trial(const std::wstring&dir,const TrialCase& c){
    Fixture f;Nonce nonce=create_nonce();if(!nonce.a&&!nonce.b)return false;
    f.file_path=dir+L"\\v8-timing-same-owner-"+hex_nonce(nonce)+L"-"+c.name+L".journal.bin";
    f.file=Handle(CreateFileW(f.file_path.c_str(),GENERIC_READ|GENERIC_WRITE,FILE_SHARE_READ,nullptr,CREATE_NEW,
                              FILE_ATTRIBUTE_NORMAL|FILE_FLAG_WRITE_THROUGH,nullptr));
    f.map=Handle(CreateFileMappingW(INVALID_HANDLE_VALUE,nullptr,PAGE_READWRITE,0,sizeof(TimingShared),nullptr));
    f.mutex=Handle(CreateMutexW(nullptr,FALSE,nullptr));
    f.cp=Handle(OpenProcess(SYNCHRONIZE|PROCESS_QUERY_LIMITED_INFORMATION,FALSE,GetCurrentProcessId()));
    f.start=event();f.stage=event();f.hold=event();f.req=event();f.done=event();f.stop=event();f.recover=event();
    f.owner_job=Handle(CreateJobObjectW(nullptr,nullptr));
    if(!f.file.ok()||!f.map.ok()||!f.mutex.ok()||!f.cp.ok()||!f.owner_job.ok())return false;
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags=JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE|JOB_OBJECT_LIMIT_ACTIVE_PROCESS;
    limits.BasicLimitInformation.ActiveProcessLimit=1;
    if(!SetInformationJobObject(f.owner_job.h,JobObjectExtendedLimitInformation,&limits,sizeof(limits)))return false;
    View view(f.map.h);if(!view.p)return false;auto&t=*view.p;std::memset(&t,0,sizeof(t));auto&s=t.common;
    s.tag=magic;s.rev=version;s.nonce=nonce;s.generation=1;s.scenario=c.scenario;s.topology=0x314;s.ids[controller]=identity(f.cp.h);
    if(!launch(f.own,L"owner",nonce,{f.map.h,f.cp.h,f.file.h,f.mutex.h,f.start.h,f.stage.h,f.hold.h,f.req.h,f.done.h})||
        !AssignProcessToJobObject(f.owner_job.h,f.own.process.h)||
        !launch(f.ob,L"observer",nonce,{f.map.h,f.cp.h,f.req.h,f.done.h,f.stop.h})||
        !launch(f.sen,L"sentinel",nonce,{f.map.h,f.cp.h,f.file.h,f.mutex.h,f.ob.process.h,f.own.process.h,f.req.h,f.done.h,f.recover.h,f.hold.h}))return false;
    s.ids[owner]=f.own.id;s.ids[observer]=f.ob.id;s.ids[sentinel]=f.sen.id;
    s.deadline=GetTickCount64()+(c.scenario==expiry?2600:6000);t.recovery_until=s.deadline+5000;
    MemoryBarrier();
    if(!resume(f.ob)||!resume(f.sen)||!resume(f.own)||!wait_ready(s,12,1800)||!SetEvent(f.start.h)||
        WaitForSingleObject(f.stage.h,1800)!=WAIT_OBJECT_0)return false;
    if(c.scenario==committed_death||c.scenario==intent_death||c.scenario==no_receipt_death){
        if(!terminate_owned(f.own.process.h,f.own.id))return false;
    }else if(c.scenario!=expiry){
        if(c.scenario==observer_loss&&!terminate_owned(f.ob.process.h,f.ob.id))return false;
        if(c.scenario==normal)Sleep(150);
        if(!SetEvent(f.recover.h))return false;
    }
    if(WaitForSingleObject(f.sen.process.h,10000)!=WAIT_OBJECT_0||WaitForSingleObject(f.own.process.h,1200)!=WAIT_OBJECT_0)return false;
    if(alive(f.ob.process.h)&&(!SetEvent(f.stop.h)||WaitForSingleObject(f.ob.process.h,1200)!=WAIT_OBJECT_0))return false;
    const DWORD oc=exitcode(f.own),sc=exitcode(f.sen);
    std::vector<Record> journal;bool ok=records(f.file.h,journal)&&journal.size()==c.journal_count&&
        oc==c.own_rc&&sc==c.sen_rc&&s.apply_count==c.apply&&s.restore_count==c.revert&&s.device==c.state&&t.trigger==c.trigger;
    if(c.revert)ok=ok&&final_journal(t,f.file.h);
    for(auto& r:journal)ok=ok&&equal(r.actor,s.ids[owner]); // same PID+birth for every write
    std::wprintf(L"%ls %ls backend=mock physical_authority=0 owner=%llu sentinel=%llu observer=%llu "
        L"owner_rc=%lu sentinel_rc=%lu journal=%zu applies=%ld reverts=%ld state=%ld trigger=%ld "
        L"deadline=%llu recovery_until=%llu trial_flush=%llu/%llu revert_flush=%llu/%llu file=%ls\n",
        c.name,ok?L"PASS":L"FAIL",static_cast<unsigned long long>(f.own.id.pid),static_cast<unsigned long long>(f.sen.id.pid),
        static_cast<unsigned long long>(f.ob.id.pid),static_cast<unsigned long>(oc),static_cast<unsigned long>(sc),
        journal.size(),s.apply_count,s.restore_count,s.device,t.trigger,static_cast<unsigned long long>(s.deadline),
        static_cast<unsigned long long>(t.recovery_until),static_cast<unsigned long long>(t.trial_intent_flushed),
        static_cast<unsigned long long>(t.trial_receipt_flushed),static_cast<unsigned long long>(t.revert_intent_flushed),
        static_cast<unsigned long long>(t.revert_receipt_flushed),f.file_path.c_str());std::fflush(stdout);
    return ok;
}
}
int wmain(int argc,wchar_t**argv){
    if(argc>=2&&std::wcscmp(argv[1],L"--child")==0)return int(timing_qa::child_entry(argc,argv));
    if(argc!=3||std::wcscmp(argv[1],L"--same-owner-timing-mock")!=0)return 64;
    DWORD attrs=GetFileAttributesW(argv[2]);if(attrs==INVALID_FILE_ATTRIBUTES||!(attrs&FILE_ATTRIBUTE_DIRECTORY))return 64;
    unsigned n=0;for(auto& c:timing_qa::trials){if(!timing_qa::test_trial(argv[2],c))return 1;++n;}
    std::printf("same_owner_os_timing_cases=%u physical_setter_calls=0 physical_authority=0\n",n);return 0;
}
