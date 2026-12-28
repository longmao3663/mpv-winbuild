// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <windows.h>
#include <dwmapi.h>
#include <array>
#pragma comment(lib,"dwmapi.lib")
namespace p1trial {
inline bool positive_meet(const RECT&a,const RECT&b)noexcept{
 return a.left<b.right&&b.left<a.right&&a.top<b.bottom&&b.top<a.bottom;
}
// Higher windows only; do not force-hide Explorer, dismiss notifications,
// hook unrelated processes, or request exclusive desktop. Missing a proof
// causes STOP. Window enumeration is not an HDMI/optical proof.
inline bool clean_z_order(HWND carrier)noexcept{
 if(!carrier||GetForegroundWindow()!=carrier||!IsWindowVisible(carrier)||IsIconic(carrier))return false;
 DWORD pid{};if(!GetWindowThreadProcessId(carrier,&pid)||pid!=GetCurrentProcessId())return false;
 RECT owner{};if(!GetWindowRect(carrier,&owner)||owner.left>=owner.right||owner.top>=owner.bottom)return false;
 CURSORINFO ci{};ci.cbSize=sizeof(ci);
 if(!GetCursorInfo(&ci)||((ci.flags&CURSOR_SHOWING)&&PtInRect(&owner,ci.ptScreenPos)))return false;
 std::array<HWND,256> seen{};size_t n=0;
 for(HWND w=GetWindow(carrier,GW_HWNDPREV);w;w=GetWindow(w,GW_HWNDPREV)){
  if(w==carrier||n==seen.size())return false;
  for(size_t i=0;i<n;++i)if(seen[i]==w)return false;seen[n++]=w;
  if(!IsWindowVisible(w)||IsIconic(w))continue;RECT b{};if(!GetWindowRect(w,&b))return false;
  if(b.left>=b.right||b.top>=b.bottom||!positive_meet(owner,b))continue;
  DWORD cloaked{};HRESULT hr=DwmGetWindowAttribute(w,DWMWA_CLOAKED,&cloaked,sizeof(cloaked));
  if(FAILED(hr)||!cloaked)return false; // any positive-area occluder, even a 2px activation strip
 }
 return GetForegroundWindow()==carrier;
}
}
