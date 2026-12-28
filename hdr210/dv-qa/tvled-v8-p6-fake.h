// SPDX-License-Identifier: GPL-2.0-or-later
// Compiled only into a separate process test. No native device implementation.
#pragma once
#if !defined(TVLED_P63_FAKE) || TVLED_P6_MANUAL_QUALIFIED
#error Mutually exclusive P6 backends
#endif
#include "tvled-v8-p6-synthetic.h"
#include <cwchar>
namespace obs {
struct Calls {std::optional<int> sizes=0,paths=0,source_name=0,target_name=0,display_id=0;unsigned active_paths=1;};
struct Result {tvled_v8::HdmiLinkState link;Calls first,last;int init{};std::optional<int> unload=0;std::string reason;};
namespace nt=tvled_v8::p6_native_timing;
inline HANDLE mapping{};
struct State {LONG value,next;LONG64 ready;};
inline State* state{};
inline std::wstring fault;
inline bool connect(uint64_t hi,uint64_t lo,bool owner){
    auto name=L"Local\\P63.Synthetic."+std::to_wstring(hi)+L"."+std::to_wstring(lo);
    mapping=owner?CreateFileMappingW(INVALID_HANDLE_VALUE,nullptr,PAGE_READWRITE,0,sizeof(State),name.c_str()):
                  OpenFileMappingW(FILE_MAP_READ,FALSE,name.c_str());
    if(!mapping||(owner&&GetLastError()==ERROR_ALREADY_EXISTS))return false;
    state=static_cast<State*>(MapViewOfFile(mapping,owner?FILE_MAP_WRITE:FILE_MAP_READ,0,0,sizeof(State)));
    return state!=nullptr;
}
inline Result capture(){
    Result r;const auto now=GetTickCount64();
    const LONG value=now>=uint64_t(state->ready)?state->next:state->value;
    const auto profile=(value==3||value==5)?nt::Profile::tagged:
                       value>=4?nt::Profile::ordinary:nt::Profile(value);
    r.link=nt::synthetic(profile,now,now);
    if(value==4){r.link.hdr.value->mode=2;*r.link.output.value=1;}
    if(value==5){r.link.avi.value->colorimetry=3;r.link.avi.value->extended_colorimetry=6;}
    if(value==6){r.link.windows.value->hdr_user=true;r.link.windows.value->active_mode=2;
                 r.link.avi.value->extended_colorimetry=6;}
    if(value==7)r.link.avi.status=-1;
    if(value==8)++r.link.identity.value->target_id;
    r.link.identity.value->path="fixture-SNYB905";
    if(value==3)++r.link.color.value->range;
    return r;
}
}
#ifndef TVLED_P63_ROLES
namespace tvled_v8::p6_session_device {
struct TimingOnlyDevice {
    bool read_obs(obs::Result&out){out=obs::capture();return true;}
    bool prepare(const HdmiLinkState&){return obs::fault!=L"prepare";}
    template<class Guard>std::optional<int> dispatch(p6_native_timing::Action a,const HdmiLinkState&,const Guard&commit){
        using p6_native_timing::Action;
        if(!commit())return std::nullopt;
        std::printf("SIM dispatch=%u owner=%lu physical_setters=0\n",unsigned(a),GetCurrentProcessId());std::fflush(stdout);
        LONG value=1;
        if(a==Action::try_timing){
            if(obs::fault==L"reject")return -187;
            if(obs::fault==L"ambiguous")return -7;
            value=obs::fault==L"drift"?3:obs::fault==L"unchanged"?1:2;
        }
        if(a==Action::revert_timing&&obs::fault==L"revert-error")return -8;
        if(a==Action::restore_hdr)value=0;
        obs::state->value=obs::state->next;
        obs::state->next=value;
        LONG64 delay=obs::fault==L"delay"?350:0;
        if(obs::fault==L"mixed"&&a!=Action::revert_timing){
            obs::state->value=a==Action::hdr_off?4:a==Action::try_timing?5:6;
            delay=850;
        }
        if(a==Action::try_timing){
            if(obs::fault==L"mixed-stuck")obs::state->next=5;
            if(obs::fault==L"get-error")obs::state->next=7;
            if(obs::fault==L"target-loss")obs::state->next=8;
        }
        InterlockedExchange64(&obs::state->ready,LONG64(GetTickCount64())+delay);
        if(a==Action::try_timing&&obs::fault==L"hang")Sleep(24000);
        if(a==Action::try_timing&&obs::fault==L"owner-death")ExitProcess(91);
        return 0;
    }
};
}
#endif
