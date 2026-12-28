// SPDX-License-Identifier: GPL-2.0-or-later
// Used only by the distinct, explicitly scoped candidate binary. Shadow entry
// never instantiates this class. One event-loop thread for authenticated IPC;
// one dedicated original Kodi/render thread for ALL physical driver writes.
#include <thread>
#include "p1-process-health.h"
namespace p1trial {
class NativeRole final:public nt::RoleWork,private RestoreHandshake {
 sv::Key key{};unsigned role=99;HANDLE parent{},stop{},fault{};
 p1receipt::Current proof;p1kodi_get::Observation local{};
 std::atomic<bool> stopped{},claim{},recover{},reset{},finish{},destroyed{},done{};
 std::atomic<uint64_t> expiry{},recovery_end{},stop_seen{};
 std::thread media;
 bool wait(const std::atomic<bool>& gate,uint64_t until)const noexcept{
  while(!gate.load()){auto now=GetTickCount64();if(!until||now>=until||WaitForSingleObject(parent,0)!=WAIT_TIMEOUT)return false;Sleep(2);}return true;
 }
 bool running()const noexcept override{return !stopped&&GetTickCount64()<expiry&&
    WaitForSingleObject(parent,0)==WAIT_TIMEOUT&&WaitForSingleObject(stop,0)==WAIT_TIMEOUT;}
 void request_stop()noexcept override{uint64_t zero=0;stop_seen.compare_exchange_strong(zero,GetTickCount64());stopped=true;if(stop)SetEvent(stop);}
 bool await_authenticated_recover()noexcept override{
   auto n=stop_seen.load();return n&&wait(recover,n+sv::recovery_ms)&&recover_authorized();
 }
 bool recover_authorized()const noexcept override{
  return claim&&recover&&recovery_end&&GetTickCount64()<recovery_end&&WaitForSingleObject(parent,0)==WAIT_TIMEOUT;
 }
 void owner_reset_read_back()noexcept override{reset=true;}
 bool await_independent_finalize()noexcept override{return wait(finish,recovery_end)&&recover_authorized();}
 void owner_destroyed_read_back()noexcept override{destroyed=true;}
public:
 ~NativeRole(){request_stop();if(media.joinable())media.join();}
 bool initialize(const nt::Context& c)noexcept override{try{
  role=c.index;key=c.key;parent=c.parent;stop=c.stop;
  if((role==0)!=bool(c.trial_manifest))return false;
  if(role==0){fault=c.trial_handles.fault_set;if(!c.trial_handles.valid()||!fault)return false;}
  // Controller and watchdog provide process health only. Avoid contending
  // with the independent owner and observer for display initialization.
  if(role==1||role==3)return !c.cancelled();
  p1kodi_get::Reading initial{};return p1kodi_get::start(initial)&&initial.target==key.target&&initial.state==key.baseline;
 }catch(...){return false;}}
 bool committed(const nt::Context& c)noexcept override{try{
  if(stopped||c.cancelled())return false;expiry=c.effective_until;
  if(role!=0)return true;
  if(!proof.adopt(c,local)||!c.trial_manifest||!c.trial_manifest->valid(GetTickCount64()))return false;
  if(!media.joinable()){
    if(!p1kodi_get::original)return false;auto original=p1kodi_get::original->state;
    media=std::thread([this,c,original]{
      // Any future user-selectable shortcut map must join the sealed manifest.
      // These are the existing fixed QA bindings: play/seek±10s/escape.
      auto result=run_original(c,*c.trial_manifest,original,proof,*this,"P2000.B2500.F2700.X1b00");
      if(result.tried&&!result.ordinary){if(fault)SetEvent(fault);}
      if(fixedhost::evidence!=INVALID_HANDLE_VALUE)fixedhost::note(std::format("P1 film frames={} epochs={} native_rc={} dv_attempt={} ordinary_get={} physical_picture_confirmed=0",
        result.frames,result.epochs,result.rc,result.tried,result.ordinary));
      done=true;request_stop();
    });
  }return true;
 }catch(...){request_stop();return false;}}
 void stop_requested(const nt::Context&)noexcept override{proof.stop();request_stop();}
 bool finalize(const nt::Context& c)noexcept override{try{
  auto* p=c.recovery_proof();auto until=c.recovery_deadline();
  if(role||!p||!until||!stopped||!claim||!recover)return false;
  p1kodi_get::Reading now{};if(!p1kodi_get::fresh_ordinary(now)||!p->matches(GetTickCount64(),key.target,now.state,p->owner.receipt.stop_word))return false;
  recovery_end=until;finish=true;
  return done||wait(destroyed,until);
 }catch(...){return false;}}
 std::optional<nt::WorkSample> sample(const nt::Context& c,nt::Cmd cmd,sv::Purpose why)noexcept override{try{
  if(why==sv::Purpose::renew){if(stopped||c.cancelled())return {};if(role==1||role==3)return p1proc::health(c);
   // RELEASE has already adopted the signed owner proposal and independent
   // observer COMMIT. Acknowledge this exact proof without racing a second
   // GPU query against the newly authorized PrepareColour/Enable.
   if(role==0&&cmd==nt::Cmd::release){
     const auto* p=c.phase_proof();const auto now=GetTickCount64();
     if(!p||!p->matches(now,p1receipt::phase(local.phase),uint64_t(p1receipt::phase(local.phase)),
                        key.target,local.reading.state))return {};
     return nt::WorkSample{local.reading.state,now,true};
   }
   auto reading=p1kodi_get::classify_hdr_origin(&key.nonce);auto ph=p1receipt::phase(reading.phase);
   if(ph==nt::DisplayPhase::unknown||reading.reading.target!=key.target)return {};
   if(!role)local=reading;
   return nt::WorkSample{reading.reading.state,reading.reading.begin,true,ph,key.target,uint64_t(ph)};
  }
  auto until=c.recovery_deadline();if(!stopped||!until||GetTickCount64()>=until)return {};
  if(!role&&cmd==nt::Cmd::claim){
   // STOP may interrupt PrepareColour before HDR OFF. Only the original
   // authenticated owner can claim rollback of the exact preparation and timing-only intermediates.
   // No renew, entry proof or final receipt ever accepts either state.
   // STOP may arrive in a blocking timing change. Wait briefly for the
   // original connector to settle. Only GET is retried, never a SET.
   const auto settle_until=(std::min)(until,GetTickCount64()+1500);
   p1kodi_get::Observation actual{};
   for(;;){
     actual=p1kodi_get::classify_hdr_origin(&key.nonce);
     if(actual.quality==p1kodi_get::SampleQuality::stable&&
        (actual.phase!=p1kodi_get::Observed::unknown||actual.transient!=p1kodi_get::PrepTransient::unknown))break;
     if(GetTickCount64()>=settle_until||WaitForSingleObject(parent,25)!=WAIT_TIMEOUT)return {};
   }
   if(actual.reading.target!=key.target||GetTickCount64()>=until)return {};
   claim=true;recovery_end=until;auto ph=p1receipt::phase(actual.phase);
   return nt::WorkSample{actual.reading.state,actual.reading.begin,true,ph,key.target,uint64_t(ph)};
  }
  if(!role&&cmd==nt::Cmd::recover){if(!claim)return {};recovery_end=until;recover=true;
   // A cleanly aborted software preflight never acquired the hardware.
   while(!done&&!reset&&GetTickCount64()<until)Sleep(2);
   if(!done&&!reset)return {};
  }
  p1kodi_get::Reading final{};if(!p1kodi_get::fresh_ordinary(final)||final.target!=key.target||final.state!=key.baseline)return {};
  return nt::WorkSample{final.state,final.begin,true,nt::DisplayPhase::origin,key.target,1};
 }catch(...){return {};}}
};
}
