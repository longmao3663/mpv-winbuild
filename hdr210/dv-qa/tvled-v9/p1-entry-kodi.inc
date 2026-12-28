// SPDX-License-Identifier: GPL-2.0-or-later
// Included only after compiled frozen Kodi realOwner (and fixed DRS adapter).
// Original call ordering, owned D3D resource; no independent mode7 setter.
namespace p1entry {
struct KodiColourPrep {
 DX::CDolbyVisionOutput& dv; DX::DeviceResources& res; const CompleteState& initial;
 std::function<bool()> still_safe;
 bool start(){
   if(!still_safe()||!tvled_p1::supervision::observer::admissible_origin(initial)||!res.GetD3DDevice()||!fixedhost::window)return false;
   // Caller must first durably bind a unique approved, exclusively owned P1
   // directory for original Kodi markers. Never borrow core15's data directory.
   fixedhost::controller=&dv;fixedhost::playing=true;fixedhost::dv_setting=true;
   fixedhost::adjust_refresh=true;fixedhost::adjust_hdr=bool(initial.hdrUser);
   dv.SetWindow(fixedhost::window);
   auto d=drsProbe(true);auto post=readComplete();
   if(!post||!sameComplete(initial,*post)||!v9fixed::permit(tvled_p1::supervision::observer::admissible_origin(*post),fixedLink(*post),d,false)||!still_safe())return false;
   res.RecreateSwapChain();
   if(!res.GetSwapChain()||!res.GetBackBuffer().Get()||
      !dv.CanEnable(fixedhost::width,fixedhost::height,fixedhost::fps)||!still_safe())return false;
   if(initial.hdrUser&&res.GetBackBuffer().GetFormat()!=DXGI_FORMAT_R10G10B10A2_UNORM)return false;
   // An existing SDR RGB8 full-range desktop needs no colour/HDR SET.
   // Re-read it after swapchain creation and require independent receipts.
   if(!initial.hdrUser){
      auto live=readComplete();
      return live&&sameComplete(initial,*live)&&readyCarrier(*live,initial)&&still_safe()&&
         res.GetBackBuffer().GetFormat()==DXGI_FORMAT_B8G8R8A8_UNORM&&markOnce(L"p1-sdr-ready.marker");
   }
   dv.PrepareColour(fixedhost::fps);
   if(initial.hdrUser){
      auto rgb=waitState("P1 original PrepareColour", [&](const CompleteState&s){return sameTargetTiming(s,initial)&&rgb8(s)&&normalHDR(s);});
      auto saved=LoadSavedColour();
      if(!rgb||!saved||!sameColor(*saved,initial.nv.color)||!still_safe()||!toggleExact(false,initial))return false;
      res.DestroySwapChain();
      auto pre=waitState("P1 ordinary SDR before WCG", [&](const CompleteState&s){return normalSDR(s)&&rgb8(s)&&sameTargetTiming(s,initial);},30);
      if(!pre)return false;
   }
   if(!still_safe()||!setWcgOnce(initial,false,true)||!still_safe()||
      !waitState("P1 confirmed ready RGB8/WCG off", [&](const CompleteState&s){return readyCarrier(s,initial);},30))return false;
   if(initial.hdrUser){if(!still_safe())return false;res.RecreateSwapChain();}
   return still_safe()&&res.GetSwapChain()&&res.GetBackBuffer().Get()&&res.GetBackBuffer().GetFormat()==DXGI_FORMAT_B8G8R8A8_UNORM;
 }
 bool prime(ID3D11Texture2D*t){
   if(!still_safe()||!v9movie::valid_target(res.GetD3DDevice(),t))return false;
   dv.SetCandidate(true,fixedhost::fps,fixedhost::width,fixedhost::height);
   dv.SetFrame(t,{}); // NO subtitle/OSD/compositor.
   // Original Present can black-flip in setup and writes processed texture into
   // the backbuffer. It DOES NOT call final film swapchain->Present1.
   return still_safe()&&dv.IsCandidate()&&dv.Present(res)&&dv.IsActive()&&still_safe();
 }
};
}
