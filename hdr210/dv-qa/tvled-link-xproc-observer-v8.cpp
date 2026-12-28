// SPDX-License-Identifier: GPL-2.0-or-later
// V8 read-only cross-process preflight. No device owner, renderer, setters,
// recovery permission, display request, or authority issuance is defined here.
// Reuse the reviewed GET source and its complete JSON serialization.
#include "tvled-v8-native-contract.h"
#define main v8_original_single_observer_main
#include "tvled-link-observer-v8.cpp"
#undef main
#include <bcrypt.h>

namespace {
uint64_t birth(HANDLE process) {
    FILETIME created{},exit{},kernel{},user{};
    if (!GetProcessTimes(process,&created,&exit,&kernel,&user)) return 0;
    return (uint64_t(created.dwHighDateTime)<<32)|created.dwLowDateTime;
}
bool nonce(const char* s) {
    if (!s || std::strlen(s)!=32) return false;
    for (;*s;++s)
        if (!((*s>='0'&&*s<='9')||(*s>='a'&&*s<='f'))) return false;
    return true;
}
std::string fingerprint(const std::string& path) {
    BCRYPT_ALG_HANDLE a{};
    BCRYPT_HASH_HANDLE h{};
    DWORD object_bytes=0,returned=0;
    std::vector<UCHAR> backing;
    UCHAR digest[32]{};
    std::string result;
    if (BCryptOpenAlgorithmProvider(&a,BCRYPT_SHA256_ALGORITHM,nullptr,0)<0) return {};
    if (BCryptGetProperty(a,BCRYPT_OBJECT_LENGTH,reinterpret_cast<PUCHAR>(&object_bytes),
                          sizeof(object_bytes),&returned,0)>=0 && returned==sizeof(object_bytes) &&
        object_bytes>0 && object_bytes<1048576) {
        backing.resize(object_bytes);
        if (BCryptCreateHash(a,&h,backing.data(),object_bytes,nullptr,0,0)>=0 &&
            BCryptHashData(h,reinterpret_cast<PUCHAR>(const_cast<char*>(path.data())),
                           static_cast<ULONG>(path.size()),0)>=0 &&
            BCryptFinishHash(h,digest,sizeof(digest),0)>=0) {
            constexpr char hex[]="0123456789abcdef";
            for (auto b:digest) { result.push_back(hex[b>>4]); result.push_back(hex[b&15]); }
        }
    }
    if (h) BCryptDestroyHash(h);
    BCryptCloseAlgorithmProvider(a,0);
    return result;
}
std::string sony_name(const tvled_v8::HdmiLinkState& link) {
    if (!link.stable_target||!link.identity.known()) return {};
    const auto& id=*link.identity.value;
    if (!id.hdmi||id.path.empty()) return {};
    LUID l{};l.HighPart=LONG(id.adapter_hi);l.LowPart=id.adapter_lo;
    auto t=obs::request<DISPLAYCONFIG_TARGET_DEVICE_NAME>(DISPLAYCONFIG_DEVICE_INFO_GET_TARGET_NAME,l,id.target_id);
    if (DisplayConfigGetDeviceInfo(&t.header)!=ERROR_SUCCESS ||
        obs::utf8(t.monitorDevicePath)!=id.path ||
        _wcsnicmp(t.monitorFriendlyDeviceName,L"SONY TV",7)!=0) return {};
    return obs::utf8(t.monitorFriendlyDeviceName);
}
}

