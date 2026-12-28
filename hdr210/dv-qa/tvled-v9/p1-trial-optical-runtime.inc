// SPDX-License-Identifier: GPL-2.0-or-later
// The native dispatcher may call this procedure ONLY as the original owner
// after verifying the private, immutable manifest. Driver work stays on this
// single render/owner thread, never on the guardian or physical observer.
#include "p1-trial-reply-pump.h"
#include "p1-owner-lifetime.h"
#include "p1-owner-release.h"
#include "p1-owner-kodi-release.inc"
#include "p1-shadow-audio-pin.h"
#include "p1-media-source.h"
namespace p1trial {
class RestoreHandshake {
public:
 virtual bool running()const noexcept=0;          // retained role grant + STOP
 virtual void request_stop()noexcept=0;            // nonblocking, independent event
 virtual bool await_authenticated_recover()noexcept=0; // after coordinator's durable claim
 virtual bool recover_authorized()const noexcept=0; // same authenticated recover, same absolute deadline
 virtual void owner_reset_read_back()noexcept=0;
 virtual bool await_independent_finalize()noexcept=0; // after signed both-role comparison
 virtual void owner_destroyed_read_back()noexcept=0;
 virtual ~RestoreHandshake()=default;
};
struct TrialOutcome{int rc=99;bool tried=false,ordinary=false;uint64_t frames{};unsigned epochs{};};
inline bool positive_audio(au::Session& a,const std::string& id,int64_t track){
 auto o=a.output();const auto raw=au::full_endpoint_id(id);
 const auto status=a.output_status();
 return !raw.empty()&&o.endpoint_verified&&o.expected_device_id==raw&&o.confirmed_device_id==raw&&o.track==track&&
   ((status==au::AOStatus::Encoded&&o.encoded_unchanged)||status==au::AOStatus::Pcm||status==au::AOStatus::FallbackPcm);
}
inline TrialOutcome run_original(const nt::Context& c,const p1trial::Manifest& manifest,
 const CompleteState& initial,p1receipt::Current& released,RestoreHandshake& handshake,
 const std::string& confirmed_shortcuts) noexcept{
 TrialOutcome result{};result.rc=65;
 const auto b=manifest.binding;const auto co=manifest.cohort;auto leaf=manifest.approved_leaf();
 Files folder;const auto ch=c.trial_handles;ReplyPump replies;if(!ch.valid()||!replies.open(ch.reply_write,ch.fault_set))return result;auto safe=[&]{return replies.healthy()&&handshake.running()&&GetTickCount64()<b.hard_until&&
    WaitForSingleObject(ch.urgent_wait,0)==WAIT_TIMEOUT&&WaitForSingleObject(c.parent,0)==WAIT_TIMEOUT;};
 if(c.index||!c.trial_manifest||c.trial_manifest->mac!=manifest.mac||!manifest.valid(GetTickCount64())||
   !ch.valid()||b.owner!=c.self||b.key!=c.key||!safe()||released.read(GetTickCount64())!=p1entry::Proof::origin||
   !tvled_p1::supervision::observer::admissible_origin(initial)||!verify_consumed(folder,leaf,b,co,GetTickCount64(),c.self))return result;
 try{
  candidate_pin::Guard sdk;UniqueAudioRuntime pins;if(!sdk.verify(true,false)||!pins.load())return result;
// Keep the libbluray object identity fixed before the first delayed import.
// The SDK guard holds deny-write handles; the DLL handle outlives Timeline.
  const auto bluray_path=std::wstring(candidate_pin::runtime_path)+L"\\libbluray-4.dll";
  struct DiscLibrary{HMODULE h{};~DiscLibrary(){if(h)FreeLibrary(h);}} disc_library;
  disc_library.h=LoadLibraryExW(bluray_path.c_str(),nullptr,
     LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR|LOAD_LIBRARY_SEARCH_SYSTEM32|LOAD_LIBRARY_SEARCH_USER_DIRS);
  wchar_t loaded_disc[32768]{};const auto disc_len=disc_library.h?GetModuleFileNameW(disc_library.h,loaded_disc,32768):0;
  if(!disc_len||disc_len>=32768||_wcsicmp(bluray_path.c_str(),loaded_disc)||
     GetModuleHandleW(L"libbluray-4.dll")!=disc_library.h)return result;
  std::string source_reason;auto source=p1media::open(manifest.media,source_reason);
  if(!source||source->identity!=manifest.media_identity)return result;
  // Retain the resolved movie and title file locks for the entire session.
  const auto path=source->file,endpoint=manifest.endpoint_id();
  if(!safe())return result;
  au::Session audio;if(!audio.open(source->audio_path(),au::Sink::Wasapi,au::FormatPolicy::PreferEncoded,endpoint))return result;
  const auto audio_deadline=(std::min)(b.hard_until,GetTickCount64()+10000);
  while(!audio.loaded()&&safe()&&GetTickCount64()<audio_deadline&&audio.poll()!=au::Phase::Failed)Sleep(2);
  if(!audio.loaded()||!safe())return result;auto tracks=audio.tracks();
  auto it=std::find_if(tracks.begin(),tracks.end(),[](const auto&v){return v.selected;});
  if(it==tracks.end()&&!tracks.empty())it=tracks.begin();
  if(it==tracks.end()||!audio.select_track(it->id))return result;
  while(!positive_audio(audio,endpoint,it->id)&&safe()&&GetTickCount64()<audio_deadline&&audio.poll()!=au::Phase::Failed)Sleep(2);
  if(!positive_audio(audio,endpoint,it->id)||audio.phase()!=au::Phase::Paused||!safe())return result;
  fixedhost::dataPath=std::filesystem::path(approved_root)/leaf;
  if(!fixedhost::openEvidence(L"p1-owner")||!fixedhost::note(std::format("P1 selected source matched, paused WASAPI verified codec={} format={} encoded={}",it->codec,audio.output().format,audio.output().encoded_unchanged))||!safe())return result;
  auto snapshot=readComplete();if(!snapshot||!sameComplete(*snapshot,initial)||
    !v9fixed::permit(tvled_p1::supervision::observer::admissible_origin(initial),fixedLink(initial),drsProbe(true),false))return result;
  ::Lease markers{DWORD(manifest.issuer.pid),initial.nv.id,b.hard_until,nonce_hex(b.key.nonce),false};
  if(!saveHdrStart(initial)||!saveBaseline(initial.nv)||!saveLease(markers)||!saveOwner(markers))return result;
  DX::DeviceResources res;
  if(!res.OpenDevice()){fixedhost::note("P1 D3D open failed");return result;}
  if(!safe()||!makeNativeWindow()){fixedhost::note("P1 stopped or carrier window creation failed");return result;}
  struct Window{~Window(){if(IsWindow(fixedhost::window))DestroyWindow(fixedhost::window);fixedhost::window=nullptr;}} win;
  fixedhost::playing=true;
  auto until=(std::min)(b.hard_until,GetTickCount64()+3000);
  while(safe()&&GetTickCount64()<until&&(!windowGate()||!clean_z_order(fixedhost::window))){::pump();Sleep(10);}
  if(!safe()||!windowGate()||!clean_z_order(fixedhost::window)){
   fixedhost::note(std::format("P1 window live={} focus={} clear={}",safe(),windowGate(),clean_z_order(fixedhost::window)));
   return result;
  }
  // Kodi's own helper and partner inherit the original host session token.
  // They must still pass the frozen host's live process and lease checks.
  if(!SetEnvironmentVariableW(L"KODI_EXACT_SAMPLE_TOKEN",markers.token.c_str()))return result;
  struct ClearToken{~ClearToken(){SetEnvironmentVariableW(L"KODI_EXACT_SAMPLE_TOKEN",nullptr);}} clear_token;
  volatile LONG local_fault=0; // guardian receives independently retained fault event; reason is not claimed cross-process
  p1owner::EmergencyChannel emergency{&local_fault,ch.fault_set,GetCurrentProcessId()};
  p1owner::Contained<DX::CDolbyVisionOutput> container(emergency);auto* dv=container.create();if(!dv)return result;
  OpticalOwner owner(b,co,leaf,c.self,released,folder,initial,res,*dv,audio,it->id,source->duration_us,
    au::full_endpoint_id(endpoint),path,ch.urgent_wait,c.parent,ch.command_read,safe,[&]{handshake.request_stop();},
    [&]{(void)audio.request_stop_async();},[&](std::string msg){if(!replies.emit(std::move(msg)))handshake.request_stop();});
  // No production geometry override and no synthetic first image.
  p1film::Totals stats{};
  const bool keys_ready=owner.install_keys(confirmed_shortcuts);
  bool ok=keys_ready&&owner.run(path,0,stats,source->title?&*source->title:nullptr);
  fixedhost::note(std::format("P1 owner keys={} run={} frames={} epochs={} gate_started={}",keys_ready,ok,stats.sent,stats.epochs,owner.prepare_or_mutate_started()));
  owner.remove_keys();owner.post_priority_stop();handshake.request_stop();
  result.frames=stats.sent;result.epochs=stats.epochs;result.tried=owner.attempted_dv();
  if(!handshake.await_authenticated_recover())emergency.abandon(p1owner::Unknown::failed_claim);
  p1release::Once once;p1release::KodiRelease rollback(*dv,res,initial,fixedhost::luid,fixedhost::target,
    result.tried,false,p1release::KodiCallbacks{[&]{owner.post_priority_stop();},[&]{(void)audio.request_stop_async();},
     [&]{return handshake.recover_authorized();},[&]{return handshake.recover_authorized()&&c.self==b.owner&&GetCurrentProcessId()==b.owner.pid&&WaitForSingleObject(c.parent,0)==WAIT_TIMEOUT;},
     [&](p1release::Step edge){return markOnce((L"p1-owner-restore-"+std::to_wstring(unsigned(edge))+L".marker").c_str());}});
  if(once.run(rollback)!=p1release::Result::owner_readback_matches)emergency.abandon(p1owner::Unknown::driver_failure);
  handshake.owner_reset_read_back();
  if(!handshake.await_independent_finalize())emergency.abandon(p1owner::Unknown::receipt_missing);
  if(!container.destroy_verified([&]{return rollback.still_same_owner_target();},[&]{return rollback.complete_matches_origin();}))
    emergency.abandon(p1owner::Unknown::driver_failure);
  fixedhost::controller=nullptr;fixedhost::dv_setting=false;res.DestroySwapChain();DestroyWindow(fixedhost::window);fixedhost::window=nullptr;
  auto final=readComplete();if(!final||!sameComplete(*final,initial))emergency.abandon(p1owner::Unknown::driver_failure);
  handshake.owner_destroyed_read_back();result.ordinary=true;result.rc=ok?0:71;return result;
 }catch(...){handshake.request_stop();return result;}
}
}
