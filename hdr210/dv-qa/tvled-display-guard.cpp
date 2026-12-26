// Independent QA helper: read-only by default, no production integration.
// NVIDIA public SDK: link matching amd64/nvapi64.lib. No private interface IDs.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <tlhelp32.h>
#include <nvapi.h>
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <string>
#include <vector>
#include <optional>
#include "tvled-lab-baseline.h"

using U = uint32_t;
struct WinIdentity {
    LUID source_adapter{}, target_adapter{};
    U source=0, target=0, display=0;
    std::wstring gdi, path;
    bool operator==(const WinIdentity& o) const {
        return source_adapter.HighPart==o.source_adapter.HighPart && source_adapter.LowPart==o.source_adapter.LowPart &&
            target_adapter.HighPart==o.target_adapter.HighPart && target_adapter.LowPart==o.target_adapter.LowPart &&
            source==o.source && target==o.target && display==o.display &&
            _wcsicmp(gdi.c_str(),o.gdi.c_str())==0 && _wcsicmp(path.c_str(),o.path.c_str())==0;
    }
};
struct Shot {
    WinIdentity id;
    std::vector<DISPLAYCONFIG_PATH_INFO> paths;
    std::vector<DISPLAYCONFIG_MODE_INFO> modes;
    DISPLAYCONFIG_GET_ADVANCED_COLOR_INFO_2 adv{};
    NV_HDR_COLOR_DATA hdr{};
    NV_COLOR_DATA color{};
    NV_HDR_CAPABILITIES caps{};
    LONG dc=ERROR_NOT_SUPPORTED, ai=ERROR_NOT_SUPPORTED;
    NvAPI_Status di=NVAPI_ERROR, hc=NVAPI_ERROR, cc=NVAPI_ERROR, cap=NVAPI_ERROR;
    bool identity=false, hdr_active=false, qualified=false, target_qualifies=false;
};
template<class T> static T req(DISPLAYCONFIG_DEVICE_INFO_TYPE type,LUID adapter,U id) {
    T v{}; v.header.type=type;v.header.size=sizeof(v);
    v.header.adapterId=adapter;v.header.id=id;return v;
}
static bool equal_luid(LUID a,LUID b) {return a.HighPart==b.HighPart && a.LowPart==b.LowPart;}
static bool monitor_is_one(const Shot&s) {
    return s.paths.size()==1 && s.paths[0].targetInfo.targetAvailable &&
        s.paths[0].targetInfo.outputTechnology==DISPLAYCONFIG_OUTPUT_TECHNOLOGY_HDMI &&
        equal_luid(s.id.source_adapter,s.id.target_adapter);
}
static bool capture(Shot& s) {
    s=Shot{};
    // Retry hotplug races during reads; no apply commands here.
    for(int i=0;i<4;i++){
        UINT np=0, nm=0;
        s.dc=GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS,&np,&nm);
        if(s.dc!=ERROR_SUCCESS || np!=1 || !nm || nm>64) return false;
        s.paths.resize(np);s.modes.resize(nm);
        s.dc=QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS,&np,s.paths.data(),&nm,s.modes.data(),nullptr);
        if(s.dc==ERROR_INSUFFICIENT_BUFFER)continue;
        if(s.dc!=ERROR_SUCCESS || np!=1) return false;
        s.paths.resize(np);s.modes.resize(nm);break;
    }
    if(s.dc!=ERROR_SUCCESS || s.paths.size()!=1)return false;
    const auto&p=s.paths[0];
    auto src=req<DISPLAYCONFIG_SOURCE_DEVICE_NAME>(DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME,p.sourceInfo.adapterId,p.sourceInfo.id);
    auto dst=req<DISPLAYCONFIG_TARGET_DEVICE_NAME>(DISPLAYCONFIG_DEVICE_INFO_GET_TARGET_NAME,p.targetInfo.adapterId,p.targetInfo.id);
    if(DisplayConfigGetDeviceInfo(&src.header)!=ERROR_SUCCESS || DisplayConfigGetDeviceInfo(&dst.header)!=ERROR_SUCCESS)return false;
    s.id.source_adapter=p.sourceInfo.adapterId;s.id.target_adapter=p.targetInfo.adapterId;
    s.id.source=p.sourceInfo.id;s.id.target=p.targetInfo.id;s.id.gdi=src.viewGdiDeviceName;s.id.path=dst.monitorDevicePath;
    if(!monitor_is_one(s)||s.id.gdi.empty()||s.id.path.empty())return false;
    char gdi[CCHDEVICENAME]{};
    if(!WideCharToMultiByte(CP_ACP,WC_NO_BEST_FIT_CHARS,src.viewGdiDeviceName,-1,gdi,sizeof(gdi),nullptr,nullptr))return false;
    NvU32 nv_display=0; s.di=NvAPI_DISP_GetDisplayIdByDisplayName(gdi,&nv_display); s.id.display=nv_display;
    s.identity=s.di==NVAPI_OK && s.id.display!=0;
    if(!s.identity)return false;
    s.adv=req<DISPLAYCONFIG_GET_ADVANCED_COLOR_INFO_2>(DISPLAYCONFIG_DEVICE_INFO_GET_ADVANCED_COLOR_INFO_2,s.id.target_adapter,s.id.target);
    s.ai=DisplayConfigGetDeviceInfo(&s.adv.header);
    s.hdr_active=s.ai==ERROR_SUCCESS && s.adv.highDynamicRangeSupported && s.adv.highDynamicRangeUserEnabled &&
        s.adv.activeColorMode==DISPLAYCONFIG_ADVANCED_COLOR_MODE_HDR && !s.adv.advancedColorLimitedByPolicy;
    s.hdr.version=NV_HDR_COLOR_DATA_VER;s.hdr.cmd=NV_HDR_CMD_GET;
    s.hc=NvAPI_Disp_HdrColorControl(s.id.display,&s.hdr);
    s.color.version=NV_COLOR_DATA_VER;s.color.size=sizeof(s.color);s.color.cmd=NV_COLOR_CMD_GET;
    s.cc=NvAPI_Disp_ColorControl(s.id.display,&s.color);
    s.caps.version=NV_HDR_CAPABILITIES_VER;
    s.cap=NvAPI_Disp_GetHdrCapabilities(s.id.display,&s.caps);
    s.target_qualifies=monitor_is_one(s)&&s.cap==NVAPI_OK&&s.caps.isDolbyVisionSupported;
    // SDK GET returning "success" is not enough if it returns auto/unknown states
    // which would make precise rollback unprovable. An already-active DV mode is
    // not an admissible starting point. HDR10 / SDR only.
    const auto&c=s.color.data;
    bool valid_color=c.colorFormat<=NV_COLOR_FORMAT_YUV420 &&
        c.colorimetry<=NV_COLOR_COLORIMETRY_BT2020cYCC &&
        c.dynamicRange<=NV_DYNAMIC_RANGE_CEA && c.bpc>=NV_BPC_6 && c.bpc<=NV_BPC_16 &&
        c.colorSelectionPolicy<=NV_COLOR_SELECTION_POLICY_BEST_QUALITY &&
        c.depth<=NV_DESKTOP_COLOR_DEPTH_MAX_VALUE;
    bool valid_mode=(s.hdr.hdrMode==NV_HDR_MODE_OFF || s.hdr.hdrMode==NV_HDR_MODE_UHDA);
    s.qualified=s.ai==ERROR_SUCCESS&&!s.adv.advancedColorLimitedByPolicy&&
        s.hc==NVAPI_OK&&s.cc==NVAPI_OK&&s.cap==NVAPI_OK&&s.caps.isDolbyVisionSupported&&valid_color&&valid_mode;
    return true;
}
static const DISPLAYCONFIG_SOURCE_MODE* source_mode(const Shot&s){
    if(s.paths.size()!=1)return nullptr;
    auto i=s.paths[0].sourceInfo.modeInfoIdx;
    if(i>=s.modes.size()||s.modes[i].infoType!=DISPLAYCONFIG_MODE_INFO_TYPE_SOURCE||s.modes[i].id!=s.id.source||!equal_luid(s.modes[i].adapterId,s.id.source_adapter))return nullptr;
    return &s.modes[i].sourceMode;
}
static const DISPLAYCONFIG_VIDEO_SIGNAL_INFO* target_signal(const Shot&s){
    if(s.paths.size()!=1)return nullptr;
    auto i=s.paths[0].targetInfo.modeInfoIdx;
    if(i>=s.modes.size()||s.modes[i].infoType!=DISPLAYCONFIG_MODE_INFO_TYPE_TARGET||s.modes[i].id!=s.id.target||!equal_luid(s.modes[i].adapterId,s.id.target_adapter))return nullptr;
    return &s.modes[i].targetMode.targetVideoSignalInfo;
}
static bool rate_eq(DISPLAYCONFIG_RATIONAL a,DISPLAYCONFIG_RATIONAL b){
    return a.Denominator&&b.Denominator&&uint64_t(a.Numerator)*b.Denominator==uint64_t(b.Numerator)*a.Denominator;
}
static bool same_timing(const Shot&a,const Shot&b){
    auto x=source_mode(a),y=source_mode(b);auto t=target_signal(a),u=target_signal(b);
    if(!x||!y||!t||!u)return false;
    auto &p=a.paths[0],&q=b.paths[0];
    return x->width==y->width&&x->height==y->height&&x->pixelFormat==y->pixelFormat&&
        x->position.x==y->position.x&&x->position.y==y->position.y&&
        t->pixelRate==u->pixelRate&&t->activeSize.cx==u->activeSize.cx&&t->activeSize.cy==u->activeSize.cy&&
        t->totalSize.cx==u->totalSize.cx&&t->totalSize.cy==u->totalSize.cy&&
        rate_eq(t->hSyncFreq,u->hSyncFreq)&&rate_eq(t->vSyncFreq,u->vSyncFreq)&&
        rate_eq(p.targetInfo.refreshRate,q.targetInfo.refreshRate)&&
        p.targetInfo.rotation==q.targetInfo.rotation&&p.targetInfo.scaling==q.targetInfo.scaling&&
        p.targetInfo.scanLineOrdering==q.targetInfo.scanLineOrdering&&t->scanLineOrdering==u->scanLineOrdering;
}
// Dynamic qualified snapshot for this lab, not a hardware ID from a prior boot.
 // Keep exact known format combinations, do not admit driver AUTO or unknown.
