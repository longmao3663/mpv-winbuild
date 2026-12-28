// Optional P1-only renderer WndProc bridge. Never observes RawInput/global keys.
#pragma once
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include "p1-control-session.h"
#include <array>
#include <algorithm>
namespace tvled_p1 {
enum class KeyAction { none, play, back, forward, leave };
class KeyBindings {
    struct Binding{KeyAction act;unsigned vk,mods;};
    std::array<Binding,10> entries_{};size_t n_=0;
    static bool parse_hex(std::string_view s,unsigned& v){
        if(s.size()!=2 || s.find_first_not_of("0123456789abcdef")!=std::string_view::npos)return false;
        auto r=std::from_chars(s.data(),s.data()+2,v,16);return r.ec==std::errc{} && r.ptr==s.data()+2;
    }
    static bool reserved(unsigned vk,unsigned m){
        return (m&8)!=0 || vk==VK_LWIN || vk==VK_RWIN || vk==VK_SNAPSHOT ||
            ((m&2)!=0 && (vk==VK_F4 || vk==VK_TAB || vk==VK_ESCAPE || vk==VK_SPACE)) ||
            ((m&1)!=0 && vk==VK_ESCAPE) || ((m&3)==3 && vk==VK_DELETE);
    }
public:
    // Example: P2000.B2500.F2700.X1b00. 5 characters per binding.
    // P/B/F/X + virtual-key hex + modifier hex; Ctrl=1 Alt=2 Shift=4 Meta=8.
    bool parse(std::string_view spec){
        n_=0; if(spec.size()>59)return false;
        if(spec.empty())return true;
        while(true){
            if(spec.size()<5 || n_==entries_.size()){n_=0;return false;}
            auto letter=spec.front();
            KeyAction action=letter=='P'?KeyAction::play:letter=='B'?KeyAction::back:
                letter=='F'?KeyAction::forward:letter=='X'?KeyAction::leave:KeyAction::none;
            unsigned vk=0,mods=0;
            if(action==KeyAction::none || !parse_hex(spec.substr(1,2),vk) ||
                !parse_hex(spec.substr(3,2),mods) || !vk || mods>15 || reserved(vk,mods)){
                n_=0;return false;
            }
            for(size_t i=0;i<n_;++i)if(entries_[i].vk==vk && entries_[i].mods==mods){n_=0;return false;}
            entries_[n_++]={action,vk,mods};spec.remove_prefix(5);
            if(spec.empty())return true;
            if(spec.size()<6 || spec.front()!='.'){n_=0;return false;}spec.remove_prefix(1);
        }
    }
    KeyAction match(unsigned vk,unsigned mods,bool repeat)const{
        if(repeat || reserved(vk,mods))return KeyAction::none;
        for(size_t i=0;i<n_;++i)if(entries_[i].vk==vk && entries_[i].mods==mods)return entries_[i].act;
        return KeyAction::none;
    }
};
// Returns true only for a bound, locally handled key. Never capture OS keys.
// emit MUST be the same serialized writer as READY/ACK/END, not another pipe.
inline bool dispatch_shortcut(KeyAction act, Session& s, int64_t pts_us,
                              int64_t duration_us, const Emit& emit){
    auto state=s.state();
    if(act==KeyAction::none || (state!=State::playing && state!=State::paused && state!=State::seeking))return false;
    if(act==KeyAction::leave){s.end(End::fullscreen_exit);return true;}
    std::string command;
    if(act==KeyAction::play){
        if(state==State::seeking && !s.awaiting_seek_resume())return false;
        command=state==State::playing?"PAUSE":"RESUME";
        emit("P1 KEY "+command+" "+std::to_string(s.epoch())+" 0\n");return true;
    }
    if(state==State::seeking || pts_us<0 || duration_us<=0 || pts_us>=duration_us)return false;
    // Same +/-10s as PlayerScreen. Clamp without signed addition overflow.
    // OUT is exclusive. Seeking to OUT-1 us rounds to OUT on the MPLS
    // clock and leaves no frame. Keep one full frame for 23.976 Hz sources.
    const auto latest=duration_us>42000?duration_us-42000:duration_us-1;
    if(act==KeyAction::forward&&pts_us>=latest)return true;
    int64_t target=act==KeyAction::back?pts_us-std::min<int64_t>(pts_us,10000000):
        pts_us+std::min<int64_t>(latest-pts_us,10000000);
    emit("P1 KEY SEEK "+std::to_string(s.epoch())+" "+std::to_string(target)+"\n");return true;
}
// Call ONLY from the carrier HWND's normal WndProc; use default handling for
// false, including Alt+F4 and GPU/system keyboard shortcuts. No text fallback.
inline bool handle_carrier_key(HWND actual, HWND carrier, UINT msg,WPARAM wp,LPARAM lp,
    const KeyBindings& keys, Session& session, int64_t pts_us,int64_t duration_us,const Emit& emit){
    if(!actual || actual!=carrier || GetForegroundWindow()!=carrier ||
       (msg!=WM_KEYDOWN && msg!=WM_SYSKEYDOWN) || wp>255)return false;
    DWORD owner_pid=0;
    if(!GetWindowThreadProcessId(carrier,&owner_pid) || owner_pid!=GetCurrentProcessId())return false;
    auto down=[](int v){return (GetKeyState(v)&0x8000)!=0;};
    unsigned mods=(down(VK_CONTROL)?1u:0u)|(down(VK_MENU)?2u:0u)|
                  (down(VK_SHIFT)?4u:0u)|((down(VK_LWIN)||down(VK_RWIN))?8u:0u);
    return dispatch_shortcut(keys.match(static_cast<unsigned>(wp),mods,(lp&(1LL<<30))!=0),
                             session,pts_us,duration_us,emit);
}
} // namespace tvled_p1
#endif
