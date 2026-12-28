// SPDX-License-Identifier: GPL-2.0-or-later
// Full-TU audit for the policy used by the dedicated V9 movie owner.
// This binary dispatches ONLY --self-test and a synthetic injected dispatcher.
// No one-shot, modal UI, file media playback or HDMI/DRS calls are available.
#if !defined(KODI_EXACT_SAMPLE_LIVE) || KODI_EXACT_SAMPLE_LIVE
#error This audit has no physical dispatcher
#endif
#include "../tvled-v8-p6-owner-session.h"
#include "controller.h"
namespace ow=tvled_v8::p6_owner_session;
#include "prepared-stream.h"
#include "candidate-pin.h"
#define wmain dormant_drs_entry
#include "realowner-stream-fixed-drs.inc"
#undef wmain
bool submit_exact(ID3D11Device*,ID3D11Texture2D*,void*,int(*)(void*)){return false;}

int wmain(int argc,wchar_t** argv) {
 if(argc!=2||wcscmp(argv[1],L"--self-test"))return 64;
 auto req=[](bool v){if(!v){fputs("fixed-link DRS regression failed\n",stderr);std::exit(1);}};
 unsigned cases=0;
 for(unsigned link=0;link<32;++link)for(unsigned prof=0;prof<16;++prof)
 for(auto base:{v9fixed::Base::missing,v9fixed::Base::enabled,v9fixed::Base::disabled,v9fixed::Base::unknown})
 for(unsigned temp=0;temp<=1;++temp)for(unsigned oldGate=0;oldGate<=1;++oldGate){
   v9fixed::Link l{bool(link&1),bool(link&2),bool(link&4),bool(link&8),bool(link&16)};
   DrsProbe p{bool(prof&1),bool(prof&2),bool(prof&4),bool(prof&8),base};
   const bool want=link==1&&prof==15&&(base==v9fixed::Base::missing||base==v9fixed::Base::enabled)&&!temp&&oldGate;
   req(v9fixed::permit(oldGate,l,p,temp)==want);++cases;
 }
 // Same production baseline, carrier and equality functions as realOwner.
 CompleteState s{};s.acMode=DISPLAYCONFIG_ADVANCED_COLOR_MODE_HDR;s.hdrUser=1;
 s.osEncoding=DISPLAYCONFIG_COLOR_ENCODING_YCBCR422;s.osBpc=12;s.outputMode=NV_DISPLAY_OUTPUT_MODE_HDR10;
 s.nv.hdr.hdrMode=NV_HDR_MODE_UHDA;s.nv.hdr.hdrColorFormat=NV_COLOR_FORMAT_YUV422;
 s.nv.hdr.hdrDynamicRange=NV_DYNAMIC_RANGE_CEA;s.nv.hdr.hdrBpc=NV_BPC_12;
 s.nv.color.data.colorFormat=NV_COLOR_FORMAT_YUV422;s.nv.color.data.dynamicRange=NV_DYNAMIC_RANGE_CEA;
 s.nv.color.data.bpc=NV_BPC_12;s.nv.color.data.colorimetry=NV_COLOR_COLORIMETRY_BT2020YCC;s.nv.color.data.colorSelectionPolicy=NV_COLOR_SELECTION_POLICY_USER;
 req(testOrigin(s));CompleteState before=s;
 for(unsigned mask=1;mask<16;++mask){
    auto f=s;f.vrrEnabled=!!(mask&1);f.vrrRequested=!!(mask&2);f.vrrPossible=!!(mask&4);f.vrrActive=!!(mask&8);
    req(!testOrigin(f)&&!sameComplete(before,f));++cases;
 }
 CompleteState carrier=before;
 carrier.hdrUser=0;carrier.acMode=DISPLAYCONFIG_ADVANCED_COLOR_MODE_SDR;carrier.nv.hdr.hdrMode=NV_HDR_MODE_OFF;
 carrier.outputMode=NV_DISPLAY_OUTPUT_MODE_SDR;carrier.osEncoding=DISPLAYCONFIG_COLOR_ENCODING_RGB;carrier.osBpc=8;
 carrier.nv.color.data.colorFormat=NV_COLOR_FORMAT_RGB;carrier.nv.color.data.bpc=NV_BPC_8;carrier.nv.color.data.dynamicRange=NV_DYNAMIC_RANGE_VESA;
 // A positive readyCarrier() also queries the real monitor; do not run it in this offline binary.
 req(fixedLink(carrier).fixed()&&normalSDR(carrier)&&rgb8(carrier));
 for(unsigned mask=1;mask<16;++mask){
    auto f=carrier;f.vrrEnabled=!!(mask&1);f.vrrRequested=!!(mask&2);f.vrrPossible=!!(mask&4);f.vrrActive=!!(mask&8);
    req(!readyCarrier(f,before));++cases;
 }
 printf("PASS %u combinations; original origin/carrier/restore predicates included; injected states, no driver or display access.\n",cases);
 return 0;
}
