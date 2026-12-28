// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
// Per-trial owner-only transport. No hardware authority. All control handles
// are independent from supervisor HMAC mailboxes and original stream15 stdin.
#include "p1-supervisor-journal-win.h"
#include "p1-app-trial-wire.h"
#include "../tvled-v8-p6-owner-session.h"
#include <bcrypt.h>
#include <array>
#include <string>
#include <string_view>
#include <type_traits>
#include <optional>
#include <vector>
#include <algorithm>
#include <cstring>
namespace p1trial {
namespace sv=tvled_p1::supervision;
namespace os=tvled_v8::p6_owner_session;
inline constexpr uint64_t hard_cap_ms=sv::max_session_ms;
inline constexpr std::wstring_view approved_root=LR"(D:\tvled-workspace\br_dev_dv\qa\p1-play-sessions)";
inline std::string leaf_for(const sv::Nonce& nonce){
    std::string s="p1-hdmi-";const char* hex="0123456789abcdef";
    for(auto b:nonce){s+=hex[b>>4];s+=hex[b&15];}return s;
}
inline std::string exact_endpoint(std::string value){
    const std::string head="wasapi/",prefix="{0.0.0.00000000}.";
    if(!value.starts_with(head))return {};
    value.erase(0,head.size());if(value.starts_with(prefix))value.erase(0,prefix.size());
    if(value.size()!=38||value.front()!='{'||value.back()!='}')return {};
    for(size_t i=1;i<37;++i){
        if(i==9||i==14||i==19||i==24){if(value[i]!='-')return {};}
        else if(!((value[i]>='0'&&value[i]<='9')||(value[i]>='a'&&value[i]<='f')||(value[i]>='A'&&value[i]<='F')))return {};
    }
    return head+prefix+value;
}
template<size_t N> inline bool fixed(std::array<char,N>& a,const std::string& s){
    if(s.empty()||s.size()>=N)return false;a.fill(0);std::copy(s.begin(),s.end(),a.begin());return true;
}
template<size_t N> inline std::string text(const std::array<char,N>& a){
    auto z=std::find(a.begin(),a.end(),0);if(z==a.end()||std::find_if(z,a.end(),[](char c){return c!=0;})!=a.end())return {};
    return {a.begin(),z};
}
struct Manifest {
    uint64_t magic=0x5955503154524c32ULL;
    sv::Binding binding{};sv::Actor issuer{};sv::Digest cohort{};
    std::array<char,41> leaf{};std::array<char,80> endpoint{};
    p1app::Media media{};sv::Digest media_identity{};
    uint64_t hard_cap{};sv::Digest mac{};
    std::string endpoint_id()const{return text(endpoint);}
    std::wstring approved_leaf()const{auto x=text(leaf);return {x.begin(),x.end()};}
    bool valid(uint64_t now)const {
        if(magic!=0x5955503154524c32ULL||!binding.valid()||!issuer.valid()||!sv::nonzero(cohort)||
           hard_cap!=hard_cap_ms||binding.hard_until-binding.start_ms>hard_cap||now<binding.start_ms||now>=binding.hard_until||
           text(leaf)!=leaf_for(binding.key.nonce)||!media.valid()||!sv::nonzero(media_identity)||
           endpoint_id().empty()||exact_endpoint(endpoint_id())!=endpoint_id())return false;
        for(const auto& a:{binding.owner,binding.observer,binding.controller,binding.watchdog})
            if(a.image!=issuer.image||a.session!=issuer.session||a.pid==issuer.pid)return false;
        return true;
    }
};
static_assert(std::is_trivially_copyable_v<Manifest>);
// Never MAC native struct padding or pointer values.
inline std::vector<uint8_t> wire(const Manifest& m){
    std::vector<uint8_t> s;
    auto bytes=[&](const auto& a){s.insert(s.end(),a.begin(),a.end());};
    auto num=[&](uint64_t n){for(unsigned i=0;i<8;i++){s.push_back(uint8_t(n));n>>=8;}};
    auto actor=[&](const sv::Actor& a){num(a.pid);num(a.birth);num(a.session);bytes(a.image);};
    num(m.magic);auto& k=m.binding.key;bytes(k.nonce);num(k.run);bytes(k.target);bytes(k.baseline);bytes(k.approval);
    actor(m.binding.owner);actor(m.binding.controller);actor(m.binding.observer);actor(m.binding.watchdog);actor(m.issuer);
    num(m.binding.start_ms);num(m.binding.hard_until);bytes(m.cohort);bytes(m.leaf);bytes(m.endpoint);bytes(m.media.kind);bytes(m.media.playlist);bytes(m.media.path);bytes(m.media_identity);num(m.hard_cap);
    return s;
}
inline bool sign(Manifest& m,const sv::Digest& secret){
    auto msg=wire(m);
    return sv::nonzero(secret)&&BCryptHash(BCRYPT_HMAC_SHA256_ALG_HANDLE,const_cast<PUCHAR>(secret.data()),ULONG(secret.size()),
        msg.data(),ULONG(msg.size()),m.mac.data(),ULONG(m.mac.size()))==0;
}
inline bool authenticate(Manifest m,const sv::Digest& secret){
    auto sig=m.mac;if(!sign(m,secret))return false;unsigned diff=0;
    for(size_t i=0;i<sig.size();++i)diff|=sig[i]^m.mac[i];return diff==0;
}
inline std::optional<Manifest> make_manifest(const sv::Binding& binding,const sv::Actor& issuer,const sv::Digest& cohort,
            const std::wstring& leaf,const std::string& endpoint,const p1app::Media& media,const sv::Digest& identity,const sv::Digest& secret,uint64_t now){
    if(leaf.size()!=40||std::any_of(leaf.begin(),leaf.end(),[](wchar_t c){return unsigned(c)>127;}))return {};
    Manifest m;m.binding=binding;m.issuer=issuer;m.cohort=cohort;m.hard_cap=hard_cap_ms;m.media=media;m.media_identity=identity;
    std::string ascii_leaf;for(auto c:leaf)ascii_leaf.push_back(char(c));
    if(!fixed(m.leaf,ascii_leaf)||!fixed(m.endpoint,exact_endpoint(endpoint))||
        !m.valid(now)||!sign(m,secret))return {};
    return m;
}
// Typed inherited handles, with least rights. Only owner role gets these.
// The owner cannot signal urgent/manifest-ready or write the command pipe.
struct ChildHandles {
    HANDLE manifest_read{},ready_wait{},command_read{},reply_write{},urgent_wait{},fault_set{},observer_process{};
    std::array<HANDLE,7> all()const{return {manifest_read,ready_wait,command_read,reply_write,urgent_wait,fault_set,observer_process};}
    bool valid()const noexcept {
        auto a=all();for(size_t i=0;i<a.size();++i){DWORD f=0;if(!a[i]||a[i]==INVALID_HANDLE_VALUE||!GetHandleInformation(a[i],&f))return false;
            for(size_t j=0;j<i;++j)if(a[i]==a[j])return false;}
        return GetFileType(command_read)==FILE_TYPE_PIPE&&GetFileType(reply_write)==FILE_TYPE_PIPE;
    }
};
inline bool duplicate(HANDLE from,os::Handle& to,DWORD rights){
    HANDLE h{};if(!from||!DuplicateHandle(GetCurrentProcess(),from,GetCurrentProcess(),&h,rights,FALSE,0))return false;
    to=os::Handle(h);return true;
}
class Channels {
    os::Handle writer_,reader_,ready_,ready_child_,command_r_,command_w_,reply_r_,reply_w_,urgent_child_,fault_,fault_child_,observer_;
    bool prepared_=false,attached_=false,handed_=false,frozen_=false,failed_=false;
public:
    Channels()=default;Channels(const Channels&)=delete;Channels& operator=(const Channels&)=delete;
    bool prepare(){
        if(prepared_||failed_)return false;failed_=true;
        writer_=os::Handle(CreateFileMappingW(INVALID_HANDLE_VALUE,nullptr,PAGE_READWRITE,0,DWORD(sizeof(Manifest)),nullptr));
        ready_=os::Handle(CreateEventW(nullptr,TRUE,FALSE,nullptr));fault_=os::Handle(CreateEventW(nullptr,TRUE,FALSE,nullptr));
        HANDLE r{},w{};
        if(!writer_.ok()||!ready_.ok()||!fault_.ok()||!duplicate(writer_.h,reader_,FILE_MAP_READ)||
           !duplicate(ready_.h,ready_child_,SYNCHRONIZE)||!duplicate(fault_.h,fault_child_,EVENT_MODIFY_STATE)||
           !CreatePipe(&r,&w,nullptr,4096))return false;
        command_r_=os::Handle(r);command_w_=os::Handle(w);
        if(!CreatePipe(&r,&w,nullptr,4096))return false;
        reply_r_=os::Handle(r);reply_w_=os::Handle(w);
        prepared_=true;failed_=false;return true;
    }
    bool attach_owner(HANDLE urgent,HANDLE observer){
        if(!prepared_||attached_||failed_)return false;
        if(!duplicate(urgent,urgent_child_,SYNCHRONIZE)||!duplicate(observer,observer_,SYNCHRONIZE|PROCESS_QUERY_LIMITED_INFORMATION)){
            failed_=true;return false;}
        attached_=true;return child().valid();
    }
    ChildHandles child()const{return {reader_.h,ready_child_.h,command_r_.h,reply_w_.h,urgent_child_.h,fault_child_.h,observer_.h};}
    // After successful inherited handle launch, close every parent copy of
    // the child-only ends. Otherwise a broken command/reply pipe never EOFs.
    bool handoff(){
        if(!attached_||handed_||failed_)return false;
        reader_.reset();ready_child_.reset();command_r_.reset();reply_w_.reset();
        urgent_child_.reset();fault_child_.reset();observer_.reset();handed_=true;return true;
    }
    bool freeze(const Manifest& m){
        if(!prepared_||!attached_||!handed_||failed_||frozen_||!writer_.ok()||!m.valid(GetTickCount64()))return false;
        failed_=true;
        auto* view=MapViewOfFile(writer_.h,FILE_MAP_WRITE,0,0,sizeof m);if(!view)return false;
        std::memcpy(view,&m,sizeof m);MemoryBarrier();
        if(!UnmapViewOfFile(view))return false;writer_.reset();
        // No writable mapping or handle survives in the parent or owner.
        if(!SetEvent(ready_.h))return false;
        frozen_=true;failed_=false;return true;
    }
    bool frozen()const{return frozen_&&!failed_;}
    HANDLE command_write()const{return command_w_.h;}
    HANDLE reply_read()const{return reply_r_.h;}
    void close_command(){command_w_.reset();}
    HANDLE fault_wait()const{return fault_.h;}
};
// Validate inside retained owner before invoking any RoleWork. The HMAC is
// issued by the authenticated coordinator using the owner-specific mailbox
// secret; never treat the manifest, a control line or event as a lease grant.
inline std::optional<Manifest> read(const ChildHandles& ch,const sv::Key& key,const sv::Actor& owner,
            const sv::Actor& issuer,HANDLE parent,HANDLE stop,HANDLE end,const sv::Digest& secret,uint64_t timeout=5000){
    if(!ch.valid()||!parent||!stop||!end||!key.valid()||!sv::nonzero(secret)||timeout>5000)return {};
    HANDLE wait[]{parent,stop,end,ch.urgent_wait,ch.observer_process,ch.ready_wait};
    if(WaitForMultipleObjects(DWORD(std::size(wait)),wait,FALSE,DWORD(timeout))!=WAIT_OBJECT_0+5)return {};
    auto* view=MapViewOfFile(ch.manifest_read,FILE_MAP_READ,0,0,sizeof(Manifest));if(!view)return {};
    Manifest m;MemoryBarrier();std::memcpy(&m,view,sizeof m);UnmapViewOfFile(view);
    auto now=GetTickCount64();
    if(!m.valid(now)||!authenticate(m,secret)||m.binding.key!=key||m.binding.owner!=owner||m.issuer!=issuer||
       !sv::actual_process(parent,issuer)||!sv::actual_process(ch.observer_process,m.binding.observer)||
       !os::same_image(parent)||!os::same_image(ch.observer_process)||
       WaitForMultipleObjects(5,wait,FALSE,0)!=WAIT_TIMEOUT)return {};
    return m;
}
} // namespace p1trial
