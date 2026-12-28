// SPDX-License-Identifier: GPL-2.0-or-later
// Include only after the original generated fixed-link Kodi owner. No entry
// point, process creation, inferred consent or alternate driver setters.
namespace p1release {
struct KodiCallbacks {
 std::function<void()> fence_frames, async_stop_audio;
 std::function<bool()> claim, alive_original_actor;
 std::function<bool(Step)> durable_before;
};
class KodiRelease final {
 DX::CDolbyVisionOutput& dv; DX::DeviceResources& res; const CompleteState original;
 const LUID adapter; const UINT target; const bool attempted,old_drs_temp;
 KodiCallbacks cb;
public:
 KodiRelease(DX::CDolbyVisionOutput& d,DX::DeviceResources& r,const CompleteState& base,
             LUID luid,UINT target_id,bool tried,bool temporary_drs,KodiCallbacks callbacks)
  :dv(d),res(r),original(base),adapter(luid),target(target_id),
   attempted(tried),old_drs_temp(temporary_drs),cb(std::move(callbacks)){}
 void fence(){cb.fence_frames();}
 void request_audio_stop(){cb.async_stop_audio();}
 bool same_owner_claim(){return cb.claim();}
 bool still_same_owner_target(){
   if(!cb.alive_original_actor()||!fixedhost::bound)return false;
   DISPLAYCONFIG_PATH_INFO p{}; DISPLAYCONFIG_MODE_INFO m{};
   return fixedhost::ownedPath(p,m)&&p.targetInfo.id==target&&
     p.targetInfo.adapterId.LowPart==adapter.LowPart&&p.targetInfo.adapterId.HighPart==adapter.HighPart;
 }
 bool record_before(Step s){return cb.durable_before(s);}
 void set_inactive(){fixedhost::playing=false;dv.SetCandidate(false);}
 bool mark_original_color_once(){return !LoadSavedColour()||markOnce(L"color-restore-attempted.marker");}
 bool enter_attempted_with_swapchain(){return attempted&&res.GetSwapChain();}
 void original_leave_present(){(void)dv.Present(res);}
 void original_reset(){dv.Reset();}
 bool original_hdr_restore_same_owner(){return restoreOriginalHDR(original,false);}
 bool rebind_after_restore(){res.DestroySwapChain();res.RecreateSwapChain();return res.GetSwapChain()!=nullptr;}
 bool complete_matches_origin(){auto s=readComplete();return s&&sameComplete(*s,original);}
 bool fixed_drs_readback(){return !old_drs_temp&&cleanupDrs(false);}
};
}
