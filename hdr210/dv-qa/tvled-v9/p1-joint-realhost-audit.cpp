// SPDX-License-Identifier: GPL-2.0-or-later
#if !defined(KODI_EXACT_SAMPLE_LIVE) || KODI_EXACT_SAMPLE_LIVE
#error This link has no physical dispatcher
#endif
#include "../tvled-v8-p6-owner-session.h"
#include "controller.h"
namespace ow=tvled_v8::p6_owner_session;
#include "prepared-stream.h"
#include "candidate-pin.h"
#define wmain dormant_original_p1
#include "realowner-stream-fixed-drs.inc"
#undef wmain
#include "p1-joint-realhost.h"
bool submit_exact(ID3D11Device*,ID3D11Texture2D*,void*,int(*)(void*)){return false;}
// Force every adapter method to instantiate against Kodi's actual body and
// DXGI owner. The final CLI below never constructs those display objects.
template class p1film::KodiOwnerHost<DX::CDolbyVisionOutput,DX::DeviceResources>;
static_assert(!p1film::kWiredNativeTransport && !tvled_p1::supervision::Lease::physical_authority);
int wmain(int argc,wchar_t **argv){
    if(argc==2&&!wcscmp(argv[1],L"--p1-describe-json")){
        puts(R"({"schema":"yu.tvled.p1","protocol":1,"physical_enabled":false,"native_supervisor":false,"physical_authority":false,"source":"local-bdmv-mpls-p7-fel","output":"kodi-tv-led","control":"p1-pipe","urgent_stop":"independent-event","status":"compile-only"})");
        return 0;
    }
    if(argc==2&&!wcscmp(argv[1],L"--p1-owner-contract-status")){
        puts(R"({"kodi_realowner_type_checked":true,"drs_policy":"fixed-link-only","physical_authority":false,"hdmi_setters_dispatched":0,"long_film_candidate":false})");
        return 0;
    }
    return 64;
}
