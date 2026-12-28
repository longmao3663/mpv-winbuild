// SPDX-License-Identifier: GPL-2.0-or-later
// Isolated P6 timing-only backend. Compile/link audit only; no live CLI path.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <nvapi.h>
#include <algorithm>
#include <cstdio>
#include <cwchar>
#include <cstring>
#include <string>
#include <vector>
#include "tvled-v8-p6-native-timing.h"
#include "tvled-v8-p6-synthetic.h"
#include "tvled-link-observer.inc"

#ifndef TVLED_P6_PHYSICAL_AUTHORITY
#define TVLED_P6_PHYSICAL_AUTHORITY 0
#endif
#if TVLED_P6_PHYSICAL_AUTHORITY
#error P6 physical authority is not implemented or qualified in this candidate.
#endif

namespace p6_candidate {
using namespace tvled_v8;
using namespace tvled_v8::p6_native_timing;
struct NvSession {
    NvAPI_Status rc=NvAPI_Initialize();
    NvSession()=default;NvSession(const NvSession&)=delete;NvSession&operator=(const NvSession&)=delete;
    ~NvSession(){if(ok())NvAPI_Unload();}
    bool ok()const{return rc==NVAPI_OK;}
};
Actor actual_actor(){
    FILETIME b{},e{},k{},u{};DWORD pid=GetCurrentProcessId(),session{};
    if(!GetProcessTimes(GetCurrentProcess(),&b,&e,&k,&u)||!ProcessIdToSessionId(pid,&session))return {};
    return {pid,(uint64_t(b.dwHighDateTime)<<32)|b.dwLowDateTime,session};
}
// No issuer, no constructor from a mock contract, no environment override,
// no CLI entry to the backend. The bool is retained to permit native-link
// audit of the gated backend without pretending a real session is qualified.
class NativeAuthority {
    bool independent_processes_qualified{};
    bool owner_lock_qualified{};
    bool one_shot_consent{};
public:
    bool permits(const Binding&key,uint64_t until)const {
        return independent_processes_qualified&&owner_lock_qualified&&one_shot_consent&&
            actual_actor()==key.owner&&GetTickCount64()<until;
    }
    static constexpr bool minted=false;
};
struct DiskRecord {
    uint32_t magic=0x50364e54,version=1,action{},kind{};
    uint64_t nonce_hi{},nonce_lo{},generation{},op{},pid{},birth{},session{},event_ms{};
    int32_t status{};
};
class DurableJournal {
    HANDLE file;
public:
    explicit DurableJournal(HANDLE h):file(h){}
    bool append(const Binding&key,Action a,uint64_t op,unsigned kind,int status,uint64_t until,uint64_t&flushed);
};
bool DurableJournal::append(const Binding&key,Action a,uint64_t op,unsigned kind,int status,uint64_t until,uint64_t&flushed){
    if(!file||file==INVALID_HANDLE_VALUE||GetTickCount64()>=until)return false;
    const auto writer=actual_actor();
    if(!(writer==key.owner))return false;
    DiskRecord r{};r.action=static_cast<unsigned>(a);r.kind=kind;r.nonce_hi=key.nonce_hi;
    r.nonce_lo=key.nonce_lo;r.generation=key.generation;r.op=op;r.pid=writer.pid;r.birth=writer.birth;
    r.session=writer.session;r.event_ms=GetTickCount64();r.status=status;
    LARGE_INTEGER zero{};DWORD written{};
    if(!SetFilePointerEx(file,zero,nullptr,FILE_END)||!WriteFile(file,&r,sizeof(r),&written,nullptr)||
        written!=sizeof(r)||!FlushFileBuffers(file))return false;
    flushed=GetTickCount64();return flushed<until&&flushed>=r.event_ms;
}
class NativeTimingDevice {
    NvSession nv;
    Binding binding{};
    std::optional<Transaction> transaction;
    HdmiLinkState original{},ordinary{},tagged{};
    LUID adapter{};unsigned target{},display{};
    bool configured{},ordinary_sealed{},tagged_sealed{},revert_sealed{},uncertain{};
    std::array<bool,4> attempted{};
    std::array<bool,4> acknowledged{};
    uint64_t next_op{};
    int hdr_state(bool on);
    bool public_recipe(NV_CUSTOM_DISPLAY&out);
    int trial(const NV_CUSTOM_DISPLAY& in);
    int revert();
public:
    bool configure(const Binding&key,const NativeAuthority&authority,const Pair&baseline,uint64_t proof_op);
    bool stop(const Actor&sentinel,bool authenticated,const NativeAuthority&authority);
    HdmiLinkState read();
    bool seal_state(Profile p,const Pair&independent,uint64_t proof_op,const NativeAuthority&authority);
    bool dispatch(Action a,uint64_t op,const Pair&pre,const NativeAuthority&authority,DurableJournal&journal);
};
HdmiLinkState NativeTimingDevice::read(){
    if(!nv.ok())return {};
    const auto r=obs::capture(true);return r.link.stable_target?r.link:HdmiLinkState{};
}
bool NativeTimingDevice::configure(const Binding&key,const NativeAuthority&authority,const Pair&baseline_pair,uint64_t proof_op){
    const auto&baseline=baseline_pair.second.value;
    if(configured||!nv.ok()||!authority.permits(key,key.lease_until)||!profile(baseline,Profile::original_hdr)||
        !p6::exact_snapshot(baseline,read()))return false;
    transaction.emplace(key);
    if(!transaction->begin(baseline_pair,proof_op,GetTickCount64()))return false;
    const auto&id=*baseline.identity.value;
    if(!(id.adapter_hi||id.adapter_lo)||!id.nv_id||!id.hdmi||id.path.empty())return false;
    binding=key;original=baseline;adapter.HighPart=static_cast<LONG>(id.adapter_hi);adapter.LowPart=id.adapter_lo;
    target=id.target_id;display=id.nv_id;configured=true;return true;
}
int NativeTimingDevice::hdr_state(bool on){
    DISPLAYCONFIG_SET_HDR_STATE r{};r.header.type=DISPLAYCONFIG_DEVICE_INFO_SET_HDR_STATE;
    r.header.size=sizeof(r);r.header.adapterId=adapter;r.header.id=target;r.enableHdr=on?1:0;
    return static_cast<int>(DisplayConfigSetDeviceInfo(&r.header));
}
bool NativeTimingDevice::public_recipe(NV_CUSTOM_DISPLAY&out){
    NV_TIMING_INPUT q{};q.version=NV_TIMING_INPUT_VER;q.type=NV_TIMING_OVERRIDE_CURRENT;
    NV_TIMING t{};
    if(NvAPI_DISP_GetTiming(display,&q,&t)!=NVAPI_OK||t.HVisible!=3840||t.VVisible!=2160||
        t.HTotal!=5500||t.VTotal!=2250||t.HFrontPorch!=1276||t.VFrontPorch!=8||
        t.HSyncWidth!=88||t.VSyncWidth!=10||t.HBorder||t.VBorder||t.HSyncPol||t.VSyncPol||
        t.interlaced||t.pclk!=29670||t.etc.rrx1k!=23976||t.etc.rr!=24||t.etc.aspect!=0x100009||
        t.etc.rep!=1||t.etc.flag)return false;
    out={};out.version=NV_CUSTOM_DISPLAY_VER;out.width=t.HVisible;out.height=t.VVisible;
    out.depth=32;out.colorFormat=NV_FORMAT_A8R8G8B8;out.srcPartition={0,0,1,1};out.xRatio=1;out.yRatio=1;
    // Reconstruct only documented public fields from actual CURRENT GET.
    // status/name are observation fields with undocumented bit semantics;
    // no guessed magic or private tag, no reserved flag, no hw-only modeset.
    out.timing.HVisible=t.HVisible;out.timing.HBorder=t.HBorder;out.timing.HFrontPorch=t.HFrontPorch;
    out.timing.HSyncWidth=t.HSyncWidth;out.timing.HTotal=t.HTotal;out.timing.HSyncPol=t.HSyncPol;
    out.timing.VVisible=t.VVisible;out.timing.VBorder=t.VBorder;out.timing.VFrontPorch=t.VFrontPorch;
    out.timing.VSyncWidth=t.VSyncWidth;out.timing.VTotal=t.VTotal;out.timing.VSyncPol=t.VSyncPol;
    out.timing.interlaced=t.interlaced;out.timing.pclk=t.pclk;out.timing.etc.rr=t.etc.rr;
    out.timing.etc.rrx1k=t.etc.rrx1k;out.timing.etc.aspect=t.etc.aspect;out.timing.etc.rep=t.etc.rep;
    return true;
}
int NativeTimingDevice::trial(const NV_CUSTOM_DISPLAY&in){
    NvU32 ids[]{display};auto value=in;return NvAPI_DISP_TryCustomDisplay(ids,1,&value);
}
int NativeTimingDevice::revert(){NvU32 ids[]{display};return NvAPI_DISP_RevertCustomDisplayTrial(ids,1);}
bool NativeTimingDevice::stop(const Actor&sentinel,bool authenticated,const NativeAuthority&authority){
    return configured&&!uncertain&&transaction&&authority.permits(binding,binding.recovery_until)&&
        transaction->stop(sentinel,authenticated,GetTickCount64());
}
bool NativeTimingDevice::seal_state(Profile p,const Pair&independent,uint64_t proof_op,const NativeAuthority&authority){
    const auto&independent_pair=independent.second.value;
    // Consume precisely the same transaction contract as the pure test.
    // An actual authenticated process transport/authority issuer is missing.
    if(!configured||uncertain||!transaction||!authority.permits(binding,binding.recovery_until)||
        !same_target(original,independent_pair)||!p6::exact_snapshot(independent_pair,read())||
        !profile(independent_pair,p)||!transaction->settle(independent,proof_op,GetTickCount64())) {
        uncertain=true;return false;
    }
    if(p==Profile::ordinary&&acknowledged[0]&&!attempted[1]){
        ordinary=independent_pair;ordinary_sealed=true;return true;
    }
    if(p==Profile::tagged&&acknowledged[1]&&!attempted[2]&&ordinary_sealed&&
       tagged_delta_only(ordinary,independent_pair)){
        tagged=independent_pair;tagged_sealed=true;return true;
    }
    if(p==Profile::ordinary&&acknowledged[2]&&p6::exact_snapshot(ordinary,independent_pair)){
        revert_sealed=true;return true;
    }
    if(p==Profile::original_hdr&&acknowledged[3])return p6::exact_snapshot(original,independent_pair);
    return false;
}
bool NativeTimingDevice::dispatch(Action a,uint64_t op,const Pair&pre,const NativeAuthority&authority,DurableJournal&journal){
    const unsigned k=static_cast<unsigned>(a);
    if(k>=attempted.size()||!configured||uncertain||!transaction||attempted[k]||op<=next_op)return false;
    const uint64_t until=k<2?binding.lease_until:binding.recovery_until;
    if(!authority.permits(binding,until))return false;
    auto current=read();
    if(!p6::exact_snapshot(pre.second.value,current))return false;
    NV_CUSTOM_DISPLAY recipe{};
    switch(a){
    case Action::hdr_off:
        if(!p6::exact_snapshot(original,current))return false;
        break;
    case Action::try_timing:
        if(!acknowledged[0]||!ordinary_sealed||!p6::exact_snapshot(ordinary,current)||!public_recipe(recipe))return false;
        break;
    case Action::revert_timing:
        if(!acknowledged[1]||!tagged_sealed||!p6::exact_snapshot(tagged,current))return false;
        break;
    case Action::restore_hdr:
        if(!acknowledged[0]||!ordinary_sealed||(attempted[1]&&(!acknowledged[2]||!revert_sealed))||
           !p6::exact_snapshot(ordinary,current))return false;
        break;
    }
    const uint64_t observed_now=GetTickCount64();
    uint64_t intent_flushed{},receipt_flushed{};
    if(!journal.append(binding,a,op,1,0,until,intent_flushed)) {uncertain=true;return false;}
    // A durable record is not a grant. The same authenticated Pair and
    // Transaction gate decide if this exact owner may issue this action.
    if(!authority.permits(binding,until)||
       !transaction->issue(a,pre,op,observed_now,actual_actor(),true,true,intent_flushed,GetTickCount64())||
       !authority.permits(binding,until)){uncertain=true;return false;}
    attempted[k]=true;next_op=op;
    int rc=ERROR_INVALID_FUNCTION;
    switch(a){
    case Action::hdr_off:rc=hdr_state(false);break;
    case Action::try_timing:rc=trial(recipe);break;
    case Action::revert_timing:rc=revert();break;
    case Action::restore_hdr:rc=hdr_state(true);break;
    }
    const uint64_t returned=GetTickCount64();
    const bool receipt=journal.append(binding,a,op,2,rc,until,receipt_flushed);
    if(!transaction->receipt(op,actual_actor(),rc,returned,receipt_flushed,receipt,true)){
        uncertain=true;return false;
    }
    acknowledged[k]=true;return true; // not proof of a display state; seal_state still required
}

struct MockSession {
    Binding key{11,22,33,16000,24000,{101,1,4},{102,2,4},{103,3,4}};
    Transaction tx{key};uint64_t now=1000,op{},seq{},last_action{};
    Pair pair(Profile p){
        const uint64_t n=++op;
        auto a=synthetic(p,now+1,now+3),b=synthetic(p,now+108,now+110);
        now+=111;
        return {{key.nonce_hi,key.nonce_lo,key.generation,n,++seq,key.observer,a,true,true},
                {key.nonce_hi,key.nonce_lo,key.generation,n,++seq,key.observer,b,true,true}};
    }
    bool begin(){auto p=pair(Profile::original_hdr);return tx.begin(p,op,now);}
    bool issue(Action a,Profile p,bool owner_alive=true){
        auto pre=pair(p);last_action=op;
        auto time=now;now+=10;
        return tx.issue(a,pre,op,time,key.owner,owner_alive,true,time+5,now);
    }
    bool receipt(std::optional<int> status=0){
        now+=10;auto returned=now;now+=10;
        return tx.receipt(last_action,key.owner,status,returned,now,true,true);
    }
    bool settle(Profile p){auto post=pair(p);return tx.settle(post,op,now);}
    bool prepare(){return begin()&&issue(Action::hdr_off,Profile::original_hdr)&&receipt()&&settle(Profile::ordinary);}
    bool tagged(){return prepare()&&issue(Action::try_timing,Profile::ordinary)&&receipt()&&settle(Profile::tagged);}
    bool stop(){return tx.stop(key.sentinel,true,now);}
    bool reverted(){return tagged()&&stop()&&issue(Action::revert_timing,Profile::tagged)&&receipt()&&settle(Profile::ordinary);}
};
int tests(){
    unsigned passed=0;
    auto check=[&](bool ok,const char*name){std::printf("%s %s backend=mock physical_authority=0\n",name,ok?"PASS":"FAIL");if(ok)++passed;return ok;};
    {MockSession s; if(!check(s.reverted()&&s.issue(Action::restore_hdr,Profile::ordinary)&&s.receipt()&&
        s.settle(Profile::original_hdr)&&s.tx.phase()==Phase::restored&&s.tx.count()==4,"normal-order"))return 1;}
    {MockSession s;if(!check(s.prepare()&&s.stop()&&s.issue(Action::restore_hdr,Profile::ordinary)&&s.receipt()&&
        s.settle(Profile::original_hdr)&&s.tx.count()==2,"cancel-before-trial"))return 1;}
    {MockSession s;if(!check(s.begin()&&s.issue(Action::hdr_off,Profile::original_hdr)&&!s.receipt(-1)&&
        s.tx.phase()==Phase::unresolved&&!s.issue(Action::try_timing,Profile::ordinary),"prepare-set-failed"))return 1;}
    {MockSession s;if(!check(s.begin()&&s.issue(Action::hdr_off,Profile::original_hdr)&&s.receipt()&&
        !s.settle(Profile::original_hdr)&&s.tx.phase()==Phase::unresolved,"prepare-not-ordinary"))return 1;}
    {MockSession s;if(!check(s.stop()&&!s.begin()&&s.tx.count()==0,"stop-before-begin"))return 1;}
    {MockSession s;if(!check(s.begin()&&s.stop()&&!s.issue(Action::hdr_off,Profile::original_hdr)&&
        s.tx.count()==0,"stop-before-hdr-off"))return 1;}
    {MockSession s;if(!check(s.prepare()&&s.issue(Action::try_timing,Profile::ordinary)&&
        s.tx.cancel_reservation(s.op)&&s.stop()&&s.issue(Action::restore_hdr,Profile::ordinary)&&
        s.receipt()&&s.settle(Profile::original_hdr),"stop-at-dispatch"))return 1;}
    {MockSession s;if(!check(s.prepare()&&s.issue(Action::try_timing,Profile::ordinary)&&s.receipt()&&
        s.settle(Profile::ordinary)&&s.tx.phase()==Phase::untagged_trial&&s.stop()&&
        s.issue(Action::revert_timing,Profile::ordinary)&&s.receipt()&&s.settle(Profile::ordinary)&&
        s.issue(Action::restore_hdr,Profile::ordinary)&&s.receipt()&&s.settle(Profile::original_hdr),
        "untagged-revert-once"))return 1;}
    {MockSession s;bool ok=s.prepare()&&s.issue(Action::try_timing,Profile::ordinary)&&s.receipt();
        auto p=s.pair(Profile::tagged);++p.first.value.color.value->range;++p.second.value.color.value->range;
        if(!check(ok&&!s.tx.settle(p,s.op,s.now)&&s.tx.phase()==Phase::unresolved,"foreign-delta"))return 1;}
    {MockSession s;if(!check(s.prepare()&&s.issue(Action::try_timing,Profile::ordinary)&&s.receipt(-187)&&
        s.settle(Profile::ordinary)&&s.stop()&&s.issue(Action::restore_hdr,Profile::ordinary)&&s.receipt()&&
        s.settle(Profile::original_hdr),"rejected-unchanged-no-revert"))return 1;}
    {MockSession s;if(!check(s.prepare()&&s.issue(Action::try_timing,Profile::ordinary)&&s.receipt(-187)&&
        !s.settle(Profile::tagged)&&s.tx.phase()==Phase::unresolved,"rejected-changed-unknown"))return 1;}
    for(int failure=0;failure<2;++failure){MockSession s;bool ok=s.prepare()&&s.issue(Action::try_timing,Profile::ordinary);
        if(failure==0)ok=ok&&!s.receipt(-7);
        if(failure==1)ok=ok&&!s.receipt(std::nullopt);

        if(!check(ok&&s.tx.phase()==Phase::unresolved&&s.tx.count()==2&&
            !s.issue(Action::revert_timing,Profile::tagged),failure==0?"try-error":"try-no-receipt"))return 1;}
    {MockSession s;bool ok=s.prepare()&&s.issue(Action::try_timing,Profile::ordinary)&&s.receipt();
        auto p=s.pair(Profile::tagged);p.first.value.avi.status=p.second.value.avi.status=-1;
        if(!check(ok&&!s.tx.settle(p,s.op,s.now)&&s.tx.phase()==Phase::unresolved,"tag-incomplete"))return 1;}
    {MockSession s;if(!check(s.tagged()&&s.stop()&&s.issue(Action::revert_timing,Profile::tagged)&&!s.receipt(-8)&&
        s.tx.phase()==Phase::unresolved&&!s.issue(Action::restore_hdr,Profile::ordinary),"revert-error"))return 1;}
    {MockSession s;if(!check(s.reverted()&&s.issue(Action::restore_hdr,Profile::ordinary)&&!s.receipt(-9)&&
        s.tx.phase()==Phase::unresolved,"hdr-restore-error"))return 1;}
    {MockSession s;bool ok=s.reverted()&&s.issue(Action::restore_hdr,Profile::ordinary)&&s.receipt();
        if(!check(ok&&!s.settle(Profile::ordinary)&&s.tx.phase()==Phase::unresolved,"hdr-restore-not-exact"))return 1;}
    {MockSession s;auto p=s.pair(Profile::original_hdr);++p.second.reader.birth;
        if(!check(!s.tx.begin(p,s.op,s.now)&&s.tx.phase()==Phase::unresolved,"foreign-observer-birth"))return 1;}
    {MockSession s;if(!check(s.tagged()&&s.stop()&&!s.issue(Action::revert_timing,Profile::tagged,false)&&
        s.tx.phase()==Phase::unresolved,"owner-death-no-revert"))return 1;}
    {MockSession s;bool ok=s.tagged()&&s.stop();s.now=16000;
        if(!check(ok&&s.issue(Action::revert_timing,Profile::tagged)&&s.receipt()&&s.settle(Profile::ordinary)&&
            s.issue(Action::restore_hdr,Profile::ordinary)&&s.receipt()&&s.settle(Profile::original_hdr),"absolute-recovery-window"))return 1;}
    {MockSession s;bool ok=s.prepare();s.now=16000;
        if(!check(ok&&!s.issue(Action::try_timing,Profile::ordinary)&&s.tx.error()==Result::deadline,"expired-entry"))return 1;}
    {MockSession s;bool ok=s.prepare();auto p=s.pair(Profile::ordinary);
        auto then=s.now;s.now+=251;
        if(!check(ok&&!s.tx.issue(Action::try_timing,p,s.op,then,s.key.owner,true,true,then+240,s.now),
            "durable-intent-made-get-stale"))return 1;}
    std::printf("p6_timing_contract_cases=%u physical_setter_calls=0 physical_authority=0\n",passed);
    return 0;
}
}
int wmain(int argc,wchar_t**argv){
    if(argc==2&&!std::wcscmp(argv[1],L"--p6-native-selftest"))return p6_candidate::tests();
    if(argc==2&&!std::wcscmp(argv[1],L"--p6-status")){
        std::puts("P6 timing-only isolated candidate: native_link_possible=1 physical_output=disabled authority=unissued");
        return 0;
    }
    // No flag, nonce, consent text or environment variable can authorize
    // a setter in this binary, including the native audit configuration.
    std::puts("P6 physical operation rejected: independent native authority unissued; no display writes");
    return 64;
}