int main(int argc,char** argv) {
    using namespace tvled_v8;
    if (argc!=6||std::strcmp(argv[1],"--observe-session")||!nonce(argv[2])) return 64;
    uint64_t controller_pid{},controller_birth{},slot{};
    if (!native::decimal_token(argv[3],controller_pid)||!controller_pid||controller_pid>MAXDWORD||
        !native::decimal_token(argv[4],controller_birth)||!controller_birth||
        !native::decimal_token(argv[5],slot)||slot<1||slot>2) return 64;
    HANDLE controller=OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION|SYNCHRONIZE,FALSE,DWORD(controller_pid));
    if (!controller) return 3;
    const uint64_t self_birth=birth(GetCurrentProcess());
    DWORD controller_session=MAXDWORD, child_session=MAXDWORD;
    const DWORD console_session=WTSGetActiveConsoleSessionId();
    const bool sessions_known=ProcessIdToSessionId(DWORD(controller_pid),&controller_session)&&
        ProcessIdToSessionId(GetCurrentProcessId(),&child_session);
    const bool same_session=sessions_known&&controller_session==child_session;
    const bool on_console=same_session&&console_session!=MAXDWORD&&child_session==console_session;
    const bool initial=self_birth&&birth(controller)==controller_birth&&
        WaitForSingleObject(controller,0)==WAIT_TIMEOUT;
    if (!initial) { CloseHandle(controller); return 3; }

    const auto a=obs::capture();
    const std::string name=sony_name(a.link);
    const auto endpoint=a.link.identity.known()?fingerprint(a.link.identity.value->path):std::string{};
    Sleep(150);
    const auto b=obs::capture();
    const auto last_name=sony_name(b.link);
    const auto last_path=b.link.identity.known()?fingerprint(b.link.identity.value->path):std::string{};
    DWORD final_controller_session=MAXDWORD, final_child_session=MAXDWORD;
    const bool session_stable=ProcessIdToSessionId(DWORD(controller_pid),&final_controller_session)&&
        ProcessIdToSessionId(GetCurrentProcessId(),&final_child_session)&&
        sessions_known&&controller_session==final_controller_session&&child_session==final_child_session&&
        console_session==WTSGetActiveConsoleSessionId();
    const bool live=birth(controller)==controller_birth&&WaitForSingleObject(controller,0)==WAIT_TIMEOUT;
    CloseHandle(controller);
    const bool p1=native::profile(a.link,native::State::original_hdr);
    const bool p2=native::profile(b.link,native::State::original_hdr);
    const bool separated=b.link.begin_ms>=a.link.end_ms
        && b.link.begin_ms-a.link.end_ms>=100; // same kernel monotonic clock
    const bool complete=p6::complete(a.link)&&p6::complete(b.link);
    const bool same=complete&&p6::exact_snapshot(a.link,b.link);
    const bool sony=!name.empty()&&name==last_name&&endpoint.size()==64&&endpoint==last_path;
    // Read-only diagnostics; intentionally not a transport, owner or sentinel receipt.
    std::cout<<std::boolalpha;
    {
        Obj j;
        j.s("schema","yu.tvled.v8.crossprocess-readonly.v1");
        j.s("session",argv[2]);j.f("slot",slot);
        j.f("controller_pid",controller_pid);j.f("controller_birth",controller_birth);
        j.f("child_pid",GetCurrentProcessId());j.f("child_birth",self_birth);
        j.f("controller_windows_session",controller_session);
        j.f("child_windows_session",child_session);j.f("active_console_session",console_session);
        j.f("same_windows_session",same_session);j.f("active_console_session_matches",on_console);
        j.f("windows_session_stable",session_stable);
        j.f("controller_identity_live",live);j.f("complete",complete);
        j.f("samples_separated_100ms",separated);j.f("same_full_snapshot",same);
        j.f("baseline_profile_1",p1);j.f("baseline_profile_2",p2);
        j.f("sony_identity_stable",sony);j.s("sony_name",name);
        j.s("endpoint_path_sha256",endpoint);
        j.f("software_precheck",live&&session_stable&&same_session&&on_console&&separated&&same&&sony&&p1&&p2);
        j.f("writes_display",false);j.f("authority_issued",false);
        j.key("physical_dv");std::cout<<"null";j.key("physical_picture");std::cout<<"null";
        j.key("sample1");dump(a);j.key("sample2");dump(b);
    }
    std::cout<<'\n';
    return live&&session_stable&&same_session&&on_console&&separated&&same&&sony&&p1&&p2?0:2;
}
