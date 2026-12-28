// SPDX-License-Identifier: GPL-2.0-or-later
// Compiled in the actual frozen-Kodi TU only. No code path creates authority or
// a display mode from the packet, environment, shell args or a folder alone.
#include "p1-owner-phase.h"
#include "p1-onetrial-folder.h"
#include "p1-control-shortcuts.h"
#include "p1-trial-clean-window.h"
namespace p1trial {
namespace sv=tvled_p1::supervision;namespace nt=sv::native;namespace au=tvled_p1_audio;
class OpticalOwner final:public p1film::Host {
 using Ctrl=tvled_p1::Session;using Edge=p1entry::Edge;
 const sv::Binding& binding;const sv::Digest cohort;const std::wstring leaf;
 const sv::Actor self;p1receipt::Current& released;const Files& files;const CompleteState& baseline;
 DX::DeviceResources& res;DX::CDolbyVisionOutput& exact;au::Session& audio;
 const int64_t track,duration;const std::string endpoint;const std::string bound_source;HANDLE stop,parent,pipe;
 std::function<void()> notify,async_stop_audio;tvled_p1::Emit emit;tvled_p1::KeyBindings shortcuts;
 p1entry::Gate gate;bool checked{},claimed{},attempted{},first_submitted{};std::atomic<bool> fenced{};
 int64_t last_us{};Ctrl* session_{};
 std::function<bool()> private_liveness;
 bool initial_files()const noexcept {
  return files.dir!=INVALID_HANDLE_VALUE&&files.once!=INVALID_HANDLE_VALUE&&leaf_ok(leaf)&&
   leaf==L"p1-hdmi-"+nonce_hex(binding.key.nonce)&&fixedhost::dataPath==std::filesystem::path(LR"(D:\tvled-workspace\br_dev_dv\qa\p1-play-sessions)")/leaf;
 }
 // Ensure the physical GPU is the Windows display's exact LUID.
 bool dev_ok()const{
  if(!res.GetD3DDevice()||!fixedhost::bound)return false;
  Microsoft::WRL::ComPtr<IDXGIDevice> dx;Microsoft::WRL::ComPtr<IDXGIAdapter>a;DXGI_ADAPTER_DESC d{};
  return SUCCEEDED(res.GetD3DDevice()->QueryInterface(IID_PPV_ARGS(&dx)))&&SUCCEEDED(dx->GetAdapter(&a))&&
    SUCCEEDED(a->GetDesc(&d))&&d.VendorId==0x10de&&d.AdapterLuid.LowPart==fixedhost::luid.LowPart&&
    d.AdapterLuid.HighPart==fixedhost::luid.HighPart;
 }
 bool audio_verified()const{
  // libmpv releases the AO at natural EOF. The Film clock admits a short
  // video tail only after a verified timestamp in the same generation.
  // Never require a live WASAPI endpoint after that terminal event.
  if(first_submitted&&audio.phase()==au::Phase::Eof)return audio.last_audio_before_eof().valid;
  const auto o=audio.output();

  return !endpoint.empty()&&o.ao=="wasapi"&&o.endpoint_verified&&o.expected_device_id==endpoint&&
    o.confirmed_device_id==endpoint&&o.track==track&&
    (o.encoded ? o.encoded_unchanged : (!o.format.empty()&&o.rate>0));
 }
 static thread_local OpticalOwner* current;WNDPROC previous{};
 static LRESULT CALLBACK wnd(HWND h,UINT m,WPARAM w,LPARAM l){
  auto* o=current;if(!o||!o->previous)return DefWindowProcW(h,m,w,l);
  if(o->session_&&tvled_p1::handle_carrier_key(h,fixedhost::window,m,w,l,o->shortcuts,*o->session_,o->last_us,o->duration,o->emit))return 0;
  // Original Escape/WM_CLOSE sets playing=false; route it to same priority STOP.
  return CallWindowProcW(o->previous,h,m,w,l);
 }
public:
 OpticalOwner(const sv::Binding& b,sv::Digest co,std::wstring dir,sv::Actor me,p1receipt::Current&r,const Files& scope,
   const CompleteState& original,DX::DeviceResources& dr,DX::CDolbyVisionOutput& out,au::Session& a,
   int64_t track_id,int64_t duration_us,std::string endpoint_id,std::string source,HANDLE urgent,HANDLE parent_process,HANDLE commands,
   std::function<bool()> alive,std::function<void()> priority_stop,std::function<void()> audio_stop,tvled_p1::Emit reply)
 :binding(b),cohort(co),leaf(std::move(dir)),self(me),released(r),files(scope),baseline(original),res(dr),exact(out),audio(a),
  track(track_id),duration(duration_us),endpoint(std::move(endpoint_id)),bound_source(std::move(source)),stop(urgent),parent(parent_process),pipe(commands),
  notify(std::move(priority_stop)),async_stop_audio(std::move(audio_stop)),emit(std::move(reply)),private_liveness(std::move(alive)){}
 OpticalOwner(const OpticalOwner&)=delete;OpticalOwner& operator=(const OpticalOwner&)=delete;
 bool install_keys(std::string_view pref){
  if(!shortcuts.parse(pref)||current||!windowGate()||!fixedhost::window)return false;
  SetLastError(ERROR_SUCCESS);previous=reinterpret_cast<WNDPROC>(SetWindowLongPtrW(fixedhost::window,GWLP_WNDPROC,reinterpret_cast<LONG_PTR>(&wnd)));
  if(!previous)return false;current=this;return true;
 }
 void remove_keys()noexcept{session_=nullptr;if(current==this){
  if(IsWindow(fixedhost::window)&&previous)SetWindowLongPtrW(fixedhost::window,GWLP_WNDPROC,reinterpret_cast<LONG_PTR>(previous));current=nullptr;previous=nullptr;}}
 bool attempted_dv()const{return attempted;}
 bool prepare_or_mutate_started()const{return claimed;}
 uint64_t now()const noexcept{return GetTickCount64();}
 bool live_private_grant()const noexcept{try{return !fenced.load()&&binding.owner==self&&
    first_scope(binding,cohort,now())&&stop&&parent&&WaitForSingleObject(stop,0)==WAIT_TIMEOUT&&
    WaitForSingleObject(parent,0)==WAIT_TIMEOUT&&private_liveness&&private_liveness();}catch(...){return false;}}
 bool clean_exact_target()const noexcept{return fixedhost::playing&&windowGate()&&clean_z_order(fixedhost::window);}
 bool consume_one_trial(){if(claimed||!checked||!initial_files())return false;claimed=true;return true;}
 bool unique_clean_journal()const{return checked&&initial_files()&&matchSavedHDR(baseline)&&matchSaved(baseline.nv)&&
    !std::filesystem::exists(fixedhost::localColorPath());}
 bool source_device_audio_preflight()const{return checked&&dev_ok()&&audio_verified()&&audio.phase()==au::Phase::Paused;}
 p1entry::Proof confirmed_pair()const noexcept{
  if(!first_submitted)return released.read(now());
  p1receipt::ReadInfo detail{};const auto result=released.read(now(),true,&detail);
  if(result!=p1entry::Proof::tagged)try{
   fixedhost::note(std::format("P1 playing proof refused reason={} phase={} seq={} local_age={} owner_age={} observer_age={} now={} until={}",
    detail.reason,int(detail.phase),detail.seq,detail.local_age,detail.owner_age,detail.observer_age,now(),detail.until));
  }catch(...){}
  return result;
 }
 bool record(Edge e){return markOnce((L"p1-owner-entry-"+std::to_wstring(unsigned(e))+L".marker").c_str());}
 bool same_device_valid_frame(ID3D11Texture2D* t){return dev_ok()&&v9movie::valid_target(res.GetD3DDevice(),t);}
 bool original_prepare_to_sdr(){p1entry::KodiColourPrep p{exact,res,baseline,[this]{return live_private_grant()&&clean_exact_target();}};auto ok=p.start();
   fixedhost::note(std::format("P1 prepare ok={} lease={} focus={} clear={}",ok,live_private_grant(),windowGate(),clean_z_order(fixedhost::window)));
   return ok;}
 bool original_prime_without_movie_flip(ID3D11Texture2D* t){attempted=true;p1entry::KodiColourPrep p{exact,res,baseline,[this]{return live_private_grant()&&clean_exact_target();}};return p.prime(t);}
 bool wait_for_next_sample(){::pump();if(!live_private_grant()||!clean_exact_target())return false;Sleep(10);return true;}
 void post_priority_stop()noexcept{if(!fenced.exchange(true)){try{if(async_stop_audio)async_stop_audio();}catch(...){}try{if(notify)notify();}catch(...){}}}
 p1film::Target target()const noexcept override{return p1film::Target::physical;}
 bool cancelled()const noexcept override{return !live_private_grant();}
 bool admitted()const noexcept override{return live_private_grant()&&clean_exact_target();}
 void pump(Ctrl& c)override{session_=&c;::pump();if(!admitted())c.end(tvled_p1::End::focus_loss);else tvled_p1::poll_pipe(c,pipe);}
 // Disc opening and decoder initialization can outlast the initial
 // paired sample. Wait only for a new authenticated origin, before SET.
 bool wait_origin(){
  const auto until=GetTickCount64()+sv::ttl_ms;
  while(live_private_grant()&&GetTickCount64()<until){
   const auto state=confirmed_pair();
   if(state==p1entry::Proof::origin)return true;
   if(state!=p1entry::Proof::unknown||!wait_for_next_sample())return false;
  }
  return false;
 }
 bool prepare_first(ID3D11Texture2D* t,unsigned epoch,int64_t)override{
  if(epoch!=1||!wait_origin()){fixedhost::note("P1 first texture: origin unavailable");return false;}
  if(!gate.arm(*this)){fixedhost::note("P1 entry gate refused before prepare");return false;}
  // Intent is durable. Wait for a new, signed, origin-only preparation
  // grant; do not start a blocking NVAPI call at the tail of a film lease.
  const auto until=now()+sv::ttl_ms;
  while(!released.preparation_granted(now())){
   if(now()>=until||!wait_for_next_sample()){fixedhost::note("P1 no paired preparation grant");gate.stop(*this);return false;}
  }
  if(!gate.begin(*this,t)){fixedhost::note("P1 SDR preparation or carrier prime failed");return false;}
  return gate.await_tag(*this);
 }
 bool publish(ID3D11Texture2D* t,unsigned epoch,int64_t at)override{
  if(!epoch){fixedhost::note("P1 sink refused: epoch zero");return false;}
  if(!gate.permit_movie(*this)){fixedhost::note("P1 sink refused: movie admission gate");return false;}
  if(!audio_verified()){fixedhost::note("P1 sink refused: audio endpoint/track verification");return false;}
  if(!same_device_valid_frame(t)){fixedhost::note("P1 sink refused: frame/device verification");return false;}
  bool denied=false;
  if(!v9movie::present_admitted(exact,res,t,[&]{
      const bool ok=gate.permit_movie(*this)&&admitted();denied=denied||!ok;return ok;})){
   fixedhost::note(denied?"P1 sink refused: Present recheck":"P1 sink refused: candidate or native PresentHost/active state");
   return false;
  }
  if(!first_submitted){if(!markOnce(L"p1-first-film-present.marker")){fixedhost::note("P1 sink refused: first Present receipt");return false;}first_submitted=true;}last_us=at;return true;
 }
 void receipt(std::string m)override{if(emit)emit(std::move(m));}
 void post_restore(tvled_p1::End)noexcept override{post_priority_stop();}
 // Called by dedicated owner ONLY after retaining & comparing consumed marker.
 bool run(const std::string& pinned_path,int64_t at,p1film::Totals& totals,const p1film::Title* title){
  if(checked||bound_source.empty()||pinned_path!=bound_source||!initial_files()||!pipe||GetFileType(pipe)!=FILE_TYPE_PIPE||
     !emit||!notify||!async_stop_audio||!previous){fixedhost::note("P1 owner binding failed");return false;}
  if(!wait_origin()||!live_private_grant()){fixedhost::note("P1 initial origin unavailable");return false;}
  if(!dev_ok()||!audio_verified()||audio.phase()!=au::Phase::Paused){
   fixedhost::note("P1 initial GPU or audio precondition failed");return false;
  }
  checked=true;p1film::Film f(*this,res.GetD3DDevice(),audio,duration,title);const auto ok=f.run_bound(pinned_path,at,p1film::Target::physical);
  if(!ok)fixedhost::note(std::format("P1 playback stopped reason={} video={} audio={}",int(f.ended_by()),f.error(),audio.error()));
  fixedhost::note(std::format("P1 film sent={} peak_av_us={} tail={} epochs={}",
     f.totals().sent,f.totals().peak_error_us,f.totals().tail_frames,f.totals().epochs));
  totals=f.totals();session_=nullptr;remove_keys();return ok;
 }
};
thread_local OpticalOwner* OpticalOwner::current=nullptr;
}
