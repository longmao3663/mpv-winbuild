// Compile-only real mutation proposal. Deliberately never linked into shipped
// or mock guard binary. Future developers must separately authorize, qualify
// and test actual rollback. Each public API invocation is ID re-gated.
#if defined(TVLED_COMPILE_MUTATORS)||defined(TVLED_NATIVE_REVIEW)
#include "tvled-prepare-contract.h"
#include "tvled-restore-contract.h"
#include "tvled-mode-contract.h"
#include "tvled-v7-exit-contract.h"
namespace native_mutators {
// Anonymous mapping inherited only by this lease's sentinel and bounded workers.
// Record intents before SET: an interrupted driver call has an unknown outcome.
// Never authorize another SET from a stale process or a previous lease.
enum Intent: LONG { touched_hdr=1, touched_wcg=2, touched_wire=4, entered=8, off_claimed=16, restore_started=32, stop_requested=64, regrant_claimed=128 };
struct Journal { volatile LONG flags; alignas(8) volatile LONG64 neutral_verified_tick; volatile LONG mode7_cc_plus_one; tvled_v7::NeutralProof neutral_proof; };
static Journal* journal=nullptr;
static bool mode_owner_session=false;
static HANDLE mode_owner_stop=nullptr,mode_owner_parent=nullptr;
static bool owner_alive_to_enter(uint64_t deadline){
    return mode_owner_session&&mode_owner_stop&&mode_owner_parent&&GetTickCount64()<deadline&&
        WaitForSingleObject(mode_owner_stop,0)==WAIT_TIMEOUT&&WaitForSingleObject(mode_owner_parent,0)==WAIT_TIMEOUT;
}
// Atomic linearization: STOP can defeat an entry claim; a winning entry
// claim is durable even if STOP/parent death races the native setter.
static bool claim_entry(Journal* j){
    if(!j)return false;
    LONG before=InterlockedCompareExchange(&j->flags,0,0);
    for(;;){
        if(before&(entered|stop_requested))return false;
        const LONG seen=InterlockedCompareExchange(&j->flags,before|entered,before);
        if(seen==before)return true;
        before=seen;
    }
}

// One monotonic grant generation, never another SET. STOP and OFF dominate.
static bool claim_regrant(Journal*j){
    if(!j)return false;
    LONG before=InterlockedCompareExchange(&j->flags,0,0);
    for(;;){
        if(!(before&entered)||(before&(stop_requested|off_claimed|regrant_claimed)))return false;
        const LONG seen=InterlockedCompareExchange(&j->flags,before|regrant_claimed,before);
        if(seen==before)return true;
        before=seen;
    }
}
static bool record_stop(HANDLE map,HANDLE stop){
    auto*j=static_cast<Journal*>(MapViewOfFile(map,FILE_MAP_WRITE,0,0,sizeof(Journal)));
    if(!j)return false;
    InterlockedOr(&j->flags,stop_requested);UnmapViewOfFile(j);
    return SetEvent(stop)!=FALSE;
}
static LONG flags(){return journal?InterlockedCompareExchange(&journal->flags,0,0):0;}
static bool claim(Intent op){
    if(!journal)return false;
    return !(InterlockedOr(&journal->flags,LONG(op)) & LONG(op));
}
static bool latest(const Shot& base,Shot& cur){
    return capture(cur)&&cur.identity&&cur.id==base.id;
}
static bool rgb8_full(const Shot& base,const Shot& c){
    return c.id==base.id&&same_timing(base,c)&&c.ai==ERROR_SUCCESS&&!c.adv.highDynamicRangeUserEnabled&&!c.hdr_active&&
        c.hc==NVAPI_OK&&c.cc==NVAPI_OK&&!c.adv.wideColorUserEnabled&&c.color.data.colorFormat==NV_COLOR_FORMAT_RGB&&
        c.color.data.bpc==NV_BPC_8&&c.color.data.colorimetry==NV_COLOR_COLORIMETRY_RGB&&c.color.data.dynamicRange==NV_DYNAMIC_RANGE_VESA&&
        c.adv.activeColorMode==DISPLAYCONFIG_ADVANCED_COLOR_MODE_SDR&&c.adv.bitsPerColorChannel==8&&c.adv.colorEncoding==DISPLAYCONFIG_COLOR_ENCODING_RGB;
}
// This adapter is compiled, but not enabled in the review binary.
class PrepareDriver final:public tvled_prepare::Ops {
    const Shot& base;volatile LONG* phase;
public:
    explicit PrepareDriver(const Shot& s,volatile LONG* p):base(s),phase(p){}
    void mark(tvled_prepare::Phase p)override{if(phase)InterlockedExchange(phase,LONG(p));}
    uint64_t now()override{return GetTickCount64();}
    void sleep(uint32_t ms)override{Sleep(ms);}
    tvled_prepare::Observation read()override{
        using namespace tvled_prepare;Shot c;Observation o{};
        bool got=capture(c);
        o.dc_status=c.dc;o.advanced_status=c.ai;o.nv_hdr_status=c.hc;o.nv_color_status=c.cc;
        if(auto m=source_mode(c)){o.desktop_w=m->width;o.desktop_h=m->height;o.desktop_pixel_format=U(m->pixelFormat);}
        if(auto t=target_signal(c)){o.signal_w=t->activeSize.cx;o.signal_h=t->activeSize.cy;}
        if(c.paths.size()==1){o.hz_num=c.paths[0].targetInfo.refreshRate.Numerator;o.hz_den=c.paths[0].targetInfo.refreshRate.Denominator;}
        if(!got||!c.identity)return o;
        if(!(base.id==c.id)){o.health=Health::different_target;return o;}
        if(!same_timing(base,c)){o.health=Health::timing_changed;return o;}
        if(c.ai!=ERROR_SUCCESS||c.hc!=NVAPI_OK||c.cc!=NVAPI_OK||c.adv.advancedColorLimitedByPolicy)return o;
        o.health=Health::valid;o.hdr_enabled=c.adv.highDynamicRangeUserEnabled;
        o.hdr_active=c.hdr_active;o.active_advanced_mode=U(c.adv.activeColorMode);o.wcg_supported=c.adv.wideColorSupported;o.wcg_user_enabled=c.adv.wideColorUserEnabled;
        o.nv_mode=U(c.hdr.hdrMode);o.os_encoding=U(c.adv.colorEncoding);o.os_bpc=c.adv.bitsPerColorChannel;
        o.nv_format=c.color.data.colorFormat;o.nv_colorimetry=c.color.data.colorimetry;
        o.nv_range=c.color.data.dynamicRange;o.nv_bpc=U(c.color.data.bpc);return o;
    }
    int32_t set_windows_hdr_off()override{
        Shot c;if(!latest(base,c)||c.ai!=ERROR_SUCCESS||!same_timing(base,c))return ERROR_INVALID_DATA;
        if(!accepted_hdr_baseline(c)||!color_equal(base,c))return ERROR_INVALID_DATA;
        auto x=req<DISPLAYCONFIG_SET_HDR_STATE>(DISPLAYCONFIG_DEVICE_INFO_SET_HDR_STATE,base.id.target_adapter,base.id.target);
        if(!claim(touched_hdr))return ERROR_ACCESS_DENIED;
        x.enableHdr=0;return DisplayConfigSetDeviceInfo(&x.header);
    }
    int32_t set_wcg_off()override{
        Shot c;if(!latest(base,c)||!same_timing(base,c)||c.ai!=ERROR_SUCCESS||
            c.hc!=NVAPI_OK||c.hdr.hdrMode!=NV_HDR_MODE_OFF||c.adv.highDynamicRangeUserEnabled||
            !base.adv.wideColorUserEnabled||!c.adv.wideColorSupported||!c.adv.wideColorUserEnabled)return ERROR_INVALID_DATA;
        auto x=req<DISPLAYCONFIG_SET_WCG_STATE>(DISPLAYCONFIG_DEVICE_INFO_SET_WCG_STATE,base.id.target_adapter,base.id.target);
        if(!claim(touched_wcg))return ERROR_ACCESS_DENIED;
        x.enableWcg=0;return DisplayConfigSetDeviceInfo(&x.header);
    }
    int32_t set_rgb8_full()override{
        Shot c;if(!latest(base,c)||!same_timing(base,c)||c.cc!=NVAPI_OK||c.hc!=NVAPI_OK||
            c.ai!=ERROR_SUCCESS||c.adv.highDynamicRangeUserEnabled||
            c.adv.activeColorMode!=DISPLAYCONFIG_ADVANCED_COLOR_MODE_SDR||c.adv.wideColorUserEnabled||
            c.hdr.hdrMode!=NV_HDR_MODE_OFF)return NVAPI_ERROR;
        auto wanted=c.color;wanted.version=NV_COLOR_DATA_VER;wanted.size=sizeof(wanted);wanted.cmd=NV_COLOR_CMD_SET;
        wanted.data.colorFormat=NV_COLOR_FORMAT_RGB;wanted.data.colorimetry=NV_COLOR_COLORIMETRY_RGB;
        wanted.data.dynamicRange=NV_DYNAMIC_RANGE_VESA;wanted.data.bpc=NV_BPC_8;
        wanted.data.colorSelectionPolicy=NV_COLOR_SELECTION_POLICY_USER;wanted.data.depth=NV_DESKTOP_COLOR_DEPTH_DEFAULT;
        if(!claim(touched_wire))return NVAPI_ERROR;
        return NvAPI_Disp_ColorControl(base.id.display,&wanted);
    }
};
tvled_prepare::Result prepare(const Shot& base,uint64_t deadline,volatile LONG* phase,bool require_rgb=true){
    PrepareDriver d(base,phase);return tvled_prepare::prepare(d,deadline,require_rgb);
}

struct ModeProof {
    int32_t set_status=-1;uint32_t pre_mask=0;
    tvled_mode::Observation before{},baseline{};
    tvled_mode::PollResult poll{};
    uint64_t elapsed=0;
};
static U timing_difference(const Shot&a,const Shot&b) {
    auto x=source_mode(a),y=source_mode(b);auto t=target_signal(a),u=target_signal(b);
    if(!x||!y||!t||!u)return 1;
    const auto &p=a.paths[0],&q=b.paths[0];U d=0;
    if(x->width!=y->width||x->height!=y->height)d|=1u<<1;
    if(x->pixelFormat!=y->pixelFormat)d|=1u<<2;
    if(x->position.x!=y->position.x||x->position.y!=y->position.y)d|=1u<<3;
    if(t->activeSize.cx!=u->activeSize.cx||t->activeSize.cy!=u->activeSize.cy)d|=1u<<4;
    if(t->totalSize.cx!=u->totalSize.cx||t->totalSize.cy!=u->totalSize.cy)d|=1u<<5;
    if(t->pixelRate!=u->pixelRate)d|=1u<<6;
    if(!rate_eq(t->hSyncFreq,u->hSyncFreq))d|=1u<<7;
    if(!rate_eq(t->vSyncFreq,u->vSyncFreq))d|=1u<<8;
    if(!rate_eq(p.targetInfo.refreshRate,q.targetInfo.refreshRate))d|=1u<<9;
    if(p.targetInfo.rotation!=q.targetInfo.rotation)d|=1u<<10;
    if(p.targetInfo.scaling!=q.targetInfo.scaling)d|=1u<<11;
    if(p.targetInfo.scanLineOrdering!=q.targetInfo.scanLineOrdering)d|=1u<<12;
    if(t->scanLineOrdering!=u->scanLineOrdering)d|=1u<<13;
    return d;
}
static tvled_mode::Observation mode_observation(const Shot&base,const Shot&s,bool got) {
    tvled_mode::Observation o{};
    o.adapter_hi=U(s.id.target_adapter.HighPart);o.adapter_lo=s.id.target_adapter.LowPart;
    o.source_id=s.id.source;o.target_id=s.id.target;o.nv_display=s.id.display;
    o.captured=got;o.identity_known=s.identity;o.identity_match=s.identity&&base.id==s.id;o.target_qualifies=s.target_qualifies;
    o.timing_match=same_timing(base,s);o.timing_diff=timing_difference(base,s);o.path_count=U(s.paths.size());
    o.dc=s.dc;o.adv=s.ai;o.nv_hdr=s.hc;o.nv_color=s.cc;o.limited_policy=s.adv.advancedColorLimitedByPolicy;
    o.hdr_user=s.adv.highDynamicRangeUserEnabled;o.hdr_active=s.hdr_active;o.wcg_user=s.adv.wideColorUserEnabled;
    o.current_mode=U(s.hdr.hdrMode);o.current_advanced_mode=U(s.adv.activeColorMode);o.os_encoding=U(s.adv.colorEncoding);o.os_bpc=s.adv.bitsPerColorChannel;
    o.color_format=s.color.data.colorFormat;o.colorimetry=s.color.data.colorimetry;o.color_range=s.color.data.dynamicRange;o.color_bpc=U(s.color.data.bpc);
    o.hdr_format=U(s.hdr.hdrColorFormat);o.hdr_range=U(s.hdr.hdrDynamicRange);o.hdr_bpc=U(s.hdr.hdrBpc);
    if(auto m=source_mode(s)){o.source_w=m->width;o.source_h=m->height;o.source_fmt=U(m->pixelFormat);o.source_x=m->position.x;o.source_y=m->position.y;}
    if(auto t=target_signal(s)){o.signal_w=t->activeSize.cx;o.signal_h=t->activeSize.cy;o.total_w=t->totalSize.cx;o.total_h=t->totalSize.cy;
        o.pixel_rate=t->pixelRate;o.hsync_num=t->hSyncFreq.Numerator;o.hsync_den=t->hSyncFreq.Denominator;
        o.vsync_num=t->vSyncFreq.Numerator;o.vsync_den=t->vSyncFreq.Denominator;o.signal_scan=U(t->scanLineOrdering);}
    if(s.paths.size()==1){const auto& p=s.paths[0].targetInfo;o.refresh_num=p.refreshRate.Numerator;o.refresh_den=p.refreshRate.Denominator;
        o.rotation=U(p.rotation);o.scaling=U(p.scaling);o.scan=U(p.scanLineOrdering);}
    return o;
}
static void print_mode_observation(const char* tag,const tvled_mode::Observation&o,U mask){
    trace_printf("target[%s] adapter=%08X:%08X source=%u target=%u nv_display=%u\n",tag,o.adapter_hi,o.adapter_lo,o.source_id,o.target_id,o.nv_display);
    trace_printf("mode-%s mask=0x%05X capture=%u identity_known=%u identity_match=%u target_qualifies=%u paths=%u timing_match=%u timing_diff=0x%04X "
           "dc=%d adv=%d nv_hdr_get=%d nv_color_get=%d policy=%u hdr_user=%u hdr_active=%u wcg=%u "
           "mode=%u advanced_mode=%u os_encoding=%u os_bpc=%u CC_format=%u CC_colorimetry=%u CC_range=%u CC_bpc=%u "
           "HDR_format=%u HDR_range=%u HDR_bpc=%u desktop=%ux%u fmt=%u pos=%d,%d signal=%ux%u total=%ux%u pixel_rate=%llu "
           "hsync=%u/%u vsync=%u/%u refresh=%u/%u rot=%u scale=%u scan=%u signal_scan=%u\n",
           tag,mask,o.captured,o.identity_known,o.identity_match,o.target_qualifies,o.path_count,o.timing_match,o.timing_diff,
           o.dc,o.adv,o.nv_hdr,o.nv_color,o.limited_policy,o.hdr_user,o.hdr_active,o.wcg_user,o.current_mode,o.current_advanced_mode,
           o.os_encoding,o.os_bpc,o.color_format,o.colorimetry,o.color_range,o.color_bpc,o.hdr_format,o.hdr_range,o.hdr_bpc,
           o.source_w,o.source_h,o.source_fmt,o.source_x,o.source_y,o.signal_w,o.signal_h,o.total_w,o.total_h,(unsigned long long)o.pixel_rate,
           o.hsync_num,o.hsync_den,o.vsync_num,o.vsync_den,o.refresh_num,o.refresh_den,o.rotation,o.scaling,o.scan,o.signal_scan);
}
class ModeReader final:public tvled_mode::Ops {
    const Shot&base;
public:
    explicit ModeReader(const Shot&s):base(s){}
    uint64_t now()override{return GetTickCount64();}
    void sleep(uint32_t ms)override{Sleep(ms);}
    tvled_mode::Observation read()override{Shot c;bool got=capture(c);return mode_observation(base,c,got);}
};

class RegrantReader final:public tvled_mode::Ops{
    const Shot&base;uint64_t deadline;
public:
    RegrantReader(const Shot&s,uint64_t d):base(s),deadline(d){}
    uint64_t now()override{return GetTickCount64();}
    void sleep(uint32_t ms)override{WaitForSingleObject(mode_owner_stop,ms);}
    tvled_mode::Observation read()override{
        if(!owner_alive_to_enter(deadline)||(flags()&(stop_requested|off_claimed)))return {};
        Shot cur;const bool got=capture(cur);auto obs=mode_observation(base,cur,got);
        if(!owner_alive_to_enter(deadline)||(flags()&(stop_requested|off_claimed)))return {};
        return obs;
    }
};
bool mode7_after_exclusive(const Shot&base,bool authenticated_child_ready,uint64_t deadline,ModeProof& proof){
    const auto start=GetTickCount64();auto finish=[&](bool ok){proof.elapsed=GetTickCount64()-start;return ok;};
    proof.baseline=mode_observation(base,base,true);
    // Only the independently approved fixed child can reach this worker.
    // No frame may Present before two fully matching actual readbacks.
    if(!mode_owner_session||!authenticated_child_ready||start>=deadline)return finish(false);
    Shot c;bool got=capture(c);proof.before=mode_observation(base,c,got);proof.pre_mask=tvled_mode::evaluate(proof.before,0);
    if(proof.pre_mask||GetTickCount64()>=deadline)return finish(false);
    NV_HDR_COLOR_DATA wanted{};wanted.version=NV_HDR_COLOR_DATA_VER;wanted.cmd=NV_HDR_CMD_SET;
    wanted.hdrMode=NV_HDR_MODE_DOLBY_VISION;wanted.hdrColorFormat=NV_COLOR_FORMAT_RGB;
    wanted.hdrDynamicRange=NV_DYNAMIC_RANGE_VESA;wanted.hdrBpc=NV_BPC_8;
    if(!owner_alive_to_enter(deadline)||!claim_entry(journal)||!owner_alive_to_enter(deadline))return finish(false);
    proof.set_status=NvAPI_Disp_HdrColorControl(base.id.display,&wanted);
    if(proof.set_status!=NVAPI_OK)return finish(false);
    ModeReader d(base);
    if(TVLED_V77_FILM_MANUAL==1){
        RegrantReader reader(base,deadline);
        proof.poll=tvled_mode::await_mode7(reader,deadline,true,300);
        if(!owner_alive_to_enter(deadline)||(flags()&(stop_requested|off_claimed)))proof.poll.exact=false;
    }else proof.poll=tvled_mode::await_mode7(d,deadline,TVLED_V75_FILM_MANUAL==1);
    if(proof.poll.exact&&TVLED_V75_FILM_MANUAL==1) InterlockedExchange(&journal->mode7_cc_plus_one,LONG(proof.poll.last.colorimetry+1));
    return finish(proof.poll.exact);
}
// Independent read-only gate. Caller proves that the original mode owner
// has exited and either the renderer acknowledged STOP_REQUIRED or its job
// is empty. No HDR/WCG/ColorControl SET may follow an uncertain intermediate.
static bool verify_post_owner_sdr(const Shot& base,uint64_t deadline,ModeProof& proof){
    const auto start=GetTickCount64();
    if(!journal||!(flags()&entered)||mode_owner_session||start>=deadline)return false;
    proof.baseline=mode_observation(base,base,true);
    Shot c;bool got=capture(c);
    proof.before=mode_observation(base,c,got);proof.pre_mask=tvled_v7::sdr_mask(proof.before);
    ModeReader reader(base);
    const auto neutral=tvled_v7::await_neutral_sdr(reader,deadline,&proof.before);
    proof.poll=neutral;proof.elapsed=GetTickCount64()-start;
    if(neutral.exact&&!neutral.fatal&&!neutral.timed_out){
        journal->neutral_proof=neutral;
        InterlockedExchange64(&journal->neutral_verified_tick,LONG64(neutral.completed_at));
    }
    return neutral.exact&&!neutral.fatal&&!neutral.timed_out;
}
static bool fresh_neutral(const Shot& base,const Shot& cur){
    if(!journal)return false;
    const auto tick=uint64_t(InterlockedCompareExchange64(&journal->neutral_verified_tick,0,0));
    const auto now=GetTickCount64();
    const auto a=mode_observation(base,base,true),b=mode_observation(base,cur,true);
    if(!tick)return false;
    const auto proof=journal->neutral_proof;
    if(uint64_t(InterlockedCompareExchange64(&journal->neutral_verified_tick,0,0))!=tick||proof.completed_at!=tick)return false;
    const LONG intents=flags();
    const bool authority=!mode_owner_session&&(intents&entered)&&(intents&touched_hdr)&&(intents&stop_requested);
    return tvled_v7::restore_action(a,proof,b,now,authority,false)==tvled_v7::RestoreAction::restore_original_hdr;
}
// Exact wire color is distinct from Windows-owned HDR10 metadata.
static bool wire_equal(const Shot& a,const Shot& b) {
    const auto &x=a.color.data,&y=b.color.data;
    const auto &u=a.hdr,&v=b.hdr;
    return a.ai==ERROR_SUCCESS&&b.ai==ERROR_SUCCESS&&a.cc==NVAPI_OK&&b.cc==NVAPI_OK&&a.hc==NVAPI_OK&&b.hc==NVAPI_OK&&
        a.adv.bitsPerColorChannel==b.adv.bitsPerColorChannel&&a.adv.colorEncoding==b.adv.colorEncoding&&
        x.colorFormat==y.colorFormat&&x.colorimetry==y.colorimetry&&x.dynamicRange==y.dynamicRange&&x.bpc==y.bpc&&
        x.colorSelectionPolicy==y.colorSelectionPolicy&&x.depth==y.depth&&
        u.hdrColorFormat==v.hdrColorFormat&&u.hdrDynamicRange==v.hdrDynamicRange&&u.hdrBpc==v.hdrBpc;
}
class RestoreDriver final:public tvled_restore::Ops {
    const Shot& base;uint64_t deadline;volatile LONG* phase;bool probe;
    bool current(Shot& c){
        return GetTickCount64()<deadline&&latest(base,c)&&c.target_qualifies&&same_timing(base,c)&&!c.adv.advancedColorLimitedByPolicy&&
            c.ai==ERROR_SUCCESS&&c.hc==NVAPI_OK&&c.cc==NVAPI_OK&&
            (c.hdr.hdrMode==NV_HDR_MODE_OFF||c.hdr.hdrMode==NV_HDR_MODE_UHDA);
    }
    static bool hdr_ready(const Shot& c){
        return c.hdr_active&&c.adv.highDynamicRangeUserEnabled&&c.hdr.hdrMode==NV_HDR_MODE_UHDA;
    }
public:
    RestoreDriver(const Shot& b,uint64_t d,volatile LONG* p,bool q):base(b),deadline(d),phase(p),probe(q){}
    void mark(tvled_restore::Phase p)override{if(phase)InterlockedExchange(phase,LONG(p));}
    uint64_t now()override{return GetTickCount64();}
    void sleep(unsigned ms)override{Sleep(ms);}
    tvled_restore::Observation read()override {
        using namespace tvled_restore;
        Shot c;Observation o{};
        if(!capture(c)||!c.identity)return o;
        if(!(c.id==base.id)||!c.target_qualifies){o.health=Health::different_target;return o;}
        if(c.ai!=ERROR_SUCCESS||c.hc!=NVAPI_OK||c.cc!=NVAPI_OK||c.adv.advancedColorLimitedByPolicy)return o;
        // Before our own HDR restore SET, an externally enabled HDR/WCG or
        // changed carrier is competing activity, not evidence of our restore.
        if((flags()&entered)&&!(flags()&restore_started)&&!fresh_neutral(base,c)){
            o.health=Health::different_target;return o;
        }
        o.health=Health::valid;o.hdr_on=hdr_ready(c);o.wcg_enabled=c.adv.wideColorUserEnabled;
        o.timing_match=same_timing(base,c);o.color_match=wire_equal(base,c);o.metadata_match=color_equal(base,c);
        o.mode=U(c.adv.activeColorMode);o.nv_mode=U(c.hdr.hdrMode);o.encoding=U(c.adv.colorEncoding);
        o.bpc=c.adv.bitsPerColorChannel;o.format=c.color.data.colorFormat;o.range=c.color.data.dynamicRange;o.nv_bpc=U(c.color.data.bpc);
        return o;
    }
    int32_t hdr_on()override{
        Shot c;if(!current(c)||!base.adv.highDynamicRangeUserEnabled||!c.adv.highDynamicRangeSupported)return ERROR_INVALID_DATA;
        // A successful SET without valid GET must never be retried. If HDR is
        // already user-enabled but not physically selected, wait/fail closed.
        if(flags()&entered){
            // A fresh neutral carrier is required immediately before this
            // one HDR write. Never accept external HDR ON as our restoration.
            if(!fresh_neutral(base,c)||!claim(restore_started))return ERROR_INVALID_DATA;
        }else if(c.adv.highDynamicRangeUserEnabled)return 0;
        if(!(flags()&touched_hdr)||c.hdr.hdrMode==NV_HDR_MODE_DOLBY_VISION)return ERROR_INVALID_DATA;
        auto request=req<DISPLAYCONFIG_SET_HDR_STATE>(DISPLAYCONFIG_DEVICE_INFO_SET_HDR_STATE,base.id.target_adapter,base.id.target);
        request.enableHdr=1;return DisplayConfigSetDeviceInfo(&request.header);
    }
    int32_t wcg(bool enabled)override{
        if((flags()&entered)&&!(flags()&restore_started))return ERROR_INVALID_DATA;
        Shot c;if(!current(c)||!base.adv.wideColorSupported||!c.adv.wideColorSupported||
            (!hdr_ready(c)&&!(probe&&!c.adv.highDynamicRangeUserEnabled&&c.hdr.hdrMode==NV_HDR_MODE_OFF&&
             c.adv.activeColorMode==DISPLAYCONFIG_ADVANCED_COLOR_MODE_SDR))||
            enabled!=bool(base.adv.wideColorUserEnabled))return ERROR_INVALID_DATA;
        if(bool(c.adv.wideColorUserEnabled)==enabled)return 0;
        if(!(flags()&touched_wcg)||c.hdr.hdrMode==NV_HDR_MODE_DOLBY_VISION)return ERROR_INVALID_DATA;
        auto request=req<DISPLAYCONFIG_SET_WCG_STATE>(DISPLAYCONFIG_DEVICE_INFO_SET_WCG_STATE,base.id.target_adapter,base.id.target);
        request.enableWcg=enabled;return DisplayConfigSetDeviceInfo(&request.header);
    }
    int32_t timing()override{
        Shot c;if(!current(c)||!hdr_ready(c))return ERROR_INVALID_DATA;
        if(same_timing(base,c))return 0;
        // V6 never changed timing. A foreign topology/timing is not ours to restore.
        return ERROR_INVALID_DATA;
    }
    int32_t color()override {
        if((flags()&entered)&&!(flags()&restore_started))return NVAPI_ERROR;
        Shot c;if(!current(c)||!hdr_ready(c)||!same_timing(base,c))return NVAPI_ERROR;
        if(wire_equal(base,c))return NVAPI_OK;
        const auto& x=base.color.data;const auto& y=c.color.data;
        const bool color_config_exact=(base.adv.colorEncoding==c.adv.colorEncoding&&base.adv.bitsPerColorChannel==c.adv.bitsPerColorChannel&&
            x.colorFormat==y.colorFormat&&x.colorimetry==y.colorimetry&&x.dynamicRange==y.dynamicRange&&x.bpc==y.bpc&&
            x.colorSelectionPolicy==y.colorSelectionPolicy&&x.depth==y.depth);
        const auto journal_flags=flags();
        const bool policy_matches=(x.colorSelectionPolicy==y.colorSelectionPolicy&&x.depth==y.depth)||
            ((journal_flags&touched_wire)&&y.colorSelectionPolicy==NV_COLOR_SELECTION_POLICY_USER&&y.depth==NV_DESKTOP_COLOR_DEPTH_DEFAULT);
        const bool known_carrier=policy_matches&&c.adv.wideColorUserEnabled==base.adv.wideColorUserEnabled&&
            c.adv.colorEncoding==DISPLAYCONFIG_COLOR_ENCODING_RGB&&c.adv.bitsPerColorChannel==8&&
            y.colorFormat==NV_COLOR_FORMAT_RGB&&y.dynamicRange==NV_DYNAMIC_RANGE_VESA&&y.bpc==NV_BPC_8&&
            (y.colorimetry==NV_COLOR_COLORIMETRY_RGB||y.colorimetry==NV_COLOR_COLORIMETRY_BT2020RGB);
        const auto action=tvled_lab::wire_action(lab_baseline(base),same_timing(base,c),hdr_ready(c),
            known_carrier,color_config_exact,journal_flags&touched_hdr,journal_flags&touched_wire);
        if(action==tvled_lab::WireAction::wait)return NVAPI_OK;
        if(action!=tvled_lab::WireAction::restore)return NVAPI_ERROR;
        auto wanted=base.color;wanted.version=NV_COLOR_DATA_VER;wanted.size=sizeof(wanted);wanted.cmd=NV_COLOR_CMD_SET;
        return NvAPI_Disp_ColorControl(base.id.display,&wanted);
    }
};
tvled_restore::Result restore_after_child_exited(const Shot&base,bool stopped,uint64_t deadline,volatile LONG* phase,bool probe=false){
    if(!stopped||!journal||!accepted_hdr_baseline(base)) {
        tvled_restore::Result r;r.failure=tvled_restore::Failure::target_changed;return r;
    }
    const bool was_entered=flags()&entered;
    if(was_entered){
        Shot cur;
        if(!latest(base,cur)||!fresh_neutral(base,cur)){
            tvled_restore::Result r;r.failure=tvled_restore::Failure::mode_not_off;return r;
        }
        // Restore HDR from the verified ordinary SDR state FIRST. WCG and
        // physical format follow that HDR restore, never before it.
        probe=false;
    }
    RestoreDriver d(base,deadline,phase,probe);return tvled_restore::restore(d,base.adv.wideColorUserEnabled,deadline,probe);
}
// The child must already have promised no more Present. It keeps the same
// full-screen carrier until disarm is proven. A single MODE_OFF attempt is
// permitted; if GET remains mode7 (seen on this driver), never send DISARMED.
// The independent sentinel will subsequently restore Windows HDR.
bool disarm_while_child_held(const Shot& base,uint64_t deadline,ModeProof& proof){
    const auto start=GetTickCount64();auto finish=[&](bool ok){proof.elapsed=GetTickCount64()-start;return ok;};
    proof.baseline=mode_observation(base,base,true);
    auto sample=[&](Shot& c){bool got=capture(c);return mode_observation(base,c,got);};
    Shot c;if(start>=deadline)return finish(false);
    proof.before=sample(c);proof.pre_mask=tvled_mode::evaluate(proof.before,7);
    ModeReader d(base);
    const bool was_entered=flags()&entered;
    if(was_entered){
        if(!mode_owner_session)return finish(false);
        const tvled_v7::ExitFacts facts{true,true,true,bool(flags()&off_claimed)};
        const auto action=tvled_v7::exit_action(proof.before,facts);
        if(action==tvled_v7::ExitAction::verify_neutral_sdr||action==tvled_v7::ExitAction::wait_read){
            proof.poll=tvled_v7::await_sdr(d,deadline);return finish(proof.poll.exact);
        }
        if(action!=tvled_v7::ExitAction::issue_off_once)return finish(false);
    }else {
        if(!tvled_mode::verified_disarmed(proof.before))return finish(false);
        proof.poll=tvled_mode::await_off(d,deadline);return finish(proof.poll.exact);
    }
    auto wanted=c.hdr;wanted.hdrMode=NV_HDR_MODE_OFF;wanted.cmd=NV_HDR_CMD_SET;wanted.version=NV_HDR_COLOR_DATA_VER;
    // A crashed worker may have submitted OFF already. The sentinel may
    // then observe, but never retry the setter. Negative status is uncertain.
    if(claim(off_claimed))proof.set_status=NvAPI_Disp_HdrColorControl(base.id.display,&wanted);
    // This is only a pre-exit receipt. Authoritative proof is independent
    // NV0 / SDR0 / RGB8-neutral reads after this same owner process exits.
    proof.poll=tvled_v7::await_sdr(d,deadline);return finish(proof.poll.exact);
}

}
#endif
