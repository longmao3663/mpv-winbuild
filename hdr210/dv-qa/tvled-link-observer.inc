// Included only by the standalone observer. All driver/OS operations are reads.
namespace obs {
using namespace tvled_v8;
struct Calls {
    std::optional<int> sizes,paths,source_name,target_name,display_id;
    unsigned active_paths{};
};
struct Result {
    HdmiLinkState link;
    Calls first,last;
    int init{}; std::optional<int> unload;
    std::string reason;
};
template<typename T> T request(DISPLAYCONFIG_DEVICE_INFO_TYPE type,LUID luid,unsigned id) {
    T v{}; v.header.type=type;v.header.size=sizeof(T);v.header.adapterId=luid;v.header.id=id;return v;
}
static bool same(LUID a,LUID b) {return a.LowPart==b.LowPart&&a.HighPart==b.HighPart;}
static std::string utf8(const wchar_t* s) {
    const int n=WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,s,-1,nullptr,0,nullptr,nullptr);
    if(n<2)return {};
    std::string out(n,'\0');if(!WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,s,-1,out.data(),n,nullptr,nullptr))return {};
    out.pop_back();return out;
}
static bool capture_target(Calls &c, LinkIdentity &id, OsTiming &os,std::string &why) {
    UINT32 np{},nm{}; std::vector<DISPLAYCONFIG_PATH_INFO> p;std::vector<DISPLAYCONFIG_MODE_INFO> m;
    for(unsigned i=0;i<4;++i){
        c.sizes=GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS,&np,&nm);
        if(*c.sizes){why="sizes_failed";return false;}
        if(!np||np>128||!nm||nm>1024){why="invalid_query_capacity";return false;}
        p.resize(np);m.resize(nm);
        c.paths=QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS,&np,p.data(),&nm,m.data(),nullptr);
        if(*c.paths==ERROR_INSUFFICIENT_BUFFER)continue;
        break;
    }
    if(!c.paths||*c.paths){why="query_paths_failed";return false;}
    c.active_paths=np;
    if(np!=1){why="not_exactly_one_active_target";return false;}
    auto &s=p[0].sourceInfo;auto &t=p[0].targetInfo;
    if(!t.targetAvailable||!(p[0].flags&DISPLAYCONFIG_PATH_ACTIVE)||!same(s.adapterId,t.adapterId)||s.modeInfoIdx>=nm||t.modeInfoIdx>=nm){
        why="target_or_mode_unavailable";return false;
    }
    auto &sm=m[s.modeInfoIdx];auto &tm=m[t.modeInfoIdx];
    if(sm.infoType!=DISPLAYCONFIG_MODE_INFO_TYPE_SOURCE||sm.id!=s.id||!same(sm.adapterId,s.adapterId)||
       tm.infoType!=DISPLAYCONFIG_MODE_INFO_TYPE_TARGET||tm.id!=t.id||!same(tm.adapterId,t.adapterId)){why="inconsistent_mode_identity";return false;}
    auto sn=request<DISPLAYCONFIG_SOURCE_DEVICE_NAME>(DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME,s.adapterId,s.id);
    auto tn=request<DISPLAYCONFIG_TARGET_DEVICE_NAME>(DISPLAYCONFIG_DEVICE_INFO_GET_TARGET_NAME,t.adapterId,t.id);
    c.source_name=DisplayConfigGetDeviceInfo(&sn.header);c.target_name=DisplayConfigGetDeviceInfo(&tn.header);
    if(*c.source_name||*c.target_name){why="source_or_target_name_failed";return false;}
    auto gdi=utf8(sn.viewGdiDeviceName),path=utf8(tn.monitorDevicePath);
    if(gdi.empty()||path.empty()||gdi.find_first_not_of("0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz.\\")!=gdi.npos){why="invalid_device_name";return false;}
    NvU32 nv{}; c.display_id=NvAPI_DISP_GetDisplayIdByDisplayName(gdi.c_str(),&nv);
    if(*c.display_id||!nv){why="nv_id_unavailable";return false;}
    id={unsigned(t.adapterId.HighPart),t.adapterId.LowPart,s.id,t.id,nv,t.outputTechnology==DISPLAYCONFIG_OUTPUT_TECHNOLOGY_HDMI,gdi,path};
    const auto &src=sm.sourceMode;const auto &sig=tm.targetMode.targetVideoSignalInfo;
    os.width=sig.activeSize.cx;os.height=sig.activeSize.cy;os.total_width=sig.totalSize.cx;os.total_height=sig.totalSize.cy;
    os.refresh_num=sig.vSyncFreq.Numerator;os.refresh_den=sig.vSyncFreq.Denominator;os.desktop_width=src.width;os.desktop_height=src.height;
    os.desktop_x=src.position.x;os.desktop_y=src.position.y;os.desktop_pixel_format=unsigned(src.pixelFormat);os.pclk_hz=sig.pixelRate;
    os.path_num=t.refreshRate.Numerator;os.path_den=t.refreshRate.Denominator;os.rotation=unsigned(t.rotation);os.scaling=unsigned(t.scaling);
    os.scanline=unsigned(sig.scanLineOrdering);os.hfreq_num=sig.hSyncFreq.Numerator;os.hfreq_den=sig.hSyncFreq.Denominator;os.path_technology=unsigned(t.outputTechnology);
    return true;
}
static void observed_fields(HdmiLinkState &s,const LinkIdentity &id) {
    LUID l{};l.HighPart=LONG(id.adapter_hi);l.LowPart=id.adapter_lo;
    auto a=request<DISPLAYCONFIG_GET_ADVANCED_COLOR_INFO_2>(DISPLAYCONFIG_DEVICE_INFO_GET_ADVANCED_COLOR_INFO_2,l,id.target_id);
    s.windows.status=DisplayConfigGetDeviceInfo(&a.header);
    if(!*s.windows.status)s.windows.value=WindowsLink{bool(a.highDynamicRangeUserEnabled),bool(a.wideColorUserEnabled),bool(a.highDynamicRangeSupported),
      bool(a.wideColorSupported),bool(a.advancedColorLimitedByPolicy),unsigned(a.activeColorMode),unsigned(a.colorEncoding),a.bitsPerColorChannel};
    NV_HDR_COLOR_DATA hdr{};hdr.version=NV_HDR_COLOR_DATA_VER;hdr.cmd=NV_HDR_CMD_GET;
    s.hdr.status=NvAPI_Disp_HdrColorControl(id.nv_id,&hdr);
    if(!*s.hdr.status)s.hdr.value=HdrRead{unsigned(hdr.hdrMode),unsigned(hdr.hdrColorFormat),unsigned(hdr.hdrDynamicRange),unsigned(hdr.hdrBpc)};
    NV_COLOR_DATA col{};col.version=NV_COLOR_DATA_VER;col.size=sizeof(col);col.cmd=NV_COLOR_CMD_GET;
    s.color.status=NvAPI_Disp_ColorControl(id.nv_id,&col);
    if(!*s.color.status){auto &k=col.data;s.color.value=ColorRead{unsigned(k.colorFormat),unsigned(k.dynamicRange),unsigned(k.colorimetry),
        unsigned(k.bpc),unsigned(k.colorSelectionPolicy),unsigned(k.depth)};}
    NV_DISPLAY_OUTPUT_MODE om{};s.output.status=NvAPI_Disp_GetOutputMode(id.nv_id,&om);if(!*s.output.status)s.output.value=unsigned(om);
    NV_TIMING_INPUT ti{};ti.version=NV_TIMING_INPUT_VER;ti.type=NV_TIMING_OVERRIDE_CURRENT;
    NV_TIMING t{};s.timing.status=NvAPI_DISP_GetTiming(id.nv_id,&ti,&t);
    if(!*s.timing.status){
        const char* nm=reinterpret_cast<const char*>(t.etc.name);size_t n=0;while(n<sizeof(t.etc.name)&&nm[n])++n;
        s.timing.value=LinkTiming{t.HVisible,t.VVisible,t.HTotal,t.VTotal,t.HBorder,t.VBorder,t.HFrontPorch,t.VFrontPorch,t.HSyncWidth,t.VSyncWidth,
          t.HSyncPol,t.VSyncPol,t.interlaced,t.pclk,t.etc.rrx1k,t.etc.status,t.etc.flag,t.etc.rr,t.etc.aspect,t.etc.rep,std::string(nm,n)};
    }
    NV_GET_VRR_INFO v{};v.version=NV_GET_VRR_INFO_VER;s.vrr.status=NvAPI_Disp_GetVRRInfo(id.nv_id,&v);
    if(!*s.vrr.status)s.vrr.value=VrrRead{bool(v.bIsVRREnabled),bool(v.bIsDisplayInVRRMode),bool(v.bIsVRRPossible),bool(v.bIsVRRRequested),bool(v.bIsVRRIndicatorEnabled)};
    if(id.hdmi){
        NV_INFOFRAME_DATA f{};f.version=NV_INFOFRAME_DATA_VER;f.size=sizeof(f);f.cmd=NV_INFOFRAME_CMD_GET;
        constexpr NvU8 avi_packet_selector=2; // NV_INFOFRAME_TYPE_AVI in older NVIDIA display SDKs; this SDK types this field as NvU8 without a named selector. Not HDMI wire type 0x82.
        f.type=avi_packet_selector;
        s.avi.status=NvAPI_Disp_InfoFrameControl(id.nv_id,&f);if(!*s.avi.status){auto &k=f.infoframe.video;
          s.avi.value=AviRead{k.vic,k.colorSpace,k.colorimetry,k.extendedColorimetry,k.rgbQuantizationRange,k.yccQuantizationRange,k.pixelRepeat,k.itContent,k.contentTypes};}
    }
}
static Result capture(bool caller_owns_nvapi=false){
    Result r{};auto &s=r.link;s.begin_ms=GetTickCount64();r.init=caller_owns_nvapi ? NVAPI_OK : NvAPI_Initialize();
    if(r.init==NVAPI_OK){
        LinkIdentity id{},end{};OsTiming os{},final_os{};
        if(capture_target(r.first,id,os,r.reason)){
            s.identity={0,id};s.os_timing={0,os};observed_fields(s,id);
            if(capture_target(r.last,end,final_os,r.reason)){
                if(!(id==end))r.reason="identity_changed"; else if(!(os==final_os))r.reason="os_timing_changed"; else s.stable_target=true;
            }
        }
        if (!caller_owns_nvapi) r.unload=NvAPI_Unload();
    }else r.reason="nvapi_initialize_failed";
    s.end_ms=GetTickCount64();return r;
}
} // namespace obs