static tvled_lab::Baseline lab_baseline(const Shot& s){
    tvled_lab::Profile p{};
    p.identity=s.identity&&s.target_qualifies&&monitor_is_one(s);
    p.qualified=s.qualified&&s.dc==ERROR_SUCCESS&&s.ai==ERROR_SUCCESS&&s.hc==NVAPI_OK&&
        s.cc==NVAPI_OK&&s.cap==NVAPI_OK&&s.caps.isDolbyVisionSupported&&!s.adv.advancedColorLimitedByPolicy;
    p.hdr_active=s.hdr_active;p.hdr_user=s.adv.highDynamicRangeUserEnabled;
    p.wcg_supported=s.adv.wideColorSupported;p.wcg_user=s.adv.wideColorUserEnabled;
    p.hdr_mode_2=s.hdr.hdrMode==NV_HDR_MODE_UHDA;
    const auto&c=s.color.data;
    p.bt2020_rgb_full_8=s.adv.colorEncoding==DISPLAYCONFIG_COLOR_ENCODING_RGB&&s.adv.bitsPerColorChannel==8&&
        c.colorFormat==NV_COLOR_FORMAT_RGB&&c.colorimetry==NV_COLOR_COLORIMETRY_BT2020RGB&&
        c.dynamicRange==NV_DYNAMIC_RANGE_VESA&&c.bpc==NV_BPC_8;
    p.bt2020_422_limited_12=s.adv.colorEncoding==DISPLAYCONFIG_COLOR_ENCODING_YCBCR422&&c.colorFormat==NV_COLOR_FORMAT_YUV422&&
        c.colorimetry==NV_COLOR_COLORIMETRY_BT2020YCC&&c.dynamicRange==NV_DYNAMIC_RANGE_CEA&&
        s.adv.bitsPerColorChannel==12&&c.bpc==NV_BPC_12;
    const auto m=source_mode(s);const auto t=target_signal(s);
    p.fixed_4k24=m&&t&&m->width==3840&&m->height==2160&&t->activeSize.cx==3840&&t->activeSize.cy==2160&&
        rate_eq(s.paths[0].targetInfo.refreshRate,{23976,1000})&&s.paths[0].targetInfo.rotation==DISPLAYCONFIG_ROTATION_IDENTITY;
    return tvled_lab::classify(p);
}
static bool accepted_hdr_baseline(const Shot&s){return lab_baseline(s)!=tvled_lab::Baseline::blocked;}
static bool color_equal(const Shot&a,const Shot&b){
    const auto&x=a.color.data;const auto&y=b.color.data;
    const auto&u=a.hdr;const auto&v=b.hdr;
    return a.ai==ERROR_SUCCESS&&b.ai==ERROR_SUCCESS&&a.cc==NVAPI_OK&&b.cc==NVAPI_OK&&a.hc==NVAPI_OK&&b.hc==NVAPI_OK&&
        a.adv.activeColorMode==b.adv.activeColorMode&&a.adv.highDynamicRangeUserEnabled==b.adv.highDynamicRangeUserEnabled&&
        a.adv.wideColorUserEnabled==b.adv.wideColorUserEnabled&&
        a.adv.bitsPerColorChannel==b.adv.bitsPerColorChannel&&a.adv.colorEncoding==b.adv.colorEncoding&&
        x.colorFormat==y.colorFormat&&x.colorimetry==y.colorimetry&&x.dynamicRange==y.dynamicRange&&x.bpc==y.bpc&&
        x.colorSelectionPolicy==y.colorSelectionPolicy&&x.depth==y.depth&&u.hdrMode==v.hdrMode&&
        u.static_metadata_descriptor_id==v.static_metadata_descriptor_id&&
        memcmp(&u.mastering_display_data,&v.mastering_display_data,sizeof(u.mastering_display_data))==0&&
        u.hdrColorFormat==v.hdrColorFormat&&u.hdrDynamicRange==v.hdrDynamicRange&&u.hdrBpc==v.hdrBpc;
}
static bool stable_lab_baseline(const Shot& a,const Shot& b){
    // Both independently captured reads must admit exactly the same profile,
    // identity and complete original settings. Caller spaces captures by 100ms.
    const auto profile=lab_baseline(a);
    return profile!=tvled_lab::Baseline::blocked&&profile==lab_baseline(b)&&a.id==b.id&&
        same_timing(a,b)&&color_equal(a,b);
}
static void print_preflight(const Shot&s,NvAPI_Status init,bool duplicate,bool real_enabled=false){
    auto x=source_mode(s);auto t=target_signal(s);const auto&c=s.color.data;
    auto r=s.paths.size()==1?s.paths[0].targetInfo.refreshRate:DISPLAYCONFIG_RATIONAL{};
    // The monitor PnP instance path and display serial never leave this process.
    printf("{\"real_mutation_enabled\":%s,\"identity_ok\":%s,\"stable_snapshot\":%s,"
        "\"single_hdmi\":%s,\"adapter\":{\"hi\":%u,\"lo\":%u,\"source\":%u,\"target\":%u},"
        "\"nv_display_id\":%u,\"width\":%u,\"height\":%u,\"signal_width\":%u,\"signal_height\":%u,"
        "\"refresh\":{\"num\":%u,\"den\":%u},\"dc_status\":%ld,\"advanced_status\":%ld,"
        "\"hdr_supported\":%s,\"hdr_active\":%s,\"hdr_enabled\":%s,\"wide_color_supported\":%s,\"wide_color_user_enabled\":%s,\"active_color_mode\":%u,\"os_encoding\":%u,\"os_bpc\":%u,"
        "\"nvapi_init\":%d,\"nv_display_status\":%d,\"nv_hdr_status\":%d,\"nv_color_status\":%d,"
        "\"nv_cap_status\":%d,\"nv_dolby_cap\":%s,\"nv_hdr_mode\":%u,"
        "\"nv_hdr_format\":%u,\"nv_hdr_range\":%u,\"nv_hdr_bpc_enum\":%u,"
        "\"nv_color_format\":%u,\"nv_colorimetry\":%u,\"nv_dynamic_range\":%u,\"nv_bpc_enum\":%u,\"nv_policy\":%u,\"nv_depth_enum\":%u,"
        "\"snapshot_exact_fields\":%s,\"lab_baseline\":\"%s\",\"lease_admitted\":false}\n",
        real_enabled?"true":"false",s.identity?"true":"false",duplicate?"true":"false",monitor_is_one(s)?"true":"false",
        U(s.id.target_adapter.HighPart),s.id.target_adapter.LowPart,s.id.source,s.id.target,s.id.display,
        x?x->width:0,x?x->height:0,t?t->activeSize.cx:0,t?t->activeSize.cy:0,r.Numerator,r.Denominator,s.dc,s.ai,
        s.adv.highDynamicRangeSupported?"true":"false",s.hdr_active?"true":"false",s.adv.highDynamicRangeUserEnabled?"true":"false",
        s.adv.wideColorSupported?"true":"false",s.adv.wideColorUserEnabled?"true":"false",U(s.adv.activeColorMode),
        U(s.adv.colorEncoding),s.adv.bitsPerColorChannel,init,s.di,s.hc,s.cc,s.cap,
        s.cap==NVAPI_OK&&s.caps.isDolbyVisionSupported?"true":"false",U(s.hdr.hdrMode),U(s.hdr.hdrColorFormat),
        U(s.hdr.hdrDynamicRange),U(s.hdr.hdrBpc),U(c.colorFormat),U(c.colorimetry),U(c.dynamicRange),U(c.bpc),
        U(c.colorSelectionPolicy),U(c.depth),s.qualified&&duplicate?"true":"false",tvled_lab::name(duplicate?lab_baseline(s):tvled_lab::Baseline::blocked));
}
#include "tvled-native-mutators.inc"
#ifndef TVLED_COMPILE_MUTATORS
#include "tvled-mock-ipc.inc"
#include "tvled-driver-worker.inc"
#include "tvled-recovery-sentinel.inc"
int wmain(int argc,wchar_t** argv) {
    if(!init_qa_root())return 64;
    if(argc==2&&!wcscmp(argv[1],L"--artifact-preflight-json"))return artifact_preflight();
#ifdef TVLED_NATIVE_REVIEW
    if(argc==2&&!wcscmp(argv[1],L"--prepare-proof-selftest")){
        H job=sentinel_review::create_job(1);Shot empty;
        worker_review::Proof result;
        bool ok=job.ok()&&worker_review::call_worker(empty,worker_review::Prepare,GetTickCount64()+4000,job.h,true,&result)&&
            result.complete&&result.prep.failure==tvled_prepare::Failure::hdr_release_timeout;
        printf("prepare proof IPC mock=%s\n",ok?"PASS":"FAIL");return ok?0:3;
    }
    if(argc==5&&!wcscmp(argv[1],L"--private-prepare-proof-mock"))return worker_review::worker_main(argv[2],argv[3],argv[4],true);
    if(argc==2&&!wcscmp(argv[1],L"--sentinel-selftest"))return sentinel_review::run_mock_tests();
    if(argc==2&&!wcscmp(argv[1],L"--mock-sentinel-idle")){Sleep(10000);return 0;}
    if(argc==9&&!wcscmp(argv[1],L"--private-recovery-mock"))return sentinel_review::sentinel_main(true,argc,argv);
    if(argc==9&&!wcscmp(argv[1],L"--private-recovery-driver"))return sentinel_review::sentinel_main(false,argc,argv);
    if(argc==6&&!wcscmp(argv[1],L"--private-driver-worker"))return worker_review::worker_main(argv[2],argv[3],argv[4],false,argv[5]);
    // Public QA has no physical supervisor, approval-file or WCG probe entry.
#endif
    if(argc==2&&(!wcscmp(argv[1],L"--mock-rejected-carrier")||!wcscmp(argv[1],L"--mock-stale-play"))){
        if(NvAPI_Initialize()!=NVAPI_OK)return 2;int rc=mock_rejected_carrier(!wcscmp(argv[1],L"--mock-stale-play"));NvAPI_Unload();return rc;
    }
    if(argc==2&&!wcscmp(argv[1],L"--mock-supervise")){
        if(NvAPI_Initialize()!=NVAPI_OK)return 2;int rc=mock_supervise();NvAPI_Unload();return rc;
    }
    if(argc!=2||wcscmp(argv[1],L"--preflight-json")){
        fputs("Only --preflight-json and --mock-supervise are enabled; no live lease can be armed.\n",stderr);return 64;
    }
    const auto init=NvAPI_Initialize(); Shot a,b;
    bool ok=init==NVAPI_OK&&capture(a);
    if(ok){Sleep(100);ok=capture(b);}
    print_preflight(a,init,ok&&stable_lab_baseline(a,b)
#ifdef TVLED_NATIVE_REVIEW
       ,worker_review::saved_worker_process
#endif
    );
    if(init==NVAPI_OK)NvAPI_Unload();return ok?0:2;
}

#endif // TVLED_COMPILE_MUTATORS (compile only; no main)
