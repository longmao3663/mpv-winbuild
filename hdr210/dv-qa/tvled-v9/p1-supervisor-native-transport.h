// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
// Reusable *disarmed* native role transport for the P1 shadow executable.
#include "p1-supervisor-lease.h"
#include "p1-supervisor-finalize.h"
#include "p1-supervisor-journal-win.h"
#include "p1-trial-channels.h"
#include "../tvled-v8-p6-owner-session.h"
#include <cstddef>
#include <vector>
#include <fstream>
#include <filesystem>
#include <iterator>
#include <thread>
#include <utility>
#include <cwchar>
#include <cstdio>
namespace tvled_p1::supervision::native {
namespace old=tvled_v8::p6_owner_session;
static_assert(!Lease::physical_authority);
inline bool hmac(const Digest& secret,const std::vector<uint8_t>& msg,Digest& result){
    return BCryptHash(BCRYPT_HMAC_SHA256_ALG_HANDLE,const_cast<PUCHAR>(secret.data()),ULONG(secret.size()),
                     const_cast<PUCHAR>(msg.data()),ULONG(msg.size()),result.data(),ULONG(result.size()))==0;
}
inline bool same_mac(const Digest& a,const Digest& b){unsigned v=0;for(size_t i=0;i<a.size();++i)v|=a[i]^b[i];return v==0;}
struct Encode {
    std::vector<uint8_t> data;
    void u(uint64_t x){for(unsigned i=0;i<8;++i){data.push_back(uint8_t(x));x>>=8;}}
    template<class A>void add(const A& a){data.insert(data.end(),a.begin(),a.end());}
    void actor(const Actor& a){u(a.pid);u(a.birth);u(a.session);add(a.image);}
    void key(const Key& k){add(k.nonce);u(k.run);add(k.target);add(k.baseline);add(k.approval);}
};
enum class Cmd:uint8_t {challenge=1,proposal_ack,commit,release,claim,recover,finalize,verify_final};
enum class DisplayPhase:uint8_t {unknown,origin,ready_sdr,tagged_live};
struct PhaseFields {
    DisplayPhase phase{DisplayPhase::unknown};Digest target{};uint64_t epoch{};
    bool operator==(const PhaseFields&)const=default;
    bool valid(const Key& key)const noexcept {
        return phase>=DisplayPhase::origin&&phase<=DisplayPhase::tagged_live&&
            epoch==uint64_t(phase)&&nonzero(target)&&target==key.target;
    }
};
struct SignedSample {
    Receipt receipt{};
    PhaseFields phase{};
    bool operator==(const SignedSample&)const=default;
};
inline constexpr uint64_t playback_tagged_cache_ms=10000;
struct PhaseProof {
    SignedSample owner{},observer{};
    bool operator==(const PhaseProof&)const=default;
    private:
    bool coherent_at(const Key& k,uint64_t seq,uint64_t deadline,uint64_t now,uint64_t max_age)const noexcept {
        const auto& a=owner.receipt;const auto& b=observer.receipt;
        return k.valid()&&owner.phase.valid(k)&&observer.phase==owner.phase&&
               a.key==k&&b.key==k&&a.actor.valid()&&b.actor.valid()&&a.actor.pid!=b.actor.pid&&a.actor.session==b.actor.session&&
               a.role==Role::owner&&b.role==Role::observer&&a.purpose==Purpose::renew&&b.purpose==Purpose::renew&&
               a.seq==seq&&b.seq==seq&&a.ack_until==deadline&&b.ack_until==deadline&&!a.stop_word&&!b.stop_word&&
               a.healthy&&b.healthy&&a.sample_ms&&b.sample_ms&&a.sample_ms<=now&&b.sample_ms<=now&&
               now-a.sample_ms<=max_age&&now-b.sample_ms<=max_age&&now<deadline&&
               nonzero(a.mac)&&nonzero(b.mac)&&nonzero(a.observed_state)&&a.observed_state==b.observed_state&&
               (owner.phase.phase!=DisplayPhase::origin||a.observed_state==k.baseline);
    }
public:
    // IPC/proposal/commit/RELEASE validation is always one-second fresh.
    bool coherent(const Key& k,uint64_t seq,uint64_t deadline,uint64_t now)const noexcept {
        return coherent_at(k,seq,deadline,now,max_sample_age_ms);
    }
    // Not for granting authority or entry. The physical owner may read a
    // cached, previously authenticated tagged pair after its first Present.
    // Even cached proof must retain all identity, pair and grant checks.
    bool matches_cached_tagged(uint64_t now,const Digest& target,const Digest& own_state)const noexcept {
        return owner.phase.phase==DisplayPhase::tagged_live&&owner.phase.epoch==uint64_t(DisplayPhase::tagged_live)&&
          owner.phase.target==target&&owner.receipt.observed_state==own_state&&
          coherent_at(owner.receipt.key,owner.receipt.seq,owner.receipt.ack_until,now,playback_tagged_cache_ms);
    }
    bool matches(uint64_t now,DisplayPhase expected,uint64_t epoch,const Digest& target,const Digest& own_state)const noexcept {
        return owner.phase.phase==expected&&owner.phase.epoch==epoch&&owner.phase.target==target&&
               owner.receipt.observed_state==own_state&&coherent(owner.receipt.key,owner.receipt.seq,owner.receipt.ack_until,now);
    }
};
using RecoveryProof=RecoveryPair<SignedSample>;
struct Request {
    Key key;uint32_t role{};Cmd cmd{};uint64_t seq{},ack{},stop{};
    PhaseProof pair{};RecoveryProof recovery{};Digest mac{};
};
struct Mailbox {
    uint32_t magic{};Key key{};Actor actor{},issuer{};Digest secret{};
    volatile LONG ready{},state{};Request request{};SignedSample reply{};
};
inline void encode_sample(Encode& e,const SignedSample& s,bool include_mac){
    const auto& r=s.receipt;e.key(r.key);e.actor(r.actor);e.u(uint8_t(r.role));e.u(uint8_t(r.purpose));
    e.u(r.seq);e.u(r.ack_until);e.u(r.sample_ms);e.u(r.stop_word);e.u(r.healthy);e.add(r.observed_state);
    e.u(uint8_t(s.phase.phase));e.add(s.phase.target);e.u(s.phase.epoch);
    if(include_mac)e.add(r.mac);
}
inline bool same_phase_sample(const SignedSample& a,const SignedSample& b)noexcept{
    return a.phase==b.phase&&a.receipt.actor==b.receipt.actor&&a.receipt.key==b.receipt.key&&
           a.receipt.seq==b.receipt.seq&&a.receipt.observed_state==b.receipt.observed_state;
}
inline Digest pair_digest(const PhaseProof& p){
    Encode e;e.u(0x5031504841534531ULL);encode_sample(e,p.owner,true);encode_sample(e,p.observer,true);
    Digest d{};if(!old::sha256(e.data.data(),e.data.size(),d))return {};return d;
}
inline Digest recovery_digest(const RecoveryProof& p){
    Encode e;e.u(0x50315245434f5631ULL);encode_sample(e,p.owner,true);encode_sample(e,p.observer,true);
    Digest d{};if(!old::sha256(e.data.data(),e.data.size(),d))return {};return d;
}
inline bool seal_request(Request& q,const Digest& k){
    Encode e;e.u(0x50315251);e.key(q.key);e.u(q.role);e.u(uint8_t(q.cmd));e.u(q.seq);e.u(q.ack);e.u(q.stop);
    encode_sample(e,q.pair.owner,true);encode_sample(e,q.pair.observer,true);
    encode_sample(e,q.recovery.owner,true);encode_sample(e,q.recovery.observer,true);
    return hmac(k,e.data,q.mac);
}
inline bool seal_receipt(SignedSample& r,const Digest& k,Cmd cmd){
    Encode e;e.u(0x50315243);e.u(uint8_t(cmd));encode_sample(e,r,false);
    return hmac(k,e.data,r.receipt.mac);
}
inline std::wstring self_path(){
    wchar_t p[32768]{};auto n=GetModuleFileNameW(nullptr,p,DWORD(std::size(p)));
    return n&&n<std::size(p)?std::wstring(p,n):L"";
}
inline Digest image_hash(){
    std::ifstream f(std::filesystem::path(self_path()),std::ios::binary);
    Digest d{};if(!f)return d;
    std::vector<char> bytes((std::istreambuf_iterator<char>(f)),{});
    if(bytes.empty()||!old::sha256(bytes.data(),bytes.size(),d))return {};
    return d;
}
inline Actor to_actor(const old::Identity& x,const Digest& image){return {x.pid,x.birth,x.session,image};}
inline HANDLE arg(const wchar_t* v){
    wchar_t* end{};auto n=std::wcstoull(v,&end,10);
    return n&&end&&!*end?reinterpret_cast<HANDLE>(uintptr_t(n)):nullptr;
}

struct RoleWork;
struct Context {
    Key key{};Actor self{},issuer{};unsigned index{};
    HANDLE stop{},parent{};
    uint64_t effective_until{};
    // Validated owner-only read-only trial configuration and private controls.
    p1trial::ChildHandles trial_handles{};
    std::optional<p1trial::Manifest> trial_manifest{};
private:
    PhaseProof proof_{};
    RecoveryProof recovery_{};bool finalizing_{};uint64_t recovery_deadline_{};
    bool have_proof_{};uint64_t effective_seq_{};
    friend int role_entry(int,wchar_t**,RoleWork&);
public:
    Context(Key k,Actor actor,Actor issuer_actor,unsigned role,HANDLE stop_event,HANDLE parent_handle,uint64_t deadline):
        key(k),self(actor),issuer(issuer_actor),index(role),stop(stop_event),parent(parent_handle),effective_until(deadline){}
    const PhaseProof* phase_proof()const noexcept {
        return index==0&&have_proof_&&!cancelled()&&
            proof_.coherent(key,effective_seq_,effective_until,GetTickCount64())?&proof_:nullptr;
    }
    // Only the original owner, during authenticated FINALIZE, gets these
    // two actual baseline receipts. No normal gameplay permission derives.
    // Zero during ordinary control/renewal; a single verified STOP-derived
    // absolute monotonic deadline during all recovery callbacks. Never restarts.
    uint64_t recovery_deadline()const noexcept{return recovery_deadline_;}
    const RecoveryProof* recovery_proof()const noexcept {
        if(index!=0||!finalizing_||WaitForSingleObject(stop,0)!=WAIT_OBJECT_0)return nullptr;
        const auto& r=recovery_.owner.receipt;
        return recovery_.coherent(key,r.seq,r.ack_until,r.stop_word,GetTickCount64())?&recovery_:nullptr;
    }
    bool cancelled()const noexcept {
        return !stop||!parent||WaitForSingleObject(stop,0)!=WAIT_TIMEOUT||
           WaitForSingleObject(parent,0)!=WAIT_TIMEOUT||
           (effective_until&&GetTickCount64()>=effective_until)||
           (trial_manifest&&(GetTickCount64()>=trial_manifest->binding.hard_until||
             WaitForSingleObject(trial_handles.urgent_wait,0)!=WAIT_TIMEOUT||
             WaitForSingleObject(trial_handles.observer_process,0)!=WAIT_TIMEOUT));
    }
};
struct WorkSample {
    Digest observed{};uint64_t sample_ms{};bool healthy{};
    DisplayPhase phase{DisplayPhase::unknown};Digest target{};uint64_t phase_epoch{};
};
// Each process constructs its own injected work. Callback must return actual
// mock/shadow receipt from this role, never extract a receipt from caller
// text. Native physical dispatch is intentionally absent.
struct RoleWork {
    virtual bool initialize(const Context&)noexcept=0;
    virtual std::optional<WorkSample> sample(const Context&,Cmd,Purpose)noexcept=0;
    virtual bool committed(const Context&)noexcept=0;
    virtual void stop_requested(const Context&)noexcept=0;
    // Explicit callback may teardown the original owner only after validating
    // recovery_proof against its own fresh baseline read. Default refuses.
    virtual bool finalize(const Context&)noexcept{return false;}
    virtual ~RoleWork()=default;
};
inline constexpr bool physical_authority=false;
inline int role_entry(int argc,wchar_t** argv,RoleWork& work){
    if(argc!=10&&argc!=18)return 64;
    bool trial=argc==18;
    if(wcscmp(argv[1],trial?L"--p1-native-trial-role":L"--p1-native-shadow-role"))return 64;
    wchar_t* end{};auto role=std::wcstoul(argv[2],&end,10);
    if(!end||*end||role>3||(trial&&(role!=0||wcscmp(argv[10],L"trial-channels-v1"))))return 64;
    HANDLE mapping=arg(argv[3]),request=arg(argv[4]),response=arg(argv[5]),end_evt=arg(argv[6]),
           stop_evt=arg(argv[7]),parent=arg(argv[8]);
    if(wcscmp(argv[9],trial?L"explicit-single-trial":L"shadow-disarmed")||!mapping||!request||!response||!end_evt||!stop_evt||!parent)return 64;
    auto* const box=static_cast<Mailbox*>(MapViewOfFile(mapping,FILE_MAP_ALL_ACCESS,0,0,sizeof(Mailbox)));
    if(!box)return 65;
    struct Done{Mailbox*p;~Done(){UnmapViewOfFile(p);}}done{box};
    auto image=image_hash();
    if(box->magic!=0x50314258||!box->key.valid()||!nonzero(image)||
       box->actor!=to_actor(old::current_identity(),image)||box->issuer.image!=image||
       !actual_process(parent,box->issuer)||!old::same_image(parent)||!nonzero(box->secret)||
       WaitForSingleObject(parent,0)!=WAIT_TIMEOUT)return 65;
    const auto secret=box->secret; // immutable local copy
    Context ctx{box->key,box->actor,box->issuer,unsigned(role),stop_evt,parent,0};
    if(trial){
        ctx.trial_handles={arg(argv[11]),arg(argv[12]),arg(argv[13]),arg(argv[14]),arg(argv[15]),arg(argv[16]),arg(argv[17])};
        ctx.trial_manifest=p1trial::read(ctx.trial_handles,ctx.key,ctx.self,ctx.issuer,parent,stop_evt,end_evt,secret);
        if(!ctx.trial_manifest){if(ctx.trial_handles.fault_set)SetEvent(ctx.trial_handles.fault_set);SetEvent(stop_evt);return 76;}
    }
    if(!work.initialize(ctx)){
        if(trial)SetEvent(ctx.trial_handles.fault_set);
        SetEvent(stop_evt);return 66;
    }
    bool stopped=false,claimed=false,restored=false,finalized=false,verified_final=false;
    uint64_t seq=0,pending=0,proposal=0,claimed_stop=0,claimed_seq=0,claimed_ack=0;
    SignedSample own_proposal{},local_recovery{};bool have_own_proposal=false,have_local_recovery=false;
    uint64_t restored_seq=0,restored_ack=0,restored_stop=0;
    const auto bootstrap_deadline=GetTickCount64()+bootstrap_ms;
    // Only a readiness hint. Authentication and fresh samples remain mandatory.
    InterlockedExchange(&box->ready,1);
    auto stop_once=[&](){if(!stopped){stopped=true;SetEvent(stop_evt);work.stop_requested(ctx);}};
    for(;;){
        if(ctx.cancelled()||(!ctx.effective_until&&GetTickCount64()>=bootstrap_deadline))stop_once();
        // Parent loss cannot authorize another process to restore. Original
        // work receives same-process cancellation; its separate owner contract
        // owns any recovery. This native shadow has no hardware authority.
        if(WaitForSingleObject(parent,0)!=WAIT_TIMEOUT||WaitForSingleObject(end_evt,0)!=WAIT_TIMEOUT){stop_once();return 0;}
        HANDLE waits[]{parent,end_evt,request,stop_evt};
        DWORD w=WaitForMultipleObjects(stopped?3:4,waits,FALSE,50);
        if(w==WAIT_OBJECT_0||w==WAIT_OBJECT_0+1){stop_once();return 0;}
        if(w==WAIT_OBJECT_0+3&&!stopped){stop_once();continue;}
        if(w==WAIT_TIMEOUT)continue;
        if(w!=WAIT_OBJECT_0+2||InterlockedCompareExchange(&box->state,1,1)!=1){stop_once();return 67;}
        MemoryBarrier();auto q=box->request;auto mac=q.mac;
        if(q.key!=ctx.key||q.role!=role||!seal_request(q,secret)||!same_mac(q.mac,mac)||
           (q.cmd!=Cmd::release&&q.pair!=PhaseProof{})||(q.cmd!=Cmd::finalize&&q.recovery!=RecoveryProof{})){
            stop_once();return 68;
        }
        if(ctx.cancelled())stop_once();
        // STOP can race a genuine, already dispatched renewal. Return no
        // receipt, but retain the original process for CLAIM and recovery.
        // State 3 is cancellation only, never an authenticated reply.
        auto cancel_renewal=[&](){
            stop_once();InterlockedExchange(&box->state,3);return SetEvent(response)!=FALSE;
        };
        if(stopped&&(q.cmd==Cmd::challenge||q.cmd==Cmd::proposal_ack||q.cmd==Cmd::commit||q.cmd==Cmd::release)){
            if(!cancel_renewal())return 73;
            continue;
        }
        Purpose purpose=Purpose::renew;
        const auto t=GetTickCount64(),stop_time=q.stop>>8;
        const bool recovery_bound=stopped&&q.stop&&stop_time&&stop_time<=t&&t-stop_time<recovery_ms&&
            q.seq>=seq&&q.seq-seq<=1&&(q.ack>=ctx.effective_until||
              (q.seq==seq+1&&q.ack>stop_time&&q.ack<=stop_time+ttl_ms&&ctx.effective_until>stop_time+ttl_ms));
        if(q.cmd==Cmd::challenge&&!stopped&&q.seq==seq+1&&q.ack==ctx.effective_until&&!q.stop&&!pending)pending=q.seq;
        else if(q.cmd==Cmd::proposal_ack&&!stopped&&q.seq==pending&&q.ack>t&&!q.stop&&!proposal&&
                (q.ack>=ctx.effective_until||(ctx.effective_until>t+ttl_ms&&q.ack<=t+ttl_ms)))
            proposal=q.ack;
        else if(((q.cmd==Cmd::commit&&role!=0)||(q.cmd==Cmd::release&&role==0))&&
                 !stopped&&q.seq==pending&&q.ack==proposal&&proposal>GetTickCount64()&&!q.stop){
            if(role==0){
                // Trust the authenticated coordinator only after the exact
                // locally produced proposal receipt is present in the pair.
                auto local=q.pair.owner;const auto local_mac=local.receipt.mac;
                if(!have_own_proposal||local!=own_proposal||!seal_receipt(local,secret,Cmd::proposal_ack)||
                   !same_mac(local.receipt.mac,local_mac)||
                   !q.pair.coherent(ctx.key,q.seq,q.ack,GetTickCount64())||q.pair.observer.receipt.actor==ctx.self){
                    stop_once();return 74;
                }
                ctx.proof_=q.pair;ctx.have_proof_=true;ctx.effective_seq_=q.seq;
            }
            seq=q.seq;ctx.effective_until=proposal;pending=proposal=0;have_own_proposal=false;
            if(!work.committed(ctx)){
                // A failed local grant must never release another frame.
                // Keep the authenticated role available for STOP cleanup.
                if(!cancel_renewal())return 73;
                continue;
            }
        }else if(q.cmd==Cmd::claim&&recovery_bound&&role==0&&!claimed){
            // If a grant proposal failed before owner RELEASE, the old actual
            // owner still owns cleanup. A STOP carries at most one newer
            // proposal ID, never installs its deadline in the child.
            claimed=true;claimed_stop=q.stop;claimed_seq=q.seq;claimed_ack=q.ack;purpose=Purpose::restore;
        }else if(q.cmd==Cmd::recover&&recovery_bound&&!restored&&(role==2||(role==0&&claimed&&
                    q.stop==claimed_stop&&q.seq==claimed_seq&&q.ack==claimed_ack))){
            restored=true;restored_seq=q.seq;restored_ack=q.ack;restored_stop=q.stop;purpose=Purpose::restore;
        }else if(q.cmd==Cmd::finalize&&role==0&&recovery_bound&&restored&&!finalized&&have_local_recovery&&
                 q.seq==restored_seq&&q.ack==restored_ack&&q.stop==restored_stop){
            auto own=q.recovery.owner;auto own_mac=own.receipt.mac;
            if(own!=local_recovery||!seal_receipt(own,secret,Cmd::recover)||!same_mac(own.receipt.mac,own_mac)||
               !q.recovery.coherent(ctx.key,q.seq,q.ack,q.stop,GetTickCount64()))return 77;
            finalized=true;ctx.recovery_=q.recovery;ctx.finalizing_=true;ctx.recovery_deadline_=absolute_recovery_until(q.stop,GetTickCount64());
            const bool ok=work.finalize(ctx);ctx.finalizing_=false;
            if(!ok||!absolute_recovery_until(q.stop,GetTickCount64()))return 78;
            purpose=Purpose::restore;
        }else if(q.cmd==Cmd::verify_final&&role==2&&recovery_bound&&restored&&!verified_final&&
                 q.seq==restored_seq&&q.ack==restored_ack&&q.stop==restored_stop){
            verified_final=true;purpose=Purpose::restore;
        }else{stop_once();return 70;}
        auto begin=GetTickCount64();
        ctx.recovery_deadline_=purpose==Purpose::restore?absolute_recovery_until(q.stop,begin):0;
        if(purpose==Purpose::restore&&!ctx.recovery_deadline_)return 79;
        auto sample=work.sample(ctx,q.cmd,purpose);auto now=GetTickCount64();ctx.recovery_deadline_=0;
        const bool invalid=!sample||!sample->healthy||!nonzero(sample->observed)||
                           sample->sample_ms<begin||sample->sample_ms>now;
        // A failed/slow GET is not process death. Invalidate the renewal,
        // signal STOP, then require a separate, fresh CLAIM on this process.
        // Never reuse a missing sample as evidence of a recoverable state.
        if(purpose==Purpose::renew&&(ctx.cancelled()||invalid||now-begin>max_sample_age_ms)){
            if(!cancel_renewal())return 73;
            continue;
        }
        if(invalid||(purpose==Purpose::restore&&(!absolute_recovery_until(q.stop,now)||
           now-sample->sample_ms>max_sample_age_ms))){stop_once();return 71;}
        SignedSample r{{ctx.key,ctx.self,Role(role),purpose,q.seq,q.ack,sample->sample_ms,q.stop,true,sample->observed,{}},
                       {sample->phase,sample->target,sample->phase_epoch}};
        if(purpose==Purpose::renew&&role==0&&q.cmd!=Cmd::release&&!r.phase.valid(ctx.key)){stop_once();return 75;}
        if(purpose==Purpose::renew&&role==2&&!r.phase.valid(ctx.key)){stop_once();return 75;}
        if(!seal_receipt(r,secret,q.cmd)){stop_once();return 72;}
        if(role==0&&q.cmd==Cmd::proposal_ack){own_proposal=r;have_own_proposal=true;}
        if(role==0&&q.cmd==Cmd::recover){local_recovery=r;have_local_recovery=true;}
        box->reply=r;MemoryBarrier();InterlockedExchange(&box->state,2);
        if(!SetEvent(response)){stop_once();return 73;}
    }
}
struct Endpoint {
    old::Handle mapping,request,response;old::LaunchedRole proc;Mailbox* box{};
    Actor actor{};Key key{};Digest secret{};unsigned index{};
    Receipt latest{};SignedSample latest_sample{};Cmd last_cmd{};bool have_receipt{};
    Endpoint()=default;Endpoint(const Endpoint&)=delete;Endpoint& operator=(const Endpoint&)=delete;
    ~Endpoint(){if(box)UnmapViewOfFile(box);SecureZeroMemory(secret.data(),secret.size());}
    bool start(unsigned role,const Key& k,const Digest& image,const std::wstring& path,
               HANDLE end_evt,HANDLE stop_evt,HANDLE parent,const p1trial::ChildHandles* trial=nullptr){
        if(box||role>3)return false;
        index=role;key=k;
        mapping=old::Handle(CreateFileMappingW(INVALID_HANDLE_VALUE,nullptr,PAGE_READWRITE,0,sizeof(Mailbox),nullptr));
        request=old::Handle(CreateEventW(nullptr,FALSE,FALSE,nullptr));response=old::Handle(CreateEventW(nullptr,FALSE,FALSE,nullptr));
        if(!mapping.ok()||!request.ok()||!response.ok())return false;
        box=static_cast<Mailbox*>(MapViewOfFile(mapping.h,FILE_MAP_ALL_ACCESS,0,0,sizeof(Mailbox)));if(!box)return false;
        *box=Mailbox{};box->magic=0x50314258;box->key=key;box->issuer=to_actor(old::current_identity(),image);
        if(!old::random_secret(secret))return false;box->secret=secret;
        std::vector<HANDLE> handles{mapping.h,request.h,response.h,end_evt,stop_evt,parent};
        std::wstring args=std::wstring(trial?L"--p1-native-trial-role ":L"--p1-native-shadow-role ")+std::to_wstring(role);
        for(auto h:handles)args+=L" "+old::handle_argument(h);
        args+=trial?L" explicit-single-trial":L" shadow-disarmed";
        if(trial){
            if(role!=0||!trial->valid())return false;
            args+=L" trial-channels-v1";
            for(auto h:trial->all()){
                if(std::find(handles.begin(),handles.end(),h)!=handles.end())return false;
                handles.push_back(h);args+=L" "+old::handle_argument(h);
            }
        }
        if(!old::launch_suspended(path,args,handles,proc))return false;
        actor=to_actor(proc.actor,image);box->actor=actor;MemoryBarrier();
        return ResumeThread(proc.thread.h)!=DWORD(-1);
    }
    bool live()const noexcept{
        return proc.process.ok()&&actual_process(proc.process.h,actor)&&old::same_image(proc.process.h)&&
               WaitForSingleObject(proc.process.h,0)==WAIT_TIMEOUT;
    }
    bool verify(const Receipt& receipt)const noexcept {
        try{if(!live()||!have_receipt||receipt!=latest||receipt.actor!=actor||receipt.key!=key||
               size_t(receipt.role)!=index)return false;
            auto copy=latest_sample;return seal_receipt(copy,secret,last_cmd)&&same_mac(copy.receipt.mac,receipt.mac);
        }catch(...){return false;}
    }
    struct Pending { Cmd cmd{}; uint64_t seq{},ack{},stop_word{},absolute{}; };
    bool send(Cmd cmd,uint64_t seq,uint64_t ack,uint64_t stop_word,Pending& pending,const PhaseProof& pair={},const RecoveryProof& recovery={}){
        if(!box||!live()||InterlockedCompareExchange(&box->state,0,0)!=0)return false;
        const bool recovery_call=cmd==Cmd::claim||cmd==Cmd::recover||cmd==Cmd::finalize||cmd==Cmd::verify_final;
        const auto absolute=recovery_call?absolute_recovery_until(stop_word,GetTickCount64()):GetTickCount64()+800;
        if(!absolute)return false;
        Request q{key,index,cmd,seq,ack,stop_word,pair,recovery,{}};
        if(!seal_request(q,secret))return false;
        box->request=q;MemoryBarrier();InterlockedExchange(&box->state,1);
        if(!SetEvent(request.h))return false;
        pending={cmd,seq,ack,stop_word,absolute};
        return true;
    }
    bool collect(const Pending& pending,Receipt& out){
        const auto [cmd,seq,ack,stop_word,absolute]=pending;
        HANDLE handles[]{response.h,proc.process.h};
        const auto now=GetTickCount64();
        if(now>=absolute||WaitForMultipleObjects(2,handles,FALSE,DWORD(absolute-now))!=WAIT_OBJECT_0)return false;
        if(InterlockedCompareExchange(&box->state,0,3)==3)return false;
        if(InterlockedCompareExchange(&box->state,2,2)!=2)return false;
        if(GetTickCount64()>=absolute){InterlockedExchange(&box->state,0);return false;}
        MemoryBarrier();latest_sample=box->reply;out=latest_sample.receipt;InterlockedExchange(&box->state,0);
        latest=out;last_cmd=cmd;have_receipt=true;
        return verify(out)&&out.seq==seq&&out.ack_until==ack&&out.stop_word==stop_word;
    }
    // A timed-out renewal may still own the mailbox. Consume its completion
    // without trusting it, within the original absolute STOP recovery budget.
    bool drain_cancelled(uint64_t sw){
        if(!box)return false;
        if(!InterlockedCompareExchange(&box->state,0,0))return true;
        auto now=GetTickCount64(),until=absolute_recovery_until(sw,now);
        if(!until||until<=now)return false;
        HANDLE waits[]{response.h,proc.process.h};
        if(WaitForMultipleObjects(2,waits,FALSE,DWORD(until-now))!=WAIT_OBJECT_0)return false;
        auto state=InterlockedCompareExchange(&box->state,0,0);
        if(state!=2&&state!=3)return false;
        InterlockedExchange(&box->state,0);return true;
    }
    bool call(Cmd cmd,uint64_t seq,uint64_t ack,uint64_t stop_word,Receipt& out,const PhaseProof& pair={},const RecoveryProof& recovery={}){
        Pending pending{};
        return send(cmd,seq,ack,stop_word,pending,pair,recovery)&&collect(pending,out);
    }
};
class Group final:public Auth {
    std::array<Endpoint,4> roles_;
    old::Handle end_,urgent_,stop_,parent_;
    Binding binding_{};
    p1trial::Channels* trial_=nullptr;
    const NativeClock& clock_;
    bool started_{},failed_{};
    std::atomic<uint64_t> committed_until_{0};
    DisplayPhase last_phase_{DisplayPhase::unknown};
public:
    explicit Group(const NativeClock& clock):clock_(clock){}
    Group(const Group&)=delete;Group& operator=(const Group&)=delete;
    ~Group(){shutdown();}
    // Non-reentrant. In production candidate the approved image digest must
    // come from existing signed/pinned build lock, never from self-check alone.
    std::optional<Binding> start(const Key& key,const Digest& expected_image,uint64_t budget_ms,p1trial::Channels* trial=nullptr){
        if(started_||failed_||!key.valid()||!nonzero(expected_image)||!budget_ms||budget_ms>max_session_ms||
           image_hash()!=expected_image||(trial&&budget_ms>p1trial::hard_cap_ms))return {};
        end_=old::Handle(CreateEventW(nullptr,TRUE,FALSE,nullptr));urgent_=old::Handle(CreateEventW(nullptr,TRUE,FALSE,nullptr));
        stop_=old::Handle(CreateEventW(nullptr,TRUE,FALSE,nullptr));
        if(!end_.ok()||!urgent_.ok()||!stop_.ok()||
           !DuplicateHandle(GetCurrentProcess(),GetCurrentProcess(),GetCurrentProcess(),&parent_.h,
             SYNCHRONIZE|PROCESS_QUERY_LIMITED_INFORMATION,FALSE,0)){failed_=true;return {};}
        trial_=trial;
        auto launch=[&](unsigned i,const p1trial::ChildHandles* extra=nullptr){
            return roles_[i].start(i,key,expected_image,self_path(),end_.h,stop_.h,parent_.h,extra);};
        if(trial_){
            // Retain verified observer before starting owner. Other roles do
            // not inherit any of the private control/authorization handles.
            for(unsigned i=1;i<4;++i)if(!launch(i)){failed_=true;shutdown();return {};}
            if(!trial_->attach_owner(urgent_.h,roles_[2].proc.process.h)){failed_=true;shutdown();return {};}
            auto child=trial_->child();
            if(!launch(0,&child)||!trial_->handoff()){failed_=true;shutdown();return {};}
        }else for(unsigned i=0;i<4;++i)if(!launch(i)){failed_=true;shutdown();return {};}
        const auto now=clock_.now_ms();
        binding_={key,roles_[0].actor,roles_[1].actor,roles_[2].actor,roles_[3].actor,now,now+budget_ms};
        started_=binding_.valid();if(!started_){failed_=true;shutdown();return {};}
        return binding_;
    }
    // Caller must have validated its external one-shot approval/consumed
    // record before freezing. The manifest itself does NOT confer authority.
    bool freeze_trial(const Digest& cohort,const std::wstring& leaf,const std::string& endpoint,const p1app::Media& media,const Digest& identity){
        if(!trial_||!started_||failed_||trial_->frozen())return false;
        auto m=p1trial::make_manifest(binding_,to_actor(old::current_identity(),binding_.owner.image),
             cohort,leaf,endpoint,media,identity,roles_[0].secret,clock_.now_ms());
        if(!m||!trial_->freeze(*m)){failed_=true;SetEvent(stop_.h);return false;}
        return true;
    }
    bool trial_fault()const noexcept{return trial_&&urgent_event_ready(trial_->fault_wait());}
    bool live(const Actor& a)const noexcept override{
        for(auto& r:roles_)if(r.actor==a)return r.live();
        return false;
    }
    bool verify(const Receipt& q)const noexcept override{
        const auto i=size_t(q.role);return i<roles_.size()&&roles_[i].verify(q);
    }
    bool original_caller(const Actor& a,const Key& k,uint64_t sw)const noexcept override{
        auto& owner=roles_[0];const auto& r=owner.latest;
        return owner.last_cmd==Cmd::claim&&r.actor==a&&r.key==k&&r.stop_word==sw&&r.purpose==Purpose::restore&&owner.verify(r);
    }
    HANDLE urgent_handle()const noexcept{return urgent_.h;} // no handle from ordinary text input
    HANDLE stop_handle()const noexcept{return stop_.h;}
    NativeWaits waits()const noexcept{return {urgent_.h,roles_[0].proc.process.h,roles_[1].proc.process.h,roles_[2].proc.process.h,roles_[3].proc.process.h};}
    void stop(Lease& l,Stop why)noexcept{
        l.urgent_stop(why,clock_.now_ms());if(stop_.ok())SetEvent(stop_.h);
    }
    // ACK/COMMIT handshake is intentionally separate from media controls.
    bool exchange(Cmd cmd,uint64_t seq,uint64_t ack,Renewal& out){
        Receipt watch{};
        Receipt* rows[]{&out.owner,&out.controller,&out.observer,&watch};
        // Independent processes sample the same observation window. Keep
        // the original deadline per request and drain every dispatched reply
        // before recovery, even if a peer fails. COMMIT/RELEASE stay ordered.
        std::array<Endpoint::Pending,4> pending{};
        size_t sent=0;
        for(;sent<roles_.size();++sent)
            if(!roles_[sent].send(cmd,seq,ack,0,pending[sent]))break;
        bool ok=sent==roles_.size();
        startup_role=ok?-1:int(sent);
        for(size_t i=0;i<sent;++i){
            if(!roles_[i].collect(pending[i],*rows[i])){
                if(ok)startup_role=int(i);
                ok=false;
            }
        }
        return ok;
    }
    // The only allowed public Host gate for this transport. Lease alone has
    // acknowledged a proposal before each child has observed COMMIT.
    PublicState current_public_state(const Lease& l)const noexcept {
        auto s=l.current_public_state(clock_.now_ms(),binding_.owner,binding_.key.target);
        auto local=committed_until_.load();s.lease_until=std::min(s.lease_until,local);
        s.admitted=s.admitted&&local&&clock_.now_ms()<local&&!urgent_event_ready(stop_.h)&&!urgent_event_ready(urgent_.h)&&!trial_fault();
        s.cancelled=!s.admitted;return s;
    }
    bool cancelled(const Lease& l)const noexcept{return current_public_state(l).cancelled;}
    const char* startup_stage="initialize";
    int startup_role=-1;
    bool wait_initialized(){
        if(!started_||failed_)return false;
        const auto until=binding_.start_ms+bootstrap_ms;
        for(size_t i=0;i<roles_.size();++i){
            startup_role=int(i);
            auto& r=roles_[i];
            for(;;){
                if(clock_.now_ms()>=until||urgent_event_ready(stop_.h)||urgent_event_ready(urgent_.h)||
                   trial_fault()||WaitForSingleObject(r.proc.process.h,0)!=WAIT_TIMEOUT)return false;
                if(InterlockedCompareExchange(&r.box->ready,0,0)==1)break;
                Sleep(5);
            }
        }
        startup_role=-1;
        return true;
    }
    bool cycle(Lease& l,bool first,bool prepare=false,bool hold_startup=false){
        if(trial_&&(!trial_->frozen()||trial_fault())){stop(l,Stop::backend);return false;}
        if(!started_||failed_||l.stop_word()||urgent_event_ready(stop_.h)||urgent_event_ready(urgent_.h)){
            stop(l,Stop::user);return false;
        }
        auto fail=[&](Stop s){failed_=true;stop(l,s);return false;};
        if(first&&!wait_initialized())return fail(Stop::health);
        startup_stage="challenge";
        Renewal r{};const auto seq=first?1:l.seq_for_transport()+1,ack=first?0:l.until_for_transport();
        if(!exchange(Cmd::challenge,seq,ack,r)||urgent_event_ready(stop_.h)||urgent_event_ready(urgent_.h)||trial_fault())return fail(Stop::health);
        startup_stage="phase";
        const auto owner_challenge=roles_[0].latest_sample,observer_challenge=roles_[2].latest_sample;
        if(!owner_challenge.phase.valid(binding_.key)||owner_challenge.phase!=observer_challenge.phase||
           owner_challenge.receipt.observed_state!=observer_challenge.receipt.observed_state||
           (owner_challenge.phase.phase==DisplayPhase::origin&&owner_challenge.receipt.observed_state!=binding_.key.baseline))return fail(Stop::health);
        startup_stage=first?"arm":"renew";
        if((prepare&&(first||!trial_||owner_challenge.phase.phase!=DisplayPhase::origin))||
           (hold_startup&&(first||prepare||!trial_)))return fail(Stop::protocol);
        if(!(first?l.arm(clock_.now_ms(),r,*this):l.renew(clock_.now_ms(),r,*this,prepare,hold_startup)))return fail(Stop::health);
        const auto proposed=l.until_for_transport();
        startup_stage="proposal";
        if(!exchange(Cmd::proposal_ack,seq,proposed,r)||urgent_event_ready(stop_.h)||urgent_event_ready(urgent_.h)||!l.acknowledge_grant(clock_.now_ms(),r,*this))
            return fail(Stop::health);
        const auto own_proposal=roles_[0].latest_sample;const auto observer_proposal=roles_[2].latest_sample;
        const PhaseProof proposed_pair{own_proposal,observer_proposal};
        startup_stage="commit";
        if(!proposed_pair.coherent(binding_.key,seq,proposed,clock_.now_ms())||
           !same_phase_sample(owner_challenge,own_proposal)||!same_phase_sample(observer_challenge,observer_proposal))return fail(Stop::health);
        // Child owns only its actual COMMIT; watchdog and owner continue to
        // enforce the previous local expiry until this authenticated message.
        Receipt ctrl{},obs{},watch{},owner{};
        if(!roles_[1].call(Cmd::commit,seq,proposed,0,ctrl)||!roles_[2].call(Cmd::commit,seq,proposed,0,obs)||
           !roles_[3].call(Cmd::commit,seq,proposed,0,watch)||urgent_event_ready(stop_.h)||urgent_event_ready(urgent_.h))
            return fail(Stop::health);
        startup_stage="pair";
        const PhaseProof pair{own_proposal,roles_[2].latest_sample};
        const auto current=pair.owner.phase.phase;
        const bool next_phase=(last_phase_==DisplayPhase::unknown&&current==DisplayPhase::origin)||
            current==last_phase_||uint8_t(current)==uint8_t(last_phase_)+1;
        if(!next_phase||!pair.coherent(binding_.key,seq,proposed,clock_.now_ms())||
           !same_phase_sample(observer_proposal,pair.observer))return fail(Stop::health);
        const auto pair_sha=pair_digest(pair);
        if(!nonzero(pair_sha)||!l.authorize_owner_release(clock_.now_ms(),committed_until_.load(),ctrl,obs,watch,*this,
              pair_sha,pair.owner.phase.epoch,pair.owner.receipt.sample_ms,uint8_t(current)))return fail(Stop::health);
        // Owner is always LAST, after durable actual commit receipts of all
        // other roles. Its work callback cannot observe new authority earlier.
        startup_stage="release";
        if(urgent_event_ready(stop_.h)||urgent_event_ready(urgent_.h)||!pair.coherent(binding_.key,seq,proposed,clock_.now_ms())||!roles_[0].call(Cmd::release,seq,proposed,0,owner,pair)||
           urgent_event_ready(stop_.h)||urgent_event_ready(urgent_.h)||trial_fault())return fail(Stop::health);
        last_phase_=current;committed_until_.store(proposed);return current_public_state(l).admitted;
    }
    Stop watch(Lease& l)noexcept{
        auto w=waits();auto signal=[&](Stop why){stop(l,why);return why;};
        if(!verified_waits(w,binding_,*this))return signal(Stop::protocol);
        HANDLE handles[]{urgent_.h,stop_.h,w.owner,w.controller,w.observer,w.watchdog,trial_?trial_->fault_wait():nullptr};
        for(;;){
            auto state=current_public_state(l);
            if(state.phase==Phase::exact||state.phase==Phase::unknown||state.phase==Phase::refused)return state.reason;
            if(state.cancelled){
                auto d=committed_until_.load();
                return signal(urgent_event_ready(urgent_.h)?Stop::user:
                    (d&&clock_.now_ms()>=d)?Stop::expired:
                    state.reason!=Stop::none?state.reason:Stop::backend);
            }
            const auto r=WaitForMultipleObjects(trial_?7:6,handles,FALSE,50);
            switch(r){
                case WAIT_OBJECT_0:return signal(Stop::user);
                case WAIT_OBJECT_0+1:{
                    auto d=committed_until_.load();
                    return signal(d&&clock_.now_ms()>=d?Stop::expired:Stop::backend);
                }
                case WAIT_OBJECT_0+2:return signal(Stop::owner_dead);
                case WAIT_OBJECT_0+3:return signal(Stop::controller_dead);
                case WAIT_OBJECT_0+4:return signal(Stop::observer_dead);
                case WAIT_OBJECT_0+5:return signal(Stop::watchdog_dead);
                case WAIT_OBJECT_0+6:return signal(Stop::backend);
                case WAIT_TIMEOUT:break;
                default:return signal(Stop::protocol);
            }
        }
    }
    const char* restore_stage="poll";
    bool restore(Lease& l){
        // This requests only the existing original owner after an authenticated
        // claim. No fallback to a replacement child or supervisor setter.
        l.poll(clock_.now_ms(),*this);
        if(l.phase()!=Phase::stopping||!l.stop_word()||!stop_.ok())return false;
        SetEvent(stop_.h);
        Receipt c{};auto seq=l.seq_for_transport(),deadline=l.until_for_transport(),sw=l.stop_word();
        restore_stage="claim";
        if(!roles_[0].drain_cancelled(sw)||!roles_[0].call(Cmd::claim,seq,deadline,sw,c)||
           !l.claim_restore(clock_.now_ms(),binding_.owner,*this)){l.finish_unknown(clock_.now_ms());return false;}
        Restoration first{};
        restore_stage="owner";
        if(!roles_[0].call(Cmd::recover,seq,deadline,sw,first.owner)){l.finish_unknown(clock_.now_ms());return false;}
        restore_stage="observer";
        if(!roles_[2].drain_cancelled(sw)||!roles_[2].call(Cmd::recover,seq,deadline,sw,first.observer)){l.finish_unknown(clock_.now_ms());return false;}
        restore_stage="pair";
        const RecoveryProof proof{roles_[0].latest_sample,roles_[2].latest_sample};
        const auto digest=recovery_digest(proof);
        if(!proof.coherent(binding_.key,seq,deadline,sw,clock_.now_ms())||!nonzero(digest)||
           !l.authorize_finalize(clock_.now_ms(),first,*this,digest)||
           !proof.coherent(binding_.key,seq,deadline,sw,clock_.now_ms())){l.finish_unknown(clock_.now_ms());return false;}
        // Only original owner receives the authenticated first dual proof.
        // Final readback arrives after its explicit teardown callback, followed
        // by fresh independent observer read. No replay or fallback setters.
        restore_stage="finalize";
        Restoration final{};
        if(!roles_[0].call(Cmd::finalize,seq,deadline,sw,final.owner,{},proof)||
           !roles_[2].call(Cmd::verify_final,seq,deadline,sw,final.observer)){l.finish_unknown(clock_.now_ms());return false;}
        const RecoveryProof final_pair{roles_[0].latest_sample,roles_[2].latest_sample};
        if(!final_pair.coherent(binding_.key,seq,deadline,sw,clock_.now_ms())){l.finish_unknown(clock_.now_ms());return false;}
        restore_stage="verify";
        const bool exact=l.finish_finalized(clock_.now_ms(),final,*this);
        if(exact)restore_stage="complete";
        return exact;
    }
    void shutdown()noexcept{
        if(end_.ok())SetEvent(end_.h);
        // Only our mock roles, bounded join; no TerminateProcess fallback.
        for(auto& r:roles_)if(r.proc.process.ok())WaitForSingleObject(r.proc.process.h,1500);
    }
};
} // namespace tvled_p1::supervision::native
