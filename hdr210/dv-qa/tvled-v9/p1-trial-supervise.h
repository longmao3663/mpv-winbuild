// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "p1-trial-scheduler.h"
#include "p1-onetrial-folder.h"
#include "p1-supervisor-native-transport.h"
#include <filesystem>
#include <thread>
#include <cstdio>
namespace p1trial {
namespace native=tvled_p1::supervision::native;
struct Scope {
 sv::Key key{};sv::Digest pinned_image{},cohort{};std::wstring preapproved_leaf;std::string endpoint;p1app::Media media{};sv::Digest media_identity{};
 bool valid()const {
  return key.valid()&&sv::nonzero(pinned_image)&&sv::nonzero(cohort)&&leaf_ok(preapproved_leaf)&&
   preapproved_leaf==L"p1-hdmi-"+nonce_hex(key.nonce)&&exact_endpoint(endpoint)==endpoint&&!endpoint.empty()&&media.valid()&&sv::nonzero(media_identity);
 }
};
// All methods except the two artifact/consent checks must be nonblocking.
// A separately locked, authenticated UI launcher must provide this interface.
// No direct argv flag or self-hash authorizes a run.
struct Outer {
 virtual bool confirm_native_default_no(const Scope&)=0;
 virtual bool bound_to_original_app(const Scope&)=0;
 virtual bool accept_consumption(const Scope&,const sv::Binding&)=0;
 virtual bool reserve_control(HANDLE owner_command_write,HANDLE owner_reply_read,HANDLE urgent,HANDLE owner_fault)=0;
 virtual void release_control()noexcept=0;
 virtual bool interrupted()const noexcept=0;
  virtual bool publish_admission(){return false;}
 virtual bool publish_first_present(uint64_t){return false;}
 virtual bool publish_recovery(bool,bool,bool,bool,bool){return false;}
 virtual ~Outer()=default;
};
inline std::optional<bool> path_exists(const std::filesystem::path& p)noexcept{
 auto a=GetFileAttributesW(p.c_str());if(a!=INVALID_FILE_ATTRIBUTES)return true;
 auto e=GetLastError();return e==ERROR_FILE_NOT_FOUND||e==ERROR_PATH_NOT_FOUND?std::optional<bool>(false):std::nullopt;
}
inline bool clear_global_pending(const std::filesystem::path& root,const sv::Key& key)noexcept{
 return root==std::filesystem::path(approved_root)&&!unresolved_playback_journal(key.target,key.baseline);
}
struct Outcome{int code=65;bool original_release=false,restored_exact=false,owner_reported_first_flip=false;unsigned cycles=0;};
inline Outcome supervise(const Scope& q,Outer& outer)noexcept{try{
 Outcome result;const auto root=std::filesystem::path(approved_root);
 if(!q.valid()||!outer.bound_to_original_app(q)||!clear_global_pending(root,q.key)||!empty((root/q.preapproved_leaf).wstring()))return result;
 // An independent correctly pinned GUI has already asked. Native consent is
 // default No. Repeat both identity and read-only evidence afterwards.
 if(!outer.confirm_native_default_no(q)||!outer.bound_to_original_app(q)||outer.interrupted())return result;
 native::old::Handle monopoly(CreateMutexW(nullptr,TRUE,L"Local\\YUPlayer-P1-Kodi-TVLED-OneTrial-v1"));
 if(!monopoly.ok()||GetLastError()==ERROR_ALREADY_EXISTS||!clear_global_pending(root,q.key))return result;
 p1kodi_get::Reading r{};if(!p1kodi_get::fresh_ordinary(r)||r.target!=q.key.target||r.state!=q.key.baseline||
   p1kodi_get::classify_hdr_origin().phase!=p1kodi_get::Observed::origin)return result;
 sv::NativeClock clock;Channels channels;if(!channels.prepare())return result;
 native::Group group(clock);auto b=group.start(q.key,q.pinned_image,first_trial_ms,&channels);if(!b)return result;
 Files files;if(!open_once(files,root.wstring(),q.preapproved_leaf,*b,q.cohort,[&](const auto& bound,const auto&,const auto&){
   return !outer.interrupted()&&outer.bound_to_original_app(q)&&outer.accept_consumption(q,bound);
 }))return result;
 const auto run_path=root/q.preapproved_leaf;
 // Failure-only diagnostics have no authority and never replace recovery evidence.
 auto startup_failure=[&](const char* stage,int role=-1) noexcept {
   try{
    const auto file=run_path/L"p1-startup-failure.log";
    char line[192]{};
    const auto n=std::snprintf(line,sizeof line,"stage=%s role=%d elapsed_ms=%llu\n",
        stage,role,static_cast<unsigned long long>(clock.now_ms()-b->start_ms));
    if(n<=0||size_t(n)>=sizeof line)return;
    native::old::Handle h(CreateFileW(file.c_str(),GENERIC_WRITE,FILE_SHARE_READ,nullptr,
        CREATE_NEW,FILE_ATTRIBUTE_NORMAL|FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
    DWORD bytes{};if(h.ok())WriteFile(h.h,line,DWORD(n),&bytes,nullptr);
   }catch(...){}
 };
 sv::FileJournal journal;if(!journal.create_new((run_path/L"p1-lease-v2.log").c_str())){startup_failure("journal");return result;}
 if(!group.freeze_trial(q.cohort,q.preapproved_leaf,q.endpoint,q.media,q.media_identity)){startup_failure("manifest");return result;}
 if(outer.interrupted()){startup_failure("interrupted");return result;}
 if(!outer.reserve_control(channels.command_write(),channels.reply_read(),group.urgent_handle(),channels.fault_wait())){startup_failure("control");return result;}
 struct BridgeCleanup{Outer& o;~BridgeCleanup(){o.release_control();}} cleanup{outer};
 sv::Lease lease(*b,journal,clock);
 // Spawn a priority abort observer independent of ordinary UI/driver traffic.
 // It does NOT call native SET, consume another control message, or extend a grant.
 std::atomic<bool> done{false};std::thread outer_watch([&]{while(!done.load()){
   if(outer.interrupted()){SetEvent(group.urgent_handle());return;}Sleep(5);
 }});
 struct ThreadCleanup{std::atomic<bool>& done;std::thread& t;~ThreadCleanup(){done=true;if(t.joinable())t.join();}} watchguard{done,outer_watch};
 if(!group.cycle(lease,true)){group.stop(lease,sv::Stop::health);result.code=68;
   result.restored_exact=group.restore(lease);startup_failure(group.startup_stage,group.startup_role);return result;}
 result.original_release=true;result.cycles=1;if(!outer.publish_admission())group.stop(lease,sv::Stop::protocol);std::thread watchdog([&]{group.watch(lease);});
 struct WatchCleanup {native::Group& g;sv::Lease& l;std::thread&t;~WatchCleanup(){g.stop(l,sv::Stop::backend);if(t.joinable())t.join();}} watcher{group,lease,watchdog};
 Settle settle;bool prep_issued=false;char settle_failure[96]{};auto reason=sv::Stop::expired;const auto marker=run_path/L"p1-owner-entry-1.marker";
 while(clock.now_ms()<b->hard_until){
  if(outer.interrupted()||group.cancelled(lease)){reason=outer.interrupted()?sv::Stop::user:sv::Stop::backend;break;}
  const auto due=renewal_due(lease.last_commit_for_transport(),clock.now_ms(),group.current_public_state(lease).lease_until);
  if(due==Next::stop){reason=sv::Stop::expired;break;}
  if(due==Next::wait_without_renew){Sleep(8);continue;}
  if(!result.owner_reported_first_flip){auto first=path_exists(run_path/L"p1-first-film-present.marker");if(!first){reason=sv::Stop::journal;break;}
    if(*first){result.owner_reported_first_flip=true;if(!outer.publish_first_present(1)){reason=sv::Stop::protocol;break;}}}
  // Once live, the authenticated owner and independent observer both
  // verify the exact tagged state on every cycle. Avoid a third serial DRS
  // query delaying their time-sensitive samples.
  if(result.owner_reported_first_flip){
    if(!group.cycle(lease,false)){reason=sv::Stop::health;break;}
    ++result.cycles;continue;
  }
  auto prep=path_exists(marker),en=path_exists(run_path/L"p1-owner-entry-3.marker");if(!prep||!en){reason=sv::Stop::journal;break;}
  auto intent=path_exists(run_path/L"p1-owner-entry-0.marker");
  if(!intent){reason=sv::Stop::journal;break;}
  const bool request_prep=*intent&&!*prep&&!prep_issued;
  auto read=p1kodi_get::classify_hdr_origin(&q.key.nonce);
  auto s=group.current_public_state(lease);const auto now=clock.now_ms();
  const auto action=settle.observe(now,s.lease_until,*prep,s.cancelled||outer.interrupted(),read.phase,read.transient,*en,prep_issued,read.quality);
  if(action==Next::stop){std::snprintf(settle_failure,sizeof settle_failure,"settle_%s_%s",settle.reason(),read.reason);group.startup_stage=settle_failure;reason=sv::Stop::health;break;}
  if(action==Next::wait_without_renew){Sleep(8);continue;}
  if(!group.cycle(lease,false,request_prep,prep_issued)){reason=sv::Stop::health;break;}
  if(request_prep)prep_issued=true;
  ++result.cycles;
 }
 group.stop(lease,reason);if(watchdog.joinable())watchdog.join();
 const auto failed_stage=group.startup_stage;
 const auto failed_role=group.startup_role;
 result.restored_exact=group.restore(lease);
 if(!result.owner_reported_first_flip||!result.restored_exact){
   char stage[112]{};
   std::snprintf(stage,sizeof stage,"%s_cycle%u_stop%u_recovery_%s",failed_stage,result.cycles,
        unsigned(lease.stop_word()&255),group.restore_stage);
   startup_failure(stage,failed_role);
 }
 if(!result.owner_reported_first_flip&&path_exists(run_path/L"p1-first-film-present.marker").value_or(false)){
  result.owner_reported_first_flip=true;(void)outer.publish_first_present(1);
 }
 const auto owner_handle=group.waits().owner;group.shutdown();
 DWORD owner_code=STILL_ACTIVE;const bool ended=owner_handle&&WaitForSingleObject(owner_handle,0)==WAIT_OBJECT_0;
 const bool normal=ended&&GetExitCodeProcess(owner_handle,&owner_code)&&owner_code==0;
 const bool saved=path_exists(run_path/L"p1-lease-v2.log").value_or(false);
 const auto attempted=path_exists(run_path/L"p1-owner-entry-1.marker");
 const bool tried=attempted.value_or(true);
 if(!attempted||(!tried&&result.owner_reported_first_flip))result.restored_exact=false;
 if(result.restored_exact&&ended&&normal&&saved){
  p1kodi_get::Reading final_state{};
  if(p1kodi_get::fresh_ordinary(final_state)&&final_state.target==q.key.target&&final_state.state==q.key.baseline){
   native::old::Handle marker_file(CreateFileW((run_path/L"p1-recovery-complete.marker").c_str(),
       GENERIC_WRITE,FILE_SHARE_READ,nullptr,CREATE_NEW,FILE_FLAG_WRITE_THROUGH|FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
   if(!marker_file.ok()){result.restored_exact=false;startup_failure("recovery_marker");}
  }else{result.restored_exact=false;startup_failure("final_desktop_readback");}
 }
 const bool status=outer.publish_recovery(result.restored_exact,ended,normal,saved,tried);
 if(!ended||!normal||!saved||!status){result.code=70;return result;}
 // This is the guardian shutdown result. Only first_presented reports
 // movie output. A clean abort before that must not look like a crash.
 result.code=result.restored_exact?0:70;
 return result;
 }catch(...){return {71};}}
}
