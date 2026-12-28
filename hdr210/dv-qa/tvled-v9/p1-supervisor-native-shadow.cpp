// SPDX-License-Identifier: GPL-2.0-or-later
// Shared reusable native transport test, real children, injected shadow work.
#include "p1-owner-phase.h"
#include <thread>
using namespace tvled_p1::supervision;
namespace nt=tvled_p1::supervision::native;
static unsigned checks{};
#define CHECK(x) do{++checks;if(!(x)){std::fprintf(stderr,"native shadow FAIL %d: %s\n",__LINE__,#x);return false;}}while(0)
static Digest tag(uint8_t n){Digest d{};d[0]=n;return d;}
// Mock device adapter, *not* a canned receipt passed over IPC. Each child
// executes its own local state machine and independently hashes its state.
class ShadowWork final:public nt::RoleWork{
    enum Stage:uint8_t {boot,active,closing,restored,finalized};
    Stage stage_=boot;uint64_t grants_{};unsigned stop_count_{},restore_count_{},finalize_count_{};uint64_t recovery_deadline_seen_{};
    Digest digest(unsigned phase)const noexcept{
        try{nt::Encode e;e.u(0x53594d524f31ULL);e.u(phase);Digest h{};
            if(!nt::old::sha256(e.data.data(),e.data.size(),h))return {};
            return h;
        }catch(...){return {};}
    }
public:
    Digest original()const noexcept{return digest(1);}
    bool initialize(const nt::Context& ctx)noexcept override{
        return ctx.index<4&&!ctx.cancelled()&&ctx.key.baseline==digest(1);
    }
    bool committed(const nt::Context& ctx)noexcept override{
        if(stage_==closing||stage_==restored||ctx.cancelled())return false;
        if(ctx.key.run==26&&ctx.index==0&&grants_==1)return false;
        if((ctx.key.run==4&&ctx.index==2)||(ctx.key.run==5&&ctx.index==3&&grants_==1))
            return false; // another role failed COMMIT: never release owner
        if(ctx.index==0){
            const auto* proof=ctx.phase_proof();
            const unsigned phase=unsigned(std::min<uint64_t>(grants_+1,3));
            if(!proof||!proof->matches(GetTickCount64(),nt::DisplayPhase(phase),phase,ctx.key.target,digest(phase)))return false;
            // Origin and ready SDR do not qualify as tagged first-frame gate.
            if(phase<3&&proof->matches(GetTickCount64(),nt::DisplayPhase::tagged_live,3,ctx.key.target,digest(phase)))return false;
        }
        stage_=active;++grants_;
        if(ctx.index==0){
            auto path=L"p1-supervisor-shadow-release-"+std::to_wstring(GetCurrentProcessId())+
                       L"-"+std::to_wstring(ctx.key.run)+L"-"+std::to_wstring(grants_)+L".marker";
            HANDLE f=CreateFileW(path.c_str(),GENERIC_WRITE,FILE_SHARE_READ,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr);
            if(f==INVALID_HANDLE_VALUE)return false;
            const char receipt[]="synthetic owner committed callback executed\n";DWORD wrote{};
            bool ok=WriteFile(f,receipt,DWORD(sizeof(receipt)-1),&wrote,nullptr)!=FALSE&&
                    wrote==sizeof(receipt)-1&&FlushFileBuffers(f)!=FALSE;
            CloseHandle(f);if(!ok)return false;
        }
        return true;
    }
    void stop_requested(const nt::Context&)noexcept override{
        ++stop_count_;if(stage_!=restored&&stage_!=finalized)stage_=closing;
    }
    bool finalize(const nt::Context& ctx)noexcept override{
        if(ctx.index!=0||stage_!=restored||!restore_count_||finalize_count_||ctx.key.run==18||
           !ctx.recovery_deadline()||ctx.recovery_deadline()!=recovery_deadline_seen_)return false;
        const auto* proof=ctx.recovery_proof();
        if(!proof||!proof->matches(GetTickCount64(),ctx.key.target,digest(1),proof->owner.receipt.stop_word))return false;
        ++finalize_count_;stage_=finalized;
        auto path=L"p1-supervisor-shadow-finalize-"+std::to_wstring(GetCurrentProcessId())+
                   L"-"+std::to_wstring(ctx.key.run)+L".marker";
        HANDLE f=CreateFileW(path.c_str(),GENERIC_WRITE,FILE_SHARE_READ,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr);
        if(f==INVALID_HANDLE_VALUE)return false;
        const char receipt[]="synthetic owner finalized after dual proof\n";DWORD wrote{};
        bool ok=WriteFile(f,receipt,DWORD(sizeof(receipt)-1),&wrote,nullptr)!=FALSE&&wrote==sizeof(receipt)-1&&FlushFileBuffers(f)!=FALSE;
        CloseHandle(f);return ok;
    }
    std::optional<nt::WorkSample> sample(const nt::Context& ctx,nt::Cmd cmd,Purpose purpose)noexcept override{
        if(grants_==1&&cmd==nt::Cmd::challenge){
            if(ctx.key.run==21&&ctx.index==0)SetEvent(ctx.stop);
            if(ctx.key.run==22&&ctx.index==0)Sleep(950);
            if(ctx.key.run==23&&ctx.index==2)Sleep(950);
        }
        // A dead process and a failed sample must have different outcomes.
        if(grants_==1&&cmd==nt::Cmd::challenge){
            if(ctx.key.run==3&&ctx.index==0)ExitProcess(71);
            if((ctx.key.run==24&&ctx.index==0)||(ctx.key.run==25&&ctx.index==2))return {};
        }
        if(purpose==Purpose::renew){
            if(ctx.cancelled()||(stage_!=boot&&stage_!=active))return {};
            // Boot/challenge receipts independently see initial fixture state.
            unsigned phase=unsigned(std::min<uint64_t>((cmd==nt::Cmd::commit||cmd==nt::Cmd::release)?grants_:grants_+1,3));
            auto target=ctx.key.target;auto sample_ms=GetTickCount64();
            if(ctx.key.run==7&&ctx.index==2&&cmd==nt::Cmd::proposal_ack)phase=2; // disagree
            if(ctx.key.run==8&&ctx.index==2&&cmd==nt::Cmd::proposal_ack)target[0]^=1; // wrong target
            if(ctx.key.run==9&&ctx.index==2&&cmd==nt::Cmd::proposal_ack)sample_ms-=1500; // stale
            if(ctx.key.run==10&&grants_==1&&(cmd==nt::Cmd::challenge||cmd==nt::Cmd::proposal_ack))phase=3; // origin->tagged forbidden
            if(ctx.key.run==10&&grants_==2&&(cmd==nt::Cmd::commit||cmd==nt::Cmd::release))phase=3;
            if(ctx.key.run==11&&ctx.index==0&&cmd==nt::Cmd::proposal_ack)phase=0; // no proof
            if(ctx.key.run==12&&cmd==nt::Cmd::proposal_ack)phase=2; // both changed within same seq; reject
            return nt::WorkSample{digest(phase),sample_ms,true,nt::DisplayPhase(phase),target,phase};
        }
        if(ctx.index!=0&&ctx.index!=2)return {};
        if(stop_count_!=1||!ctx.recovery_deadline())return {};
        if(!recovery_deadline_seen_)recovery_deadline_seen_=ctx.recovery_deadline();
        if(ctx.recovery_deadline()!=recovery_deadline_seen_||GetTickCount64()>=ctx.recovery_deadline())return {};
        if(cmd==nt::Cmd::claim&&ctx.index==0&&stage_==closing&&!restore_count_)
            return nt::WorkSample{digest(3),GetTickCount64(),true};
        if(cmd==nt::Cmd::recover&&stage_==closing&&!restore_count_){
            if(ctx.index==0&&ctx.key.run==15)Sleep(2200);
            if(ctx.index==0&&ctx.key.run==19)Sleep(DWORD(recovery_ms+250));
            if(ctx.index==0&&ctx.key.run==27)Sleep(8500);
            ++restore_count_;stage_=restored;
            auto observed=digest(ctx.index==2&&ctx.key.run==16?3:1);
            return nt::WorkSample{observed,GetTickCount64(),true,nt::DisplayPhase::origin,ctx.key.target,1};
        }
        if(cmd==nt::Cmd::finalize&&ctx.index==0&&stage_==finalized&&finalize_count_==1)
            return nt::WorkSample{digest(1),GetTickCount64(),true,nt::DisplayPhase::origin,ctx.key.target,1};
        if(cmd==nt::Cmd::verify_final&&ctx.index==2&&stage_==restored){
            auto observed=digest(ctx.key.run==17?3:1);
            return nt::WorkSample{observed,GetTickCount64(),true,nt::DisplayPhase::origin,ctx.key.target,1};
        }
        return {};
    }
};
struct FaultJournal final:Journal{
    FileJournal file;Lease* lease{};const Clock& clk;unsigned kind;
    FaultJournal(const Clock& c,unsigned k):clk(c),kind(k){}
    bool append(const Record& r)noexcept override{
        if((r.kind==Kind::owner_release&&kind==13)||(r.kind==Kind::finalize_ready&&kind==20))return false;
        bool ok=file.append(r);
        if(r.kind==Kind::owner_release&&kind==14&&lease)lease->urgent_stop(Stop::user,clk.now_ms());
        return ok;
    }
};
static bool phase_proof_checks(){
    Key k{};k.run=5;k.nonce[0]=7;k.target=tag(5);k.baseline=tag(6);k.approval=tag(8);
    Actor a{1,11,1,tag(1)},b{2,12,1,tag(2)};
    nt::PhaseProof p{};
    p.owner={{k,a,Role::owner,Purpose::renew,7,4000,1100,0,true,k.baseline,{}},{nt::DisplayPhase::origin,k.target,1}};
    p.observer={{k,b,Role::observer,Purpose::renew,7,4000,1200,0,true,k.baseline,{}},{nt::DisplayPhase::origin,k.target,1}};
    const auto key1=tag(21),key2=tag(22),issuer_key=tag(23);
    CHECK(nt::seal_receipt(p.owner,key1,nt::Cmd::proposal_ack));
    CHECK(nt::seal_receipt(p.observer,key2,nt::Cmd::commit));
    CHECK(p.coherent(k,7,4000,1300));
    CHECK(p.matches(1300,nt::DisplayPhase::origin,1,k.target,k.baseline));
    CHECK(!p.matches(1300,nt::DisplayPhase::tagged_live,3,k.target,k.baseline)); // ordinary-before-tag denied
    CHECK(!p.matches(2201,nt::DisplayPhase::origin,1,k.target,k.baseline)); // stale
    CHECK(!p.coherent(k,8,4000,1300)); // replay prior grant
    auto wrong=k;wrong.run++;CHECK(!p.coherent(wrong,7,4000,1300)); // session replay
    auto missing=p;missing.observer={};CHECK(!missing.coherent(k,7,4000,1300));
    auto mismatch=p;mismatch.observer.phase.target[0]^=1;CHECK(!mismatch.coherent(k,7,4000,1300));
    // Production cache reader: 10s ONLY for previously authenticated
    // tagged playback, never a new proof, startup or longer lease.
    auto live=p;const auto mapped=tag(45);
    live.owner.phase=live.observer.phase={nt::DisplayPhase::tagged_live,k.target,3};
    live.owner.receipt.observed_state=live.observer.receipt.observed_state=mapped;
    live.owner.receipt.ack_until=live.observer.receipt.ack_until=15000;
    CHECK(nt::seal_receipt(live.owner,key1,nt::Cmd::proposal_ack));CHECK(nt::seal_receipt(live.observer,key2,nt::Cmd::commit));
    using Proof=p1entry::Proof;p1receipt::ReadInfo diagnostic{};
    auto cache=[&](const auto& pair,uint64_t now,bool playing){return p1receipt::read_released(pair,k,mapped,1100,now,playing,&diagnostic);};
    CHECK(cache(live,2099,false)==Proof::tagged);CHECK(cache(live,2101,false)==Proof::unknown);
    CHECK(cache(live,2101,true)==Proof::tagged);CHECK(diagnostic.owner_age==1001);
    CHECK(!live.coherent(k,7,15000,2101));CHECK(!live.matches(2101,nt::DisplayPhase::tagged_live,3,k.target,mapped));
    CHECK(cache(live,11100,true)==Proof::tagged);CHECK(cache(live,11101,true)==Proof::unknown);
    auto short_lease=live;short_lease.owner.receipt.ack_until=short_lease.observer.receipt.ack_until=4000;
    CHECK(cache(short_lease,3999,true)==Proof::tagged);CHECK(cache(short_lease,4000,true)==Proof::unknown);
    CHECK(std::string_view(diagnostic.reason)=="lease-expired");
    auto altered=live;altered.observer.receipt.observed_state[0]^=1;CHECK(cache(altered,2101,true)==Proof::unknown);
    altered=live;altered.observer.phase.target[0]^=1;CHECK(cache(altered,2101,true)==Proof::unknown);
    altered=live;altered.observer.receipt.seq++;CHECK(cache(altered,2101,true)==Proof::unknown);
    altered=live;altered.owner.receipt.stop_word=1;CHECK(cache(altered,2101,true)==Proof::unknown);
    altered=live;altered.owner.receipt.ack_until=14000;CHECK(cache(altered,2101,true)==Proof::unknown);
    altered=live;altered.observer.receipt.sample_ms=2102;CHECK(cache(altered,2101,true)==Proof::unknown);
    altered=live;altered.owner.receipt.mac={};CHECK(cache(altered,2101,true)==Proof::unknown);
    altered=live;altered.owner.phase=altered.observer.phase={nt::DisplayPhase::ready_sdr,k.target,2};
    CHECK(cache(altered,2101,true)==Proof::unknown);CHECK(cache(altered,2101,false)==Proof::expired_ready);
    CHECK(p1receipt::read_released(live,wrong,mapped,1100,2101,true)==Proof::unknown);
    CHECK(p1receipt::read_released(live,k,mapped,2102,2101,true)==Proof::unknown);
    p1receipt::Current empty;CHECK(empty.read(2101,true)==Proof::unknown);empty.stop();CHECK(empty.read(2101,true,&diagnostic)==Proof::unknown);
    CHECK(std::string_view(diagnostic.reason)=="stopped");
    nt::Request q{k,0,nt::Cmd::release,7,4000,0,p,{}};
    CHECK(nt::seal_request(q,issuer_key));const auto mac=q.mac;
    q.pair.observer.receipt.sample_ms++;CHECK(nt::seal_request(q,issuer_key));CHECK(!nt::same_mac(q.mac,mac));
    q.pair=p;q.pair.owner.receipt.observed_state[0]^=1;CHECK(nt::seal_request(q,issuer_key));CHECK(!nt::same_mac(q.mac,mac));
    return true;
}
static bool recovery_proof_checks(){
    Key k{};k.run=6;k.nonce[0]=8;k.target=tag(5);k.baseline=tag(6);k.approval=tag(8);
    Actor a{1,11,1,tag(1)},b{2,12,1,tag(2)};
    const uint64_t sw=(1000ULL<<8)|uint8_t(Stop::user);
    nt::RecoveryProof p{};
    p.owner={{k,a,Role::owner,Purpose::restore,7,4000,1100,sw,true,k.baseline,{}},{nt::DisplayPhase::origin,k.target,1}};
    p.observer={{k,b,Role::observer,Purpose::restore,7,4000,1200,sw,true,k.baseline,{}},{nt::DisplayPhase::origin,k.target,1}};
    const auto key1=tag(21),key2=tag(22),issuer=tag(23);
    CHECK(nt::seal_receipt(p.owner,key1,nt::Cmd::recover));CHECK(nt::seal_receipt(p.observer,key2,nt::Cmd::recover));
    CHECK(nt::absolute_recovery_until(sw,1300)==1000+recovery_ms);
    CHECK(!nt::absolute_recovery_until(sw,1000+recovery_ms));CHECK(!nt::absolute_recovery_until(sw,999));
    CHECK(p.coherent(k,7,4000,sw,1300));CHECK(p.matches(1300,k.target,k.baseline,sw));
    CHECK(!p.coherent(k,6,4000,sw,1300));CHECK(!p.coherent(k,7,4000,sw+1,1300));CHECK(!p.coherent(k,7,4000,sw,2201));
    auto bad=p;bad.observer.phase.target=tag(20);CHECK(!bad.coherent(k,7,4000,sw,1300));bad=p;bad.observer={};CHECK(!bad.coherent(k,7,4000,sw,1300));
    nt::Request q{k,0,nt::Cmd::finalize,7,4000,sw,{},p,{}};CHECK(nt::seal_request(q,issuer));const auto mac=q.mac;
    q.recovery.observer.receipt.sample_ms++;CHECK(nt::seal_request(q,issuer));CHECK(!nt::same_mac(q.mac,mac));
    return true;
}
static bool run(unsigned run){
    NativeClock clk;nt::Group group(clk);ShadowWork w;
    Key k{};k.run=run;k.target=tag(11);k.baseline=w.original();k.approval=tag(13);
    CHECK(BCryptGenRandom(nullptr,k.nonce.data(),ULONG(k.nonce.size()),BCRYPT_USE_SYSTEM_PREFERRED_RNG)==0);
    auto bound=group.start(k,nt::image_hash(),10000);CHECK(bound.has_value());
    FaultJournal journal(clk,run);const auto path=L"p1-supervisor-native-shadow-"+std::to_wstring(GetCurrentProcessId())+
        L"-"+std::to_wstring(GetTickCount64())+L"-"+std::to_wstring(run)+L".log";
    CHECK(journal.file.create_new(path.c_str()));Lease lease(*bound,journal,clk);journal.lease=&lease;
    auto released=[&](unsigned count){
        auto name=L"p1-supervisor-shadow-release-"+std::to_wstring(bound->owner.pid)+L"-"+
            std::to_wstring(run)+L"-"+std::to_wstring(count)+L".marker";
        return GetFileAttributesW(name.c_str())!=INVALID_FILE_ATTRIBUTES;
    };
    auto finalized=[&](){auto name=L"p1-supervisor-shadow-finalize-"+std::to_wstring(bound->owner.pid)+L"-"+
        std::to_wstring(run)+L".marker";return GetFileAttributesW(name.c_str())!=INVALID_FILE_ATTRIBUTES;};
    CHECK(group.cancelled(lease));
    if(run==4||run==7||run==8||run==9||run==11||run==12||run==13||run==14){
        CHECK(!group.cycle(lease,true));CHECK(group.cancelled(lease));CHECK(!released(1));group.restore(lease);CHECK(group.cancelled(lease));
        std::printf("initial phase/COMMIT failure scenario=%u: owner release callback absent\n",run);return true;
    }
    CHECK(group.cycle(lease,true));
    CHECK(!group.cancelled(lease));CHECK(group.current_public_state(lease).admitted);CHECK(released(1));
    Sleep(300);
    if(run==3||run==5||run==10||(run>=21&&run<=26)){
        CHECK(!group.cycle(lease,false));CHECK(lease.cancelled(clk.now_ms()));CHECK(group.cancelled(lease));CHECK(!released(2));
        if(run==3){CHECK(!group.restore(lease));CHECK(lease.phase()==Phase::unknown);} // owner lost, no cross-owner restore
        else if(run==5||run>=21){CHECK(group.restore(lease));CHECK(lease.phase()==Phase::exact);CHECK(!released(2));}
        else {group.restore(lease);CHECK(group.cancelled(lease));CHECK(!released(2));} // same old owner cleanup even if proposal never released
    }else{
        CHECK(group.cycle(lease,false));
        if(run==6){Sleep(300);CHECK(group.cycle(lease,false));CHECK(released(3));}
        Stop seen{};
        if(run==2){
            // No parent watcher or heartbeat! The actual child watchdog/owner
            // local committed grant times out and signals its retained event.
            CHECK(WaitForSingleObject(group.stop_handle(),4000)==WAIT_OBJECT_0);
            CHECK(group.cancelled(lease));
            seen=group.watch(lease);
        }else{
            std::thread watcher([&]{seen=group.watch(lease);});
            SetEvent(group.urgent_handle());watcher.join();
        }
        CHECK(group.cancelled(lease));
        CHECK(seen==(run==2?Stop::expired:Stop::user));
        if(run==16||run==17||run==18||run==19||run==20){
            CHECK(!group.restore(lease));CHECK(lease.phase()==Phase::unknown);CHECK(finalized()==(run==17));
        }else{
            CHECK(group.restore(lease));CHECK(lease.phase()==Phase::exact);CHECK(finalized());CHECK(!group.restore(lease));
        }
        CHECK(!lease.physically_confirmed());
    }
    std::printf("shadow scenario=%u phase=%u software-only journal=%ls physical=false\n",run,unsigned(lease.phase()),path.c_str());
    return true;
}
int wmain(int argc,wchar_t** argv){
    if(argc>1&&!wcscmp(argv[1],L"--p1-native-shadow-role")){
        ShadowWork worker;return nt::role_entry(argc,argv,worker);
    }
    if(argc==2&&!wcscmp(argv[1],L"--phase-proof-test")){if(!phase_proof_checks()||!recovery_proof_checks())return 1;std::printf("PASS %u cached/fresh proof assertions; no hardware access.\n",checks);return 0;}
    if(argc!=2||wcscmp(argv[1],L"--self-test"))return 64;
    static_assert(!nt::physical_authority);
    if(!phase_proof_checks()||!recovery_proof_checks())return 1;
    for(unsigned i=1;i<=27;++i)if(!run(i))return 1;
    std::printf("PASS %u real process/lease transport assertions, injected shadow callbacks; no hardware access.\n",checks);
    return 0;
}
