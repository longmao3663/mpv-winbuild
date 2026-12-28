// SPDX-License-Identifier: GPL-2.0-or-later
// Standalone GET-only adapter audit; actual hardware query not run by tests.
#if !defined(KODI_EXACT_SAMPLE_LIVE) || KODI_EXACT_SAMPLE_LIVE
#error observer audit must be disarmed
#endif
#include "../tvled-v8-p6-owner-session.h"
#include "controller.h"
namespace ow=tvled_v8::p6_owner_session;
#include "prepared-stream.h"
#include "candidate-pin.h"
#define wmain dormant_observer_entry
#include "realowner-stream-fixed-drs.inc"
#undef wmain
#include "p1-supervisor-observer.h"
bool submit_exact(ID3D11Device*,ID3D11Texture2D*,void*,int(*)(void*)){return false;}
using namespace tvled_p1::supervision;
namespace obs=observer;
static unsigned n=0;
#define CHECK(x) do{++n;if(!(x)){std::fprintf(stderr,"observer FAIL %d: %s\n",__LINE__,#x);std::exit(1);}}while(0)
static CompleteState original(){
    CompleteState s{};s.nv.id=0x80060001;s.nv.timing.HVisible=3840;s.nv.timing.VVisible=2160;
    s.nv.timing.HTotal=5500;s.nv.timing.VTotal=2250;s.nv.timing.pclk=29670;s.nv.timing.etc.status=0x17401b03;s.nv.timing.etc.rrx1k=23976;
    s.acMode=DISPLAYCONFIG_ADVANCED_COLOR_MODE_HDR;s.hdrUser=1;s.wcgUser=0;s.wcgSupported=1;
    s.osEncoding=DISPLAYCONFIG_COLOR_ENCODING_YCBCR422;s.osBpc=12;s.outputMode=NV_DISPLAY_OUTPUT_MODE_HDR10;
    s.nv.hdr.hdrMode=NV_HDR_MODE_UHDA;s.nv.hdr.hdrColorFormat=NV_COLOR_FORMAT_YUV422;
    s.nv.hdr.hdrDynamicRange=NV_DYNAMIC_RANGE_CEA;s.nv.hdr.hdrBpc=NV_BPC_12;
    s.nv.color.data.colorFormat=NV_COLOR_FORMAT_YUV422;s.nv.color.data.dynamicRange=NV_DYNAMIC_RANGE_CEA;
    s.nv.color.data.bpc=NV_BPC_12;s.nv.color.data.colorimetry=NV_COLOR_COLORIMETRY_BT2020YCC;
    s.nv.color.data.colorSelectionPolicy=NV_COLOR_SELECTION_POLICY_USER;return s;
}
static CompleteState candidate(CompleteState src){
    src.nv.timing.etc.status=0x57401b00;
    src.nv.hdr.hdrMode=NV_HDR_MODE_DOLBY_VISION;src.nv.hdr.hdrColorFormat=NV_COLOR_FORMAT_RGB;
    src.nv.hdr.hdrDynamicRange=NV_DYNAMIC_RANGE_VESA;src.nv.hdr.hdrBpc=NV_BPC_8;
    src.nv.color.data.colorFormat=NV_COLOR_FORMAT_RGB;src.nv.color.data.bpc=NV_BPC_8;src.nv.color.data.dynamicRange=NV_DYNAMIC_RANGE_VESA;
    src.hdrUser=0;src.acMode=DISPLAYCONFIG_ADVANCED_COLOR_MODE_SDR;src.osEncoding=DISPLAYCONFIG_COLOR_ENCODING_RGB;
    src.osBpc=8;src.outputMode=NV_DISPLAY_OUTPUT_MODE_SDR;return src;
}
int wmain(int argc,wchar_t** argv){
    if(argc!=2||wcscmp(argv[1],L"--self-test"))return 64;
    const auto o=original();const auto live=candidate(o);CHECK(testOrigin(o));
    const auto target=obs::canonical_target(LUID{123,456},7,o.nv.id,L"DISPLAY1",L"TEST-SINK");
    CHECK(nonzero(target));CHECK(target==obs::canonical_target(LUID{123,456},7,o.nv.id,L"display1",L"test-sink"));
    CHECK(target!=obs::canonical_target(LUID{124,456},7,o.nv.id,L"display1",L"test-sink"));
    CHECK(target!=obs::canonical_target(LUID{123,456},8,o.nv.id,L"display1",L"test-sink"));
    CHECK(target!=obs::canonical_target(LUID{123,456},7,o.nv.id,L"display1",L"another-sink"));
    CHECK(obs::classify(o,o)==obs::Mode::ordinary);
    CHECK(obs::classify(live,o)==obs::Mode::carrier);
    auto tagged=live;tagged.nv.hdr.hdrMode=NV_HDR_MODE_OFF;
    CHECK(obs::tagged_sdr_only(tagged,o));CHECK(!obs::tagged_sdr_only(live,o));
    auto sdr=tagged;sdr.nv.timing=o.nv.timing;
    CHECK(obs::admissible_origin(sdr));CHECK(obs::admissible_origin(o));
    CHECK(!obs::admissible_origin(tagged));CHECK(!obs::admissible_origin(live));
    auto deny_origin=[&](auto change){auto s=sdr;change(s);CHECK(!obs::admissible_origin(s));};
    deny_origin([](auto&s){s.osBpc=10;});deny_origin([](auto&s){s.wcgUser=1;});
    deny_origin([](auto&s){s.vrrRequested=1;});deny_origin([](auto&s){s.nv.color.data.dynamicRange=NV_DYNAMIC_RANGE_CEA;});
    auto invalid_tag=[&](auto change){auto s=tagged;change(s);CHECK(!obs::tagged_sdr_only(s,o));};
    invalid_tag([](auto&s){s.osBpc=10;});invalid_tag([](auto&s){s.wcgUser=1;});
    invalid_tag([](auto&s){s.nv.timing.pclk++;});invalid_tag([](auto&s){s.nv.id++;});
    invalid_tag([](auto&s){s.vrrActive=1;});invalid_tag([](auto&s){s.nv.timing.etc.status=0;});
    auto digest=obs::canonical_state(o);CHECK(nonzero(digest));CHECK(digest!=obs::canonical_state(live));
    auto tamper=[&](auto change){auto s=o;change(s);CHECK(!sameComplete(o,s));CHECK(obs::canonical_state(s)!=digest);};
    tamper([](auto&s){s.nv.timing.HFrontPorch++;});tamper([](auto&s){s.nv.timing.pclk++;});
    tamper([](auto&s){s.nv.timing.etc.status++;});tamper([](auto&s){s.nv.timing.etc.rrx1k++;});
    tamper([](auto&s){s.nv.hdr.mastering_display_data.max_display_mastering_luminance++;});
    tamper([](auto&s){s.nv.hdr.hdrBpc=NV_BPC_8;});tamper([](auto&s){s.nv.color.data.colorFormat=NV_COLOR_FORMAT_RGB;});
    tamper([](auto&s){s.wcgUser++;});tamper([](auto&s){s.vrrRequested++;});tamper([](auto&s){s.vrrEnabled++;});
    auto reject=[&](auto change){auto s=live;change(s);CHECK(obs::classify(s,o)==obs::Mode::unknown);};
    reject([](auto&s){s.vrrEnabled=1;});reject([](auto&s){s.vrrPossible=1;});reject([](auto&s){s.vrrRequested=1;});
    reject([](auto&s){s.vrrActive=1;});reject([](auto&s){s.nv.timing.etc.status=0x17401b03;}); // stale mode7
    reject([](auto&s){s.nv.hdr.hdrMode=NV_HDR_MODE_OFF;}); // tagged timing only
    reject([](auto&s){s.hdrUser=1;});reject([](auto&s){s.wcgUser=1;});reject([](auto&s){s.osBpc=10;});
    reject([](auto&s){s.nv.hdr.hdrBpc=NV_BPC_10;});reject([](auto&s){s.nv.color.data.dynamicRange=NV_DYNAMIC_RANGE_CEA;});
    reject([](auto&s){s.nv.id++;});reject([](auto&s){s.nv.timing.etc.rrx1k=29970;});
    reject([](auto&s){s.nv.timing.HTotal++;});reject([](auto&s){s.outputMode=NV_DISPLAY_OUTPUT_MODE_HDR10;});
    // Independent raw-read fixture. 2 consecutive consistent records required.
    uint64_t clock=100;auto now=[&](){return clock;};
    auto a=obs::collect(o,target,[&]()->std::optional<obs::Captured>{return obs::Captured{o,target};},now);
    CHECK(a.ordinary_exact(target,digest)&&a.fresh(100)&&!a.physical_picture_confirmed);
    CHECK(!a.ready_sdr_valid(target));auto ready=live;ready.nv.hdr.hdrMode=NV_HDR_MODE_OFF;ready.nv.timing.etc.status=o.nv.timing.etc.status;
    auto r=obs::collect(o,target,[&]()->std::optional<obs::Captured>{return obs::Captured{ready,target};},now);
    CHECK(r.ready_sdr_valid(target)&&r.fresh(100)&&!r.carrier_valid(target));CHECK(!r.ordinary_exact(target,digest));
    ready.wcgUser=1;auto wcg=obs::collect(o,target,[&]()->std::optional<obs::Captured>{return obs::Captured{ready,target};},now);CHECK(!wcg.ready_sdr_valid(target));
    auto b=obs::collect(o,target,[&]()->std::optional<obs::Captured>{return obs::Captured{live,target};},now);
    CHECK(b.carrier_valid(target)&&!b.physical_picture_confirmed&&!b.ready_sdr_valid(target));CHECK(!b.ordinary_exact(target,digest));CHECK(!b.fresh(1200));
    int reads=0;auto stale=obs::collect(o,target,[&]()->std::optional<obs::Captured>{if(++reads==2)clock=1200;return obs::Captured{live,target};},now);
    CHECK(stale.mode==obs::Mode::stale&&!stale.fresh(clock));
    reads=0;auto drift=obs::collect(o,target,[&]()->std::optional<obs::Captured>{return obs::Captured{++reads==1?o:live,target};},now);
    CHECK(drift.mode==obs::Mode::unknown);
    reads=0;auto unknown=obs::collect(o,target,[&]()->std::optional<obs::Captured>{if(++reads==2)return {};return obs::Captured{live,target};},now);
    CHECK(unknown.mode==obs::Mode::unknown);
    auto other=target;other[0]^=1;
    auto bad_target=obs::collect(o,target,[&]()->std::optional<obs::Captured>{return obs::Captured{live,other};},now);
    CHECK(bad_target.mode==obs::Mode::unknown);
    CHECK(!obs::profile_gate(L"relative.exe")); // input refusal before any driver GET
    std::printf("PASS %u observer assertions, synthetic receipts only, no live GET/setters/TV.\n",n);return 0;
}
