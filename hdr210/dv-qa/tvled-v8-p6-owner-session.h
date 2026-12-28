// SPDX-License-Identifier: GPL-2.0-or-later
// Reusable Win32 owner/sentinel/one-shot journal. No display APIs or physical grant.
#pragma once
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <array>
#include <cstdint>
#include <string>
#include <vector>
#include <optional>
namespace tvled_v8::p6_owner_session {
using Bytes32=std::array<unsigned char,32>;
struct Identity { uint64_t pid{},birth{},session{};
    bool valid() const; bool operator==(const Identity&)const;
};
struct Nonce {uint64_t hi{},lo{};bool operator==(const Nonce&)const;};
struct Binding {
    Nonce nonce{};uint64_t generation{},start_ms{},entry_until{},recovery_until{};
    Identity owner{},sentinel{},controller{},observer{};
    Bytes32 endpoint{};
    bool valid()const;
};
struct Handle {
    HANDLE h{};
    Handle()=default;explicit Handle(HANDLE v):h(v){}
    ~Handle();Handle(Handle&&)noexcept;Handle& operator=(Handle&&)noexcept;
    Handle(const Handle&)=delete;Handle&operator=(const Handle&)=delete;
    bool ok()const;void reset();
};
Identity identify(HANDLE h);
Identity current_identity();
bool same_image(HANDLE h);
class RetainedProcess {
    Handle process;
    Identity bound{};
    std::wstring expected_image;
public:
    RetainedProcess()=default;
    RetainedProcess(RetainedProcess&&)=default;RetainedProcess&operator=(RetainedProcess&&)=default;
    static RetainedProcess open_verified(const Identity&);
    static RetainedProcess adopt_verified(Handle&&,const Identity&,const std::wstring& image={});
    bool live()const;
    bool dead()const;
    HANDLE get()const{return process.h;}
    const Identity& identity()const{return bound;}
};
class OwnerLock {
    Handle app,target,guard;
    DWORD thread{};
    bool app_owned{},target_owned{},local_owned{},guard_owned{};
public:
    OwnerLock()=default;~OwnerLock();
    OwnerLock(const OwnerLock&)=delete;OwnerLock&operator=(const OwnerLock&)=delete;
    bool acquire(const Bytes32&);
    bool holds_current_thread()const;
};
enum class StopTrigger:uint32_t { none,user_cancel,lease_expired,control_dead,owner_dead };
struct StopWire {
    uint32_t magic{},version{};
    Nonce nonce{};uint64_t generation{},sequence{},entry_until{},recovery_until{},issued_ms{};
    Identity actor{},owner{},controller{};
    Bytes32 endpoint{};
    StopTrigger trigger{};
    uint32_t reserved{};
    Bytes32 mac{};
};
struct StopChannel {
    Binding binding{};
    Bytes32 secret{};
    volatile LONG ready{},published{},ack{},dispatch{};
    StopWire stop{};
};
bool random_nonce(Nonce&);
bool random_secret(Bytes32&);
bool sha256(const void*,size_t,Bytes32&);
bool seal_stop(const Binding&,const Bytes32&,StopTrigger,uint64_t issued,StopWire&);
bool verify_stop(const Binding&,const Bytes32&,const RetainedProcess&sentinel,
                 const StopWire&,uint64_t now);
bool request_stop(StopChannel&,const RetainedProcess&sentinel,StopWire&,uint64_t now);
// The sentinel uses only retained owner/control handles + its own actual
// process identity. It never calls hardware and cannot revoke a dead owner.
DWORD sentinel_wait(StopChannel&,const RetainedProcess&owner,const RetainedProcess&controller,
                    HANDLE cancel,HANDLE ready,HANDLE stopped,HANDLE acknowledged);
struct LaunchedRole {Handle process,thread;Identity actor{};};
bool launch_suspended(const std::wstring& exe,const std::wstring& args,
                      const std::vector<HANDLE>& whitelist,LaunchedRole&,bool attach_current_console=false);
std::wstring hex_nonce(Nonce);
std::wstring hex_digest(const Bytes32&);
std::wstring handle_argument(HANDLE);
enum class Kind:uint32_t {baseline=1,consent=2,intent=3,receipt=4,observation=5,stop=6,mock_consent=7,session=8,terminal=9,dispatch_proof=10,not_dispatched=11,qa_operator_consent=12};
struct RecordHeader {
    uint32_t magic{},version{};
    Kind kind{};uint32_t size{};
    Nonce nonce{};uint64_t generation{},sequence{},operation{},begin_ms{},end_ms{},written_ms{};
    Identity actor{},writer{};
    Bytes32 endpoint{},payload_sha{},header_sha{};
};
class EvidenceJournal {
    Handle file;
    Binding binding{};
    uint64_t seq{};
    bool baseline{},consent{},manual_consent{},qa_operator_consent{},poisoned{};
    bool append_raw(Kind,uint64_t,const Identity&,uint64_t,uint64_t,const void*,size_t,uint64_t,uint64_t&);
public:
    static constexpr size_t max_payload=65536;
    static constexpr bool physical_authority=false;
    bool create_new(const std::wstring&,const Binding&);
    bool append(Kind,uint64_t,const Identity&,uint64_t,uint64_t,const void*,size_t,uint64_t,uint64_t&);
    bool consume_mock_once(const std::wstring&,uint64_t until,uint64_t&flushed);
    bool consume_console_once(uint64_t until,uint64_t&flushed);
    bool consume_qa_once(const std::wstring& image,const std::wstring& id,const std::string& self_sha,
                         const std::string& roles_sha,uint64_t until,uint64_t&flushed);
    bool operator_consent_recorded()const{return (manual_consent||qa_operator_consent)&&!poisoned;}
    bool consent_recorded()const{return consent&&!poisoned;}
    bool manual_consent_recorded()const{return manual_consent&&!poisoned;}
    static std::wstring consent_text(Nonce);
};

// Owner is the current dedicated process; controller and observer must be
// separately retained live actors. start() does not acquire physical authority.
class OwnerSession {
    OwnerLock lock;
    RetainedProcess controller,observer,sentinel;
    Handle owner_handle,mapping,cancel,ready,stopped,ack;
    StopChannel* channel{};
    Binding bound{};
    Bytes32 stop_key{};
    bool stop_verified{},finished{};
    bool proof(StopWire&)const;
public:
    OwnerSession()=default;~OwnerSession();
    OwnerSession(const OwnerSession&)=delete;OwnerSession&operator=(const OwnerSession&)=delete;
    bool start(RetainedProcess&& control,RetainedProcess&& observed,const Bytes32&endpoint,
               uint64_t entry_ms,uint64_t recovery_ms,const std::wstring&exe);
    bool start(RetainedProcess&&control,RetainedProcess&&observed,const Bytes32&endpoint,
               Nonce nonce,uint64_t generation,uint64_t absolute_entry,uint64_t absolute_recovery,
               const std::wstring&exe);
    const Binding& binding()const{return bound;}
    bool entry_ready()const;
    volatile LONG* dispatch_word()const{return channel?&channel->dispatch:nullptr;}
    bool commit_entry(LONG ordinal)const;
    bool recovery_ready()const;
    bool request_stop();
    bool wait_stop(StopWire&,uint64_t until);
    bool acknowledge();
    HANDLE sentinel_handle()const{return sentinel.get();}
    static constexpr bool physical_authority=false;
};
int sentinel_entry(int argc,wchar_t**argv);

} // namespace
