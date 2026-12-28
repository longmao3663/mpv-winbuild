// SPDX-License-Identifier: GPL-2.0-or-later
// Same binary, 4 authenticated local roles, actual optical media and actual
// independent Windows GETs. Shadow: not the real Dolby tunnel/HDMI transport.
#include "p1-supervisor-native-transport.h"
#include "p1-shadow-optical.h"
#include "p1-native-observer-bridge.h"
#include "p1-owner-phase.h"
#include "p1-process-health.h"
#include <thread>
namespace sv=tvled_p1::supervision; namespace nt=sv::native;
struct Read{sv::Digest target{},state{};};
static std::optional<Read> window_state(){
 UINT np=0,nm=0;if(GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS,&np,&nm)!=ERROR_SUCCESS)return {};
 std::vector<DISPLAYCONFIG_PATH_INFO> p(np);std::vector<DISPLAYCONFIG_MODE_INFO> m(nm);
 if(QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS,&np,p.data(),&nm,m.data(),nullptr)!=ERROR_SUCCESS)return {};
 std::optional<Read> found;
 for(UINT i=0;i<np;++i){auto& t=p[i].targetInfo;DISPLAYCONFIG_TARGET_DEVICE_NAME n{};n.header={DISPLAYCONFIG_DEVICE_INFO_GET_TARGET_NAME,sizeof(n),t.adapterId,t.id};
 if(DisplayConfigGetDeviceInfo(&n.header)!=ERROR_SUCCESS)return {};
 if(t.outputTechnology!=DISPLAYCONFIG_OUTPUT_TECHNOLOGY_HDMI||std::wstring_view(n.monitorFriendlyDeviceName).find(L"SONY")==std::wstring_view::npos)continue;
 if(found||t.modeInfoIdx>=nm)return {};
 DISPLAYCONFIG_GET_ADVANCED_COLOR_INFO_2 ac{};ac.header={DISPLAYCONFIG_DEVICE_INFO_GET_ADVANCED_COLOR_INFO_2,sizeof(ac),t.adapterId,t.id};
 if(DisplayConfigGetDeviceInfo(&ac.header)!=ERROR_SUCCESS)return {};
 Read r;nt::Encode target;target.u(uint32_t(t.adapterId.HighPart));target.u(t.adapterId.LowPart);target.u(t.id);
 if(!nt::old::sha256(target.data.data(),target.data.size(),r.target))return {};
 auto& signal=m[t.modeInfoIdx].targetMode.targetVideoSignalInfo;if(m[t.modeInfoIdx].infoType!=DISPLAYCONFIG_MODE_INFO_TYPE_TARGET)return {};
 nt::Encode state;state.add(r.target);state.u(signal.activeSize.cx);state.u(signal.activeSize.cy);state.u(signal.totalSize.cx);state.u(signal.totalSize.cy);
 state.u(t.refreshRate.Numerator);state.u(t.refreshRate.Denominator);state.u(signal.pixelRate);state.u(ac.activeColorMode);
 state.u(ac.highDynamicRangeUserEnabled);state.u(ac.wideColorUserEnabled);state.u(ac.colorEncoding);state.u(ac.bitsPerColorChannel);
 if(!nt::old::sha256(state.data.data(),state.data.size(),r.state))return {};found=r;
 }return found;
}
inline constexpr uint64_t strict_get_run=0x50314745,sim_phase_run=0x50315349;
static std::optional<Read> state_for(bool strict,bool initial){
 if(!strict)return window_state();
 p1kodi_get::Reading v{};bool ok=initial?p1kodi_get::start(v):p1kodi_get::fresh_ordinary(v);
 return ok?std::optional<Read>{Read{v.target,v.state}}:std::nullopt;
}
static std::wstring stem(const sv::Key& k){std::wstring hex;for(auto b:k.nonce){hex+=L"0123456789abcdef"[b>>4];hex+=L"0123456789abcdef"[b&15];}
 return std::filesystem::path(nt::self_path()).parent_path().wstring()+L"\\p1-shadow-native-"+hex;}
