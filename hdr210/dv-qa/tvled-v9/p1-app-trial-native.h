// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "p1-app-trial-wire.h"
#include "p1-trial-supervise.h"
#include <atomic>
#include <thread>
#include <memory>
namespace p1app {
// Only this explicitly inherited endpoint can be considered by the native
// coordinator. A normal CLI or stdout message can never supply this authority.
class AppOuter final:public p1trial::Outer{
 Plan plan_{};TrustedPins trust_{};
 Handle mapping_,parent_,cmd_,reply_,urgent_,status_,app_lock_,native_lock_;
 p1trial::Scope q_{};
 std::atomic<bool> failed_{false},closing_{false};
 std::atomic<HANDLE> inner_urgent_{nullptr},inner_fault_{nullptr};
 std::atomic<bool> stopping_forwarded_{false};
 std::thread commands_,replies_;
 bool confirmed_=false,consumed_=false,lease_reported_=false,present_reported_=false,terminal_=false;
 uint64_t seq_=0;
 AppOuter()=default;
 void fail()noexcept{failed_=true;if(auto event=inner_urgent_.load())SetEvent(event);}
 void relay(HANDLE from,HANDLE to)noexcept{
   while(!closing_){
     DWORD available=0;
     if(!peek(from,available)){if(!closing_)fail();return;}
     if(!available){Sleep(3);continue;}
     char buf[512];DWORD n=0;
     if(!ReadFile(from,buf,std::min<DWORD>(DWORD(sizeof(buf)),available),&n,nullptr)||
        !n||!write_exact(to,buf,n)){if(!closing_)fail();return;}
   }
 }
 void relay_replies(HANDLE from)noexcept{
   std::string line;
   while(!closing_){
     DWORD available=0;if(!peek(from,available)){if(!closing_)fail();return;}
     if(!available){Sleep(3);continue;}
     char bytes[512];DWORD got{};
     if(!ReadFile(from,bytes,std::min<DWORD>(DWORD(sizeof(bytes)),available),&got,nullptr)||!got){if(!closing_)fail();return;}
     for(DWORD i=0;i<got;i++){
       char c=bytes[i];
       if(c=='\n'){
         // Renderer may report stopping and media ACKs, but it cannot report
         // software display restoration: the retained guardian owns END.
         if(!line.starts_with("P1 END ") &&
           (line!="P1 STOPPING"||!stopping_forwarded_.exchange(true))){
           line.push_back('\n');
           if(!write_exact(reply_.h,line.data(),DWORD(line.size()))){if(!closing_)fail();return;}
         }
         line.clear();
       }else if(c<' '||c>'~'||line.size()>=96){fail();return;}
       else line.push_back(c);
     }
   }
 }
 bool terminal_control(bool exact)noexcept{try{
    std::string line;
    if(!stopping_forwarded_.exchange(true))line="P1 STOPPING\n";
    line+=exact?"P1 END EXACT\n":"P1 END UNKNOWN\n";
    bool ok=false;
    std::thread output([&]{ok=write_exact(reply_.h,line.data(),DWORD(line.size()));});
    // Never leave the recovered native guardian blocked on unconsumed UI pipe.
    if(WaitForSingleObject(output.native_handle(),100)!=WAIT_OBJECT_0){
      while(WaitForSingleObject(output.native_handle(),2)==WAIT_TIMEOUT)CancelSynchronousIo(output.native_handle());
    }
    output.join();return ok;
 }catch(...){return false;}}
 bool status_reply(StatusKind kind,uint32_t flags,uint64_t frames=0)noexcept{
   if(terminal_)return false;
   Status out;out.kind=kind;out.flags=flags;out.sequence=++seq_;out.presented=frames;
   out.nonce=plan_.nonce;out.challenge=plan_.fresh_challenge;out.approval=plan_.approval;
   out.cohort=plan_.cohort;out.baseline=plan_.baseline;out.endpoint_hash=plan_.endpoint_hash;
   // At most three fixed 200-byte records in a 4KiB private pipe. No
   // unbounded logging or waiting for an ordinary UI acknowledgement.
   if(!write_exact(status_.h,&out,DWORD(sizeof(out)))){fail();return false;}
   return true;
 }
public:
 AppOuter(const AppOuter&)=delete;AppOuter& operator=(const AppOuter&)=delete;
 ~AppOuter(){release_control();}
 static std::unique_ptr<AppOuter> open(int argc,wchar_t** argv,TrustedPins trusted){
   if(argc!=8||!argv||!argv[1]||wcscmp(argv[1],L"--p1-app-trial-inherited-v1") )return {};
   std::array<HANDLE,6> h{};
   for(size_t i=0;i<h.size();i++){
     if(!argv[i+2]||!parse_handle(argv[i+2],h[i]))return {};
     for(size_t j=0;j<i;++j)if(h[i]==h[j])return {};
   }
   auto self=std::unique_ptr<AppOuter>(new AppOuter);
   self->mapping_=Handle(h[0]);self->parent_=Handle(h[1]);self->cmd_=Handle(h[2]);
   self->reply_=Handle(h[3]);self->urgent_=Handle(h[4]);self->status_=Handle(h[5]);
   View view(MapViewOfFile(self->mapping_.h,FILE_MAP_READ,0,0,sizeof(Plan)));
   if(!view.p)return {};
   memcpy(&self->plan_,view.p,sizeof(Plan));const auto& p=self->plan_;
   if(!valid(p,GetTickCount64()))return {};
   trusted.leaf=get_text(p.leaf);if(!trusted.valid())return {};self->trust_=trusted;
   DWORD available=0;uint64_t pid=0,birth=0,session=0;
   if(!valid(p,GetTickCount64())||!parent_matches(self->parent_.h,p,trusted)||
      !identity(GetCurrentProcess(),pid,birth,session)||session!=p.app_session||
      !_wcsicmp(process_path(GetCurrentProcess()).c_str(),L"")||
      _wcsicmp(process_path(GetCurrentProcess()).c_str(),trusted.candidate_path.c_str())||
      !peek(self->cmd_.h,available)||GetFileType(self->reply_.h)!=FILE_TYPE_PIPE||
      GetFileType(self->status_.h)!=FILE_TYPE_PIPE||WaitForSingleObject(self->urgent_.h,0)!=WAIT_TIMEOUT)return {};
   self->app_lock_=lock_image(trusted.app_path,p.app_image);
   self->native_lock_=lock_image(trusted.candidate_path,p.candidate_image);
   if(!self->app_lock_.ok()||!self->native_lock_.ok())return {};
   self->q_.key={p.nonce,p.run,p.target,p.baseline,p.approval};
   self->q_.pinned_image=p.candidate_image;self->q_.cohort=p.cohort;
   const auto leaf=get_text(p.leaf);self->q_.preapproved_leaf={leaf.begin(),leaf.end()};self->q_.endpoint=get_text(p.endpoint);
   self->q_.media=p.media;self->q_.media_identity=p.media_identity;
   if(!self->q_.valid()||!self->bound_to_original_app(self->q_))return {};
   return self;
 }
 const p1trial::Scope& scope()const noexcept{return q_;}
 const Plan& plan()const noexcept{return plan_;}
 bool bound_to_original_app(const p1trial::Scope& q)override{
   // Expiry is a *dispatch* deadline; native modal may take longer. Core
   // independently renews read-only hardware proof after approval.
   return q.key==q_.key&&q.pinned_image==q_.pinned_image&&q.cohort==q_.cohort&&
     q.preapproved_leaf==q_.preapproved_leaf&&q.endpoint==q_.endpoint&&q.media==q_.media&&q.media_identity==q_.media_identity&&
     app_lock_.ok()&&native_lock_.ok()&&valid(plan_,GetTickCount64(),false)&&
     parent_matches(parent_.h,plan_,trust_)&&!interrupted();
 }
 bool confirm_native_default_no(const p1trial::Scope& q)override{
   if(confirmed_||!bound_to_original_app(q))return false;
   // The signed app has an explicit TV-led selection and user Play gesture.
   // Recheck original app and session; no additional QA confirmation dialog.
   confirmed_=bound_to_original_app(q);return confirmed_;
 }
 bool accept_consumption(const p1trial::Scope& q,const tvled_p1::supervision::Binding& b)override{
   if(consumed_||!confirmed_||!bound_to_original_app(q)||!b.valid()||b.key!=q_.key||
      b.hard_until-b.start_ms>plan_.limit_ms)return false;
   for(const auto& a:{b.owner,b.controller,b.observer,b.watchdog})
     if(a.image!=plan_.candidate_image||a.session!=plan_.app_session||a.pid==plan_.app_pid)return false;
   consumed_=true;return true;
 }
 bool reserve_control(HANDLE owner_command_write,HANDLE owner_reply_read,HANDLE urgent,HANDLE fault)override{
   if(!confirmed_||!consumed_||inner_urgent_||interrupted()||
      GetFileType(owner_command_write)!=FILE_TYPE_PIPE||GetFileType(owner_reply_read)!=FILE_TYPE_PIPE||
      WaitForSingleObject(urgent,0)!=WAIT_TIMEOUT||WaitForSingleObject(fault,0)!=WAIT_TIMEOUT)return false;
   inner_urgent_=urgent;inner_fault_=fault;
   try{
     commands_=std::thread([&,owner_command_write]{relay(cmd_.h,owner_command_write);});
     replies_=std::thread([&,owner_reply_read]{relay_replies(owner_reply_read);});
     return true;
   }catch(...){fail();release_control();return false;}
 }
 void release_control()noexcept override{
   closing_=true;
   // Cancel only bridge I/O, not native processes or guardian handles.
   if(commands_.joinable()){while(WaitForSingleObject(commands_.native_handle(),2)==WAIT_TIMEOUT)CancelSynchronousIo(commands_.native_handle());commands_.join();}
   if(replies_.joinable()){while(WaitForSingleObject(replies_.native_handle(),2)==WAIT_TIMEOUT)CancelSynchronousIo(replies_.native_handle());replies_.join();}
   inner_urgent_=nullptr;inner_fault_=nullptr;
 }
 bool interrupted()const noexcept override{
   DWORD available{};
   return failed_||WaitForSingleObject(parent_.h,0)!=WAIT_TIMEOUT||
     WaitForSingleObject(urgent_.h,0)!=WAIT_TIMEOUT||
     (inner_fault_.load()&&WaitForSingleObject(inner_fault_.load(),0)!=WAIT_TIMEOUT)||
     !peek(cmd_.h,available);
 }
 // Coordinator calls ONLY after actual retained lease + matching two GETs.
 // This receipt explicitly does not claim any frame or physical TV mode.
 bool publish_admission(){
   if(!consumed_||!confirmed_||lease_reported_||interrupted())return false;
   lease_reported_=status_reply(StatusKind::lease_admitted,
     status_native_yes|status_dual_get|status_guardian_retained);return lease_reported_;
 }
 // Coordinator must verify owner presentation counter >0 from same session.
 bool publish_first_present(uint64_t frames){
   if(!lease_reported_||present_reported_||!frames||interrupted())return false;
   present_reported_=status_reply(StatusKind::first_presented,status_first_present,frames);return present_reported_;
 }
 // Only a fully verified independent guard receipt can publish exact. Merely
 // seeing Outcome.code=0 is insufficient; coordinator supplies actual facts.
 bool publish_recovery(bool exact,bool owner_exited,bool native_exit,bool journal_retained,bool attempted){
   const uint32_t bits=(exact?status_exact:0)|(owner_exited?status_owner_exited:0)|
      (native_exit?status_native_exit:0)|(journal_retained?status_journal_retained:0)|(attempted?status_attempted:0);
   const auto kind=exact&&owner_exited&&native_exit&&journal_retained?
      (attempted?StatusKind::restored:StatusKind::refused):StatusKind::unknown;
   release_control();
   const bool control=terminal_control(exact&&owner_exited&&native_exit&&journal_retained);
   bool ok=status_reply(kind,bits);terminal_=true;return ok&&control;
 }
};
} // p1app
