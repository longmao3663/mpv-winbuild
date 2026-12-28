// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "tvled-v8-p6-native-timing.h"
#include <memory>
#include <string>
namespace tvled_v8::p6_session_observer {
using p6_native_timing::Actor;
using p6_native_timing::Pair;
using p6_native_timing::Profile;
struct TargetCalls {
    std::optional<int> sizes, paths, source_name, target_name, display_id;
    unsigned active_paths{};
};
struct SampleMeta {
    TargetCalls first, last;
    int init{}; std::optional<int> unload;
    std::string reason;
};
struct CaptureMeta {
    SampleMeta first{},second{};
    uint64_t received_ms{};
    // Canonical bounded response payload, including both complete decoded
    // snapshots, target GET statuses, session key, op and sequence. Contains
    // the local private endpoint path: for durable local audit only.
    std::vector<uint8_t> canonical_wire;
};
// This object only obtains read-only complete physical-display API states.
// No physical action, permission, owner lock, or recovery authority is issued.
class Session {
    struct Impl;
    std::unique_ptr<Impl> impl;
public:
    Session();
    ~Session();
    Session(const Session&)=delete;
    Session& operator=(const Session&)=delete;
    bool start(const std::wstring& trusted_exe,const std::string& sha256,
        uint64_t nonce_hi,uint64_t nonce_lo,uint64_t generation,uint64_t absolute_session_until);
    Actor actor() const;
    bool live() const;
    bool capture(uint64_t strictly_new_op,Profile expected,uint64_t absolute_deadline,
        Pair& out,const HdmiLinkState* exact_expected=nullptr,CaptureMeta* meta=nullptr);
    bool transition(uint64_t op,p6_native_timing::Action,bool rejected,uint64_t deadline,
                    Pair&,CaptureMeta&);
    bool capture_any(uint64_t strictly_new_op,uint64_t absolute_deadline,
        Pair& out,const HdmiLinkState* exact_expected=nullptr,CaptureMeta* meta=nullptr);
    // Caller owns this DuplicateHandle of the already authenticated process.
    void* duplicate_observer_handle() const;
    void close();
private:
    bool capture_impl(uint64_t,unsigned,uint64_t,Pair&,const HdmiLinkState*,CaptureMeta*);
};
int child_entry(int argc,wchar_t** argv);
}