struct MediaReceipt {uint32_t magic,pid;uint64_t birth,frames;int64_t max_error;uint32_t epochs,rc;};
static bool put(const sv::Key& k,const MediaReceipt& r){
 auto p=stem(k)+L"-media.log";nt::old::Handle h(CreateFileW(p.c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_FLAG_WRITE_THROUGH,nullptr));
 DWORD n{};return h.ok()&&WriteFile(h.h,&r,sizeof(r),&n,nullptr)&&n==sizeof(r)&&FlushFileBuffers(h.h);
}
static std::optional<MediaReceipt> get(const sv::Key& k,sv::Actor owner){
 auto p=stem(k)+L"-media.log";nt::old::Handle h(CreateFileW(p.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
 MediaReceipt r{};DWORD n{};if(!h.ok()||!ReadFile(h.h,&r,sizeof(r),&n,nullptr)||n!=sizeof(r)||r.magic!=0x31554250||r.pid!=owner.pid||r.birth!=owner.birth)return {};return r;
}
// Phase *simulation only*. Markers communicate QA actions across 4 child
// processes; they are not consent, real hardware observations or mode setters.
static bool seen(const sv::Key& k,const wchar_t* n){return GetFileAttributesW((stem(k)+n).c_str())!=INVALID_FILE_ATTRIBUTES;}
static bool mark(const sv::Key& k,const wchar_t* n){nt::old::Handle h(CreateFileW((stem(k)+n).c_str(),GENERIC_WRITE,FILE_SHARE_READ,nullptr,CREATE_NEW,FILE_FLAG_WRITE_THROUGH,nullptr));
 return h.ok()&&FlushFileBuffers(h.h);}
struct QaStages {
 const sv::Key& key;p1receipt::Current& released;std::function<bool()> safe;bool consumed{};
 uint64_t now()const noexcept{return GetTickCount64();}bool live_private_grant(){return safe();}
 bool clean_exact_target(){return safe();}bool consume_one_trial(){if(consumed||key.run!=sim_phase_run)return false;return consumed=true;}
 bool unique_clean_journal(){return key.run==sim_phase_run;}bool source_device_audio_preflight(){return safe();}
 p1entry::Proof confirmed_pair(){return released.read(now());}
 bool record(p1entry::Edge){return safe();}void post_priority_stop()noexcept{released.stop();}
 bool same_device_valid_frame(ID3D11Texture2D* t){if(!t)return false;D3D11_TEXTURE2D_DESC d{};t->GetDesc(&d);return d.Width==3840&&d.Height==2160;}
 bool original_prepare_to_sdr(){return mark(key,L"-want-ready.sim");} // No Kodi SET/present!
 bool original_prime_without_movie_flip(ID3D11Texture2D*){return mark(key,L"-want-tag.sim");}
 bool wait_for_next_sample(){Sleep(10);return safe();}
};
static nt::DisplayPhase sim_phase(const sv::Key& k){return seen(k,L"-tag.sim")?nt::DisplayPhase::tagged_live:
   seen(k,L"-ready.sim")?nt::DisplayPhase::ready_sdr:nt::DisplayPhase::origin;}
static sv::Digest sim_digest(const sv::Key& k,nt::DisplayPhase p){
 if(p==nt::DisplayPhase::origin)return k.baseline;nt::Encode z;z.u(sim_phase_run);z.add(k.baseline);z.u(uint64_t(p));sv::Digest d{};
 return nt::old::sha256(z.data.data(),z.data.size(),d)?d:sv::Digest{};
}
class Role final:public nt::RoleWork {
 p1receipt::Current released;p1kodi_get::Observation own_read{};
 std::thread media;std::atomic<bool> cancel{false},done{false};std::atomic<uint64_t> expiry{0};
 nt::old::Handle pipe_r,pipe_w;HANDLE stop{},parent{};sv::Key key{};sv::Actor self{};unsigned index{};
 bool allowed()const noexcept{return !cancel.load()&&released.read(GetTickCount64())!=p1entry::Proof::unknown&&GetTickCount64()<expiry.load()&&WaitForSingleObject(stop,0)==WAIT_TIMEOUT&&WaitForSingleObject(parent,0)==WAIT_TIMEOUT;}
 void send(const char*s){DWORD n{};if(!WriteFile(pipe_w.h,s,DWORD(strlen(s)),&n,nullptr)||n!=strlen(s))cancel=true;}
public:
 ~Role(){cancel=true;if(media.joinable())media.join();}
 bool initialize(const nt::Context&c)noexcept override{try{
 index=c.index;self=c.self;key=c.key;stop=c.stop;parent=c.parent;
 if(!index){HANDLE r{},w{};if(!CreatePipe(&r,&w,nullptr,0))return false;pipe_r=nt::old::Handle(r);pipe_w=nt::old::Handle(w);}
 auto state=state_for(key.run==strict_get_run,true);return state&&state->target==key.target&&state->state==key.baseline;
 }catch(...){return false;}}
 bool committed(const nt::Context&c)noexcept override{try{
 if(c.cancelled()||cancel||(index==0&&!released.adopt(c,own_read)))return false;expiry.store(c.effective_until);
 if(index==0&&!media.joinable()){media=std::thread([this]{
 p1film::Totals s{};int rc=98; try{p1entry::Gate gate;QaStages ops{key,released,[this]{return allowed();}};const bool sim=key.run==sim_phase_run;
 rc=p1shadow::play(pipe_r.h,[this]{return allowed();},&s,[this](uint64_t n,unsigned e){
   if(n==24&&e==1)send("C 1 1 PAUSE 0\nC 2 1 SEEK 255672066\nC 3 2 RESUME 0\n");
   if(n==120&&e==2)send("C 4 2 STOP 0\n");},[&](ID3D11Texture2D* t){return !sim||(gate.arm(ops)&&gate.begin(ops,t)&&gate.await_tag(ops));},[&]{return !sim||gate.permit_movie(ops);});}catch(...){}
 MediaReceipt r{0x31554250,DWORD(self.pid),self.birth,s.sent,s.peak_error_us,s.epochs,unsigned(rc)};
 done.store(put(key,r));});}return true;
 }catch(...){return false;}}
 bool finalize(const nt::Context& c)noexcept override{
  try{const auto* p=c.recovery_proof();if(!p||!cancel||!done||index!=0)return false;
   auto actual=state_for(key.run==strict_get_run,false);return actual&&actual->target==key.target&&
    p->matches(GetTickCount64(),actual->target,actual->state,p->owner.receipt.stop_word);
  }catch(...){return false;}}
 void stop_requested(const nt::Context&)noexcept override{released.stop();cancel=true;}
 std::optional<nt::WorkSample> sample(const nt::Context&c,nt::Cmd cmd,sv::Purpose why)noexcept override{try{
 if(why==sv::Purpose::renew&&(c.cancelled()||cancel))return {};if(why==sv::Purpose::renew&&(index==1||index==3))return p1proc::health(c);
 if(why==sv::Purpose::restore&&(!cancel||(index==0&&cmd==nt::Cmd::recover&&!done)))return {};
  const auto begin=GetTickCount64();std::optional<Read> state;
 if(key.run==strict_get_run&&why==sv::Purpose::renew){
  auto observed=p1kodi_get::classify_hdr_origin();if(observed.phase!=p1kodi_get::Observed::origin)return {};
  state=Read{observed.reading.target,observed.reading.state};if(!index)own_read=observed;
 }else{state=state_for(key.run==strict_get_run,false);if(state&&!index)
  own_read={p1kodi_get::Observed::origin,{state->target,state->state,begin,GetTickCount64()}};}
 if(!state||state->target!=key.target||state->state!=key.baseline)return {};
  auto ph=nt::DisplayPhase::origin;
 if(key.run==sim_phase_run&&why==sv::Purpose::renew){
   ph=sim_phase(key);state->state=sim_digest(key,ph);if(!index)own_read={static_cast<p1kodi_get::Observed>(uint8_t(ph)),{key.target,state->state,begin,GetTickCount64()}};
 }
 return nt::WorkSample{state->state,begin,true,ph,key.target,uint64_t(ph)};
 }catch(...){return {};}}
};
int wmain(int argc,wchar_t**v){
 static_assert(!nt::physical_authority&&!sv::Lease::physical_authority);
 if(argc>1&&!wcscmp(v[1],L"--p1-native-shadow-role")){Role r;return nt::role_entry(argc,v,r);}
 if(argc==2&&!wcscmp(v[1],L"--p1-kodi-baseline-get-only")){auto r=state_for(true,true);auto again=r?state_for(true,false):std::nullopt;printf("original_kodi_and_independent_get=%d physical=0 setters=0\n",int(bool(again)));return again?0:65;}
 bool strict=argc==4&&!wcscmp(v[1],L"--p1-shadow-kodi-optical");bool sim=argc==4&&!wcscmp(v[1],L"--p1-phase-shadow-optical");if(argc!=4||(!strict&&!sim&&wcscmp(v[1],L"--p1-shadow-optical"))||wcscmp(v[2],L"E:\\")||wcscmp(v[3],L"00800"))return 64;
 auto local=state_for(strict,true);if(!local){puts("strict source/current baseline not qualified, no HDMI/SET");return 65;}sv::Key k{};k.run=strict?strict_get_run:(sim?sim_phase_run:GetTickCount64());k.target=local->target;k.baseline=local->state;
 if(BCryptGenRandom(nullptr,k.nonce.data(),ULONG(k.nonce.size()),BCRYPT_USE_SYSTEM_PREFERRED_RNG)||
    BCryptGenRandom(nullptr,k.approval.data(),ULONG(k.approval.size()),BCRYPT_USE_SYSTEM_PREFERRED_RNG))return 65; // shadow-only, NEVER authority
 sv::NativeClock clock;nt::Group group(clock);auto b=group.start(k,nt::image_hash(),60000);if(!b)return 66;
 sv::FileJournal j;if(!j.create_new((stem(k)+L"-lease.log").c_str()))return 67;sv::Lease l(*b,j,clock);
 if(!group.cycle(l,true)){printf("shadow initial grant refused phase=%u reason=%u\n",unsigned(l.phase()),unsigned(group.current_public_state(l).reason));return 68;}
 unsigned cycles=1;std::optional<MediaReceipt> report;
 while(GetTickCount64()<b->hard_until){
   if((report=get(k,b->owner)))break;Sleep(275);
      if(sim&&seen(k,L"-want-ready.sim")&&!seen(k,L"-ready.sim")&&!mark(k,L"-ready.sim"))break;
   if(sim&&seen(k,L"-want-tag.sim")&&!seen(k,L"-tag.sim")&&!mark(k,L"-tag.sim"))break;
   if(!group.cycle(l,false))break;++cycles;
 }
 group.stop(l,report?sv::Stop::eof:sv::Stop::health);bool restored=group.restore(l);
 if(!report)report=get(k,b->owner);auto r=report.value_or(MediaReceipt{});
 printf("P1_AUTHENTICATED_SHADOW strict_kodi_get=%d mock_phase_pair=%d cycles=%u actual_owner=%u e_frames=%llu epochs=%u av_peak_us=%lld media_rc=%u same_ordinary_get=%d actual_hdmi=0 actual_audio=0\n",
 int(strict),int(sim),cycles,r.pid,r.frames,r.epochs,r.max_error,r.rc,int(restored));
 return report&&r.frames==120&&r.epochs==2&&!r.rc&&restored&&cycles>2?0:69;
}
