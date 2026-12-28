// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <cstdint>
#include <string>
#include <windows.h>

namespace tvled_v8::proof {
enum class Profile : uint32_t { hdr=1, ordinary=2, tagged=3 }; // timing-only; never NV7
struct Request {
    std::string nonce; uint64_t operation{}, deadline_ms{};
    Profile profile{};
    std::string baseline; // "" or exact complete snapshot SHA256
};
struct ProcessId { uint64_t pid{}, birth{}, session{}; };
struct Observation {
    uint64_t begin{},end{};int32_t status[9]{};
    char content_sha[65]{}, endpoint_sha[65]{};
};
struct Receipt {
    uint32_t magic{},version{},profile{},flags{};
    char nonce[33]{}, baseline[65]{};
    uint64_t operation{},deadline{};
    ProcessId controller{}, child{};
    Observation first{}, second{};
};
enum : uint32_t { complete=1, profile_match=2, separated=4, exact=8,
    baseline_match=16, identity_live=32, console_session=64, all=127 };
bool valid_request(const Request&,uint64_t now);
bool validate(const Request&, const Receipt&, ProcessId actual_controller,
    ProcessId actual_child, uint64_t launch_ms, uint64_t received_ms);
struct Result { Receipt receipt{}; uint32_t child_exit{}; bool read{},valid{}; };
Result observe(const std::wstring& trusted_observer_exe, const Request&);
// Independent GET evidence only. No output authority/permission issuance.
}
