// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
// P1 *disarmed* supervisor contract. No native display APIs. The single
// supervisor event-loop is the only writer; urgent_stop() is thread-safe and
// cannot block on journal, ordinary controls or a driver query.
#include <atomic>
#include <array>
#include <algorithm>
#include <cstdint>
#include <limits>
namespace tvled_p1::supervision {
using Digest=std::array<uint8_t,32>;
using Nonce=std::array<uint8_t,16>;
template<class A> bool nonzero(const A& a) noexcept {
    return std::any_of(a.begin(),a.end(),[](auto c){return c!=0;});
}
struct Actor {
    uint64_t pid{},birth{},session{};
    Digest image{};
    bool valid()const noexcept{return pid&&birth&&nonzero(image);}
    bool operator==(const Actor&)const=default;
};
struct Key {
    Nonce nonce{};
    uint64_t run{};
    Digest target{},baseline{},approval{};
    bool valid()const noexcept{return run&&nonzero(nonce)&&nonzero(target)&&nonzero(baseline)&&nonzero(approval);}
    bool operator==(const Key&)const=default;
};
constexpr uint64_t prepare_ms=15000;
constexpr uint64_t ttl_ms=3000, min_renew_ms=250, max_sample_age_ms=1000, bootstrap_ms=5000,
                   // STOP only. Allow Kodi's helper wait, timing revert, the
                   // HDR/WCG waits and both readback pairs under ONE deadline.
                   recovery_ms=20000, max_session_ms=6*60*60*1000ULL,
                   max_clock=(std::numeric_limits<uint64_t>::max()>>8)-max_session_ms-recovery_ms;
struct Binding {
    Key key;
    Actor owner,controller,observer,watchdog;
    uint64_t start_ms{},hard_until{};
    bool valid()const noexcept {
        if(!key.valid()||!start_ms||start_ms>=max_clock||hard_until<=start_ms||
           hard_until-start_ms>max_session_ms)return false;
        const std::array actors{owner,controller,observer,watchdog};
        for(size_t i=0;i<actors.size();++i){
            if(!actors[i].valid()||actors[i].session!=owner.session)return false;
            for(size_t j=0;j<i;++j)if(actors[i].pid==actors[j].pid)return false;
        }
        return true;
    }
};
enum class Role:uint8_t {owner,controller,observer};
enum class Purpose:uint8_t {renew,restore};
enum class Phase:uint8_t {idle,armed,stopping,exact,unknown,refused};
enum class Stop:uint8_t {none,user,pipe_closed,owner_dead,controller_dead,
    observer_dead,watchdog_dead,focus,coverage,backend,protocol,expired,health,
    journal,clock,eof,fullscreen_exit};
struct Receipt {
    Key key;
    Actor actor;
    Role role{};
    Purpose purpose{};
    uint64_t seq{},ack_until{},sample_ms{},stop_word{};
    bool healthy{};
    Digest observed_state{}; // actual output receipt, not a caller preference
    Digest mac{}; // authenticates ALL fields, not supplied by ordinary control URI
    bool operator==(const Receipt&)const=default;
};
struct Renewal {Receipt owner,controller,observer;};
struct Restoration {Receipt owner,observer;};
// Transport adapter MUST authenticate each role via retained OS handle identity
// and a session-secret proof, validating the complete receipt. No implementation
// for native physical dispatch is provided here; fake verifier is test-only.
struct Auth {
    virtual bool live(const Actor&)const noexcept=0;
    virtual bool verify(const Receipt&)const noexcept=0;
    // Bound owner process only (not just someone handing us its PID).
    virtual bool original_caller(const Actor&,const Key&,uint64_t stop_word)const noexcept=0;
    virtual ~Auth()=default;
};
enum class Kind:uint8_t {armed,renewed,stop,claimed,exact,unknown,refused,acknowledged,owner_release,finalize_ready};
struct Record {
    Kind kind{};
    Binding binding{};
    uint64_t seq{},now_ms{},until{},stop_word{};
    Digest owner_state{},observer_state{},phase_pair{};
    uint64_t phase_epoch{},owner_sample_ms{},observer_sample_ms{};
    uint8_t phase_class{};
};
struct Clock {
    // Inject GetTickCount64() in native host or a monotonic mock; never use media PTS.
    virtual uint64_t now_ms()const noexcept=0;
    virtual ~Clock()=default;
};
struct Journal {
    // Must create fresh session path exclusively, append and durably flush
    // before true; any failed write poisons that session. Never remove pending.
    virtual bool append(const Record&)noexcept=0;
    virtual ~Journal()=default;
};
struct PublicState {
    bool admitted{},cancelled{true};
    uint64_t lease_until{};
    Stop reason{Stop::none};
    Phase phase{Phase::idle};
};
class Lease final {
    const Binding b_;
    Journal& j_;
    const Clock& c_;
    // Bound roles/target don't change after construction. Seek generation is a
    // distinct media concern and can never grant/extend this device lease.
    std::atomic<Phase> phase_{Phase::idle};
    std::atomic<uint64_t> until_{0},acked_until_{0},stop_{0};
    std::atomic<bool> claimed_{false};
    uint64_t seq_{},last_ms_{},last_commit_{},release_seq_{};
    bool prepare_used_{},journal_ok_{true},stop_recorded_{false},ack_pending_{false},finalize_ready_{false};
    uint64_t finalize_committed_ms_{},startup_until_{};
    uint64_t effective_or_proposed()const noexcept{auto d=acked_until_.load();return d?d:until_.load();}
    static Stop why(uint64_t word)noexcept{return Stop(word&0xff);}
    static uint64_t stop_time(uint64_t word)noexcept{return word>>8;}
    bool safe_time(uint64_t now)const noexcept{return now>=b_.start_ms&&now<=max_clock;}
    bool record(Kind k,uint64_t now,uint64_t until,Digest os={},Digest ds={},uint64_t proposed=0,
                Digest pair={},uint64_t epoch=0,uint64_t owner_sample=0,uint64_t observer_sample=0,uint8_t phase_class=0)noexcept {
        if(!journal_ok_)return false;
        auto r=Record{k,b_,proposed?proposed:seq_,now,until,stop_.load(),os,ds,pair,epoch,owner_sample,observer_sample,phase_class};
        journal_ok_=j_.append(r);return journal_ok_;
    }
    Stop dead(const Auth& a)const noexcept {
        if(!a.live(b_.owner))return Stop::owner_dead;
        if(!a.live(b_.watchdog))return Stop::watchdog_dead;
        if(!a.live(b_.controller))return Stop::controller_dead;
        if(!a.live(b_.observer))return Stop::observer_dead;
        return Stop::none;
    }
    bool common(const Receipt& r,const Actor& actor,Role role,Purpose purpose,
                uint64_t now,uint64_t sequence,uint64_t ack,uint64_t sw,const Auth& a)const noexcept {
        return r.key==b_.key&&r.actor==actor&&r.role==role&&r.purpose==purpose&&
               r.seq==sequence&&r.ack_until==ack&&r.sample_ms>=last_commit_&&r.sample_ms<=now&&
               now-r.sample_ms<=max_sample_age_ms&&r.stop_word==sw&&r.healthy&&
               nonzero(r.observed_state)&&nonzero(r.mac)&&a.verify(r);
    }
    bool receipts(const Renewal& r,uint64_t now,uint64_t seq,uint64_t ack,const Auth& a)const noexcept {
        return common(r.owner,b_.owner,Role::owner,Purpose::renew,now,seq,ack,0,a)&&
               common(r.controller,b_.controller,Role::controller,Purpose::renew,now,seq,ack,0,a)&&
               common(r.observer,b_.observer,Role::observer,Purpose::renew,now,seq,ack,0,a)&&
               r.observer.observed_state==r.owner.observed_state;
    }
    void unknown(uint64_t now)noexcept {
        auto p=Phase::unknown;phase_.store(p);record(Kind::unknown,now,until_.load());
    }
    void stop_service(uint64_t now,const Auth& a)noexcept {
        if(!stop_.load())return;
        auto p=phase_.load();
        if(p==Phase::exact||p==Phase::unknown||p==Phase::refused)return;
        if(p==Phase::idle){phase_.store(Phase::refused);return;}
        phase_.store(Phase::stopping);
        // No recovery call is made by this service. The original owner can
        // observe/claim its same-session stop asynchronously, even if disk
        // stalls before this log flush. No cross-owner hardware retry.
        if(!stop_recorded_){stop_recorded_=true;record(Kind::stop,now,until_.load());}
        if(!safe_time(now)||!a.live(b_.owner)||now>=stop_time(stop_.load())+recovery_ms)unknown(now);
    }
public:
    static constexpr bool physical_authority=false;
    Lease(Binding binding,Journal& journal,const Clock& clock)noexcept:b_(binding),j_(journal),c_(clock),last_ms_(binding.start_ms),last_commit_(binding.start_ms){}
    Lease(const Lease&)=delete;
    Lease& operator=(const Lease&)=delete;
    // Urgent cancellation is a latch independent of ordinary sequencing;
    // never install a later deadline/clear stop. Clock fault conservatively
    // chooses the immutable start. An expired lease cannot be revived.
    void urgent_stop(Stop reason,uint64_t now)noexcept {
        if(reason==Stop::none)return;
        if(!safe_time(now)){now=b_.start_ms;if(!now||now>max_clock)now=1;reason=Stop::clock;}
        const auto expiry=effective_or_proposed();
        if(expiry&&now>=expiry){now=expiry;reason=Stop::expired;}
        uint64_t expected=0;
        stop_.compare_exchange_strong(expected,(now<<8)|uint8_t(reason));
    }
    uint64_t stop_word()const noexcept{return stop_.load();}
    const Binding& binding()const noexcept{return b_;}
    // Read-only. No heartbeat, journal or driver operations. A caller must
    // recheck immediately before Present, after it, and before making a new
    // device call; this is not a persistent hardware grant.
    PublicState current_public_state(uint64_t now,const Actor& owner,const Digest& target)const noexcept {
        const auto p=phase_.load();const auto d=acked_until_.load();const auto sw=stop_.load();
        bool ok=p==Phase::armed&&safe_time(now)&&!sw&&now<d&&owner==b_.owner&&target==b_.key.target;
        return {ok,!ok,d,sw?why(sw):((d&&now>=d)?Stop::expired:Stop::none),p};
    }
    // For worker decode/IO cancellation, validating the bound actor is done
    // at construction of the owner-scoped Host, not by passing untrusted IDs.
    bool cancelled(uint64_t now)const noexcept{
        return current_public_state(now,b_.owner,b_.key.target).cancelled;
    }
    // All model arm/renew/poll/finish methods run on supervisor event loop,
    // except urgent_stop(), current_public_state(), cancelled(), claim_restore().
    bool arm(uint64_t now,const Renewal& r,const Auth& a)noexcept {
        if(phase_.load()!=Phase::idle||stop_.load())return false;
        // The key.approval must come from a consumed explicit authorization.
        // This class cannot issue one. An unverified model never dispatches.
        if(!b_.valid()||!safe_time(now)||now-b_.start_ms>=bootstrap_ms||
           now>=b_.hard_until||dead(a)!=Stop::none||
           !receipts(r,now,1,0,a)){phase_.store(Phase::refused);return false;}
        seq_=1;const auto d=std::min(now+ttl_ms,b_.hard_until);
        if(!record(Kind::armed,now,d,r.owner.observed_state,r.observer.observed_state)||stop_.load()){
            phase_.store(Phase::refused);return false;
        }
        const auto flushed=c_.now_ms();
        if(flushed<now||flushed>=d||flushed-std::min({r.owner.sample_ms,r.controller.sample_ms,r.observer.sample_ms})>max_sample_age_ms){urgent_stop(Stop::clock,flushed);phase_.store(Phase::refused);record(Kind::refused,flushed,0);return false;}
        last_commit_=last_ms_=flushed;until_.store(d);ack_pending_=true;phase_.store(Phase::armed);
        return !stop_.load();
    }
    void poll(uint64_t now,const Auth& a)noexcept {
        auto p=phase_.load();
        if(p!=Phase::armed&&p!=Phase::stopping)return;
        if(!safe_time(now)||now<last_ms_)urgent_stop(Stop::clock,now);
        else{
            last_ms_=now;
            if(now>=effective_or_proposed())urgent_stop(Stop::expired,now);
            else if(auto d=dead(a);d!=Stop::none)urgent_stop(d,now);
        }
        if(stop_.load())stop_service(now,a);
    }
    bool renew(uint64_t now,const Renewal& r,const Auth& a,bool prepare=false,bool hold_startup=false)noexcept {
        poll(now,a);
        if(phase_.load()!=Phase::armed||stop_.load()||ack_pending_)return false;
        // Early poll doesn't consume or extend; no grant from controls.
        if(now-last_commit_<min_renew_ms)return false;
        if(!receipts(r,now,seq_+1,until_.load(),a)){
            urgent_stop(Stop::health,now);stop_service(now,a);return false;
        }
        // One paired baseline grant covers the full entry through first
        // film Present. Subsequent independently verified startup states
        // renew evidence only, preserving the absolute grant deadline.
        // No transient or failed receipt can extend it; ordinary film
        // renewal returns to the existing 3s deadline after first Present.
        const auto old_deadline=until_.load();
        if(prepare){
            if(hold_startup||prepare_used_||r.owner.observed_state!=b_.key.baseline)return false;
        }else if(hold_startup&&(!prepare_used_||!startup_until_||startup_until_!=old_deadline))return false;
        const auto d=hold_startup?startup_until_:std::min(now+(prepare?prepare_ms:ttl_ms),b_.hard_until);
        // Commit before publish. If an urgent STOP races a flush, STOP wins.
        if(!record(Kind::renewed,now,d,r.owner.observed_state,r.observer.observed_state,seq_+1)){
            urgent_stop(Stop::journal,now);stop_service(now,a);return false;
        }
        const auto flushed=c_.now_ms();
        if(flushed<now||flushed>=old_deadline||flushed>=d||flushed-std::min({r.owner.sample_ms,r.controller.sample_ms,r.observer.sample_ms})>max_sample_age_ms){
            urgent_stop(flushed>=old_deadline?Stop::expired:Stop::clock,flushed);stop_service(flushed,a);return false;
        }
        if(stop_.load()){stop_service(flushed,a);return false;}
        if(prepare){prepare_used_=true;startup_until_=d;}else if(!hold_startup)startup_until_=0;
        ++seq_;last_commit_=last_ms_=flushed;until_.store(d);ack_pending_=true;return !stop_.load();
    }
    // The new deadline is only a proposal until all roles returned a fresh
    // re-authenticated grant receipt. A missing ACK cannot extend the effective
    // lease; workers may continue under the previous acknowledged grant only.
    bool acknowledge_grant(uint64_t now,const Renewal& r,const Auth& a)noexcept {
        poll(now,a);
        if(phase_.load()!=Phase::armed||stop_.load()||!ack_pending_)return false;
        const auto previous=effective_or_proposed(),proposed=until_.load();
        if(!receipts(r,now,seq_,proposed,a)){
            urgent_stop(Stop::protocol,now);stop_service(now,a);return false;
        }
        if(!record(Kind::acknowledged,now,proposed,r.owner.observed_state,r.observer.observed_state)){
            urgent_stop(Stop::journal,now);stop_service(now,a);return false;
        }
        const auto flushed=c_.now_ms();
        if(flushed<now||flushed>=previous||flushed>=proposed||
           flushed-std::min({r.owner.sample_ms,r.controller.sample_ms,r.observer.sample_ms})>max_sample_age_ms){
            urgent_stop(flushed>=previous?Stop::expired:Stop::clock,flushed);stop_service(flushed,a);return false;
        }
        if(stop_.load()){stop_service(flushed,a);return false;}
        ack_pending_=false;last_commit_=last_ms_=flushed;
        acked_until_.store(proposed);return !stop_.load();
    }
    // Native shadow transport: release the owner's local grant only AFTER
    // controller/observer/watchdog actually committed the proposal. This
    // must be durably recorded before sending the separate owner RELEASE.
    // previous_local is the previously released deadline (0 at startup).
    bool authorize_owner_release(uint64_t now,uint64_t previous_local,const Receipt& ctrl,
                                 const Receipt& obs,const Receipt& watch,const Auth& a,
                                 Digest phase_pair={},uint64_t phase_epoch=0,uint64_t owner_sample=0,uint8_t phase_class=0)noexcept {
        poll(now,a);
        const auto deadline=acked_until_.load(),previous=previous_local?previous_local:deadline;
        if(phase_.load()!=Phase::armed||stop_.load()||ack_pending_||release_seq_==seq_||
            !deadline||now>=previous||now>=deadline||
            (previous>deadline&&(!prepare_used_||deadline>now+ttl_ms||previous>now+prepare_ms))||
            !common(ctrl,b_.controller,Role::controller,Purpose::renew,now,seq_,deadline,0,a)||
            !common(obs,b_.observer,Role::observer,Purpose::renew,now,seq_,deadline,0,a)||
            !common(watch,b_.watchdog,Role(3),Purpose::renew,now,seq_,deadline,0,a)){
            urgent_stop(Stop::protocol,now);stop_service(now,a);return false;
        }
        if(nonzero(phase_pair)&&(phase_epoch<1||phase_epoch>3||phase_epoch!=phase_class||
             !owner_sample||owner_sample>now||now-owner_sample>max_sample_age_ms)){
            urgent_stop(Stop::protocol,now);stop_service(now,a);return false;
        }
        if(!record(Kind::owner_release,now,deadline,nonzero(phase_pair)?obs.observed_state:ctrl.observed_state,obs.observed_state,0,
                    phase_pair,phase_epoch,owner_sample,obs.sample_ms,phase_class)){
            urgent_stop(Stop::journal,now);stop_service(now,a);return false;
        }
        const auto flushed=c_.now_ms();
        if(flushed<now||flushed>=previous||flushed>=deadline||
           flushed-std::min({ctrl.sample_ms,obs.sample_ms,watch.sample_ms,owner_sample?owner_sample:ctrl.sample_ms})>max_sample_age_ms){
            urgent_stop(Stop::expired,flushed);stop_service(flushed,a);return false;
        }
        if(stop_.load()){stop_service(flushed,a);return false;}
        release_seq_=seq_;last_commit_=last_ms_=flushed;return true;
    }
    // Same owner once. The stop latch must already be set (independent urgent
    // channel); don't block on the coordinator/journal. No third-party process
    // obtains authority if caller dies. Auth must retain the real owner handle.
    bool claim_restore(uint64_t now,const Actor& who,const Auth& a)noexcept {
        const auto p=phase_.load();const auto sw=stop_.load();
        if((p!=Phase::armed&&p!=Phase::stopping)||!sw||!safe_time(now)||
           now<stop_time(sw)||now>=stop_time(sw)+recovery_ms||who!=b_.owner||!a.live(b_.owner)||!a.original_caller(who,b_.key,sw))return false;
        bool expected=false;
        return claimed_.compare_exchange_strong(expected,true);
    }
    // New native FINALIZE handshake: preserve original owner/independent
    // observer's exact first readback, then durably authorize *one* teardown.
    // No terminal success is emitted here, no new physical authority.
    bool authorize_finalize(uint64_t now,const Restoration& first,const Auth& a,const Digest& pair_sha)noexcept{
        poll(now,a);
        const auto sw=stop_.load(),st=stop_time(sw);
        if(finalize_ready_||phase_.load()!=Phase::stopping||!claimed_.load()||!nonzero(pair_sha)||
           !sw||now<st||now-st>=recovery_ms||
           !common(first.owner,b_.owner,Role::owner,Purpose::restore,now,seq_,until_.load(),sw,a)||
           !common(first.observer,b_.observer,Role::observer,Purpose::restore,now,seq_,until_.load(),sw,a)||
           first.owner.sample_ms<st||first.observer.sample_ms<st||first.owner.observed_state!=b_.key.baseline||
           first.observer.observed_state!=b_.key.baseline){finish_unknown(now);return false;}
        if(!record(Kind::finalize_ready,now,until_.load(),first.owner.observed_state,first.observer.observed_state,0,
                   pair_sha,1,first.owner.sample_ms,first.observer.sample_ms,1)){
            finish_unknown(now);return false;
        }
        auto flushed=c_.now_ms();
        if(flushed<now||flushed-st>=recovery_ms||
           flushed-std::min(first.owner.sample_ms,first.observer.sample_ms)>max_sample_age_ms){
            finish_unknown(flushed);return false;
        }
        finalize_ready_=true;finalize_committed_ms_=flushed;return true;
    }
    bool finish_finalized(uint64_t now,const Restoration& final,const Auth& a)noexcept{
        if(!finalize_ready_||final.owner.sample_ms<finalize_committed_ms_||
           final.observer.sample_ms<finalize_committed_ms_){finish_unknown(now);return false;}
        return finish(now,final,a);
    }
    // "exact" is software readback ONLY. Neither user picture/OSD nor driver
    // recovery can be certified by this contract. Pure recovery owner receipts
    // are independently authenticated whenever observable.
    bool finish(uint64_t now,const Restoration& rr,const Auth& a)noexcept {
        poll(now,a);
        if(phase_.load()!=Phase::stopping||!claimed_.load())return false;
        const auto sw=stop_.load();
        if(!safe_time(now)||!a.live(b_.owner)||!a.live(b_.observer)||
           rr.owner.sample_ms<stop_time(sw)||rr.observer.sample_ms<stop_time(sw)||
           !common(rr.owner,b_.owner,Role::owner,Purpose::restore,now,seq_,until_.load(),sw,a)||
           !common(rr.observer,b_.observer,Role::observer,Purpose::restore,now,seq_,until_.load(),sw,a)||
           rr.owner.observed_state!=b_.key.baseline||rr.observer.observed_state!=b_.key.baseline){
            unknown(now);return false;
        }
        if(!record(Kind::claimed,now,until_.load())||!record(Kind::exact,now,until_.load(),rr.owner.observed_state,rr.observer.observed_state)){
            unknown(now);return false;
        }
        phase_.store(Phase::exact);return true;
    }
    // Native transport cannot obtain one of the required independent recovery
    // receipts. No further attempt is inferred, no replay, no new owner.
    void finish_unknown(uint64_t now)noexcept {
        if(phase_.load()==Phase::stopping&&stop_.load())unknown(now);
    }
    uint64_t last_commit_for_transport()const noexcept{return last_commit_;} // coordinator only
    uint64_t seq_for_transport()const noexcept{return seq_;} // coordinator only
    uint64_t until_for_transport()const noexcept{return until_.load();}
    bool physically_confirmed()const noexcept{return false;}
    Phase phase()const noexcept{return phase_.load();}
};
} // namespace tvled_p1::supervision
