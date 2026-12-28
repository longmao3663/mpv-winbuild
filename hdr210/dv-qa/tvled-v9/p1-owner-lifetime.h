// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <windows.h>
#include <atomic>
#include <cstddef>
#include <memory>
#include <new>
#include <type_traits>
#include <utility>
namespace p1owner {
enum class Unknown:LONG {unwind=1,target_changed=2,failed_claim=3,receipt_missing=4,driver_failure=5};
// Owned by the dedicated native child, backed by a retained independent
// supervisor mapping/event. No setter, file IO, process lookup or mutex here.
struct EmergencyChannel {
 volatile LONG* fault{};
 HANDLE alert{};
 DWORD dedicated_pid{};
 bool usable_here()const noexcept{
  return dedicated_pid!=0&&dedicated_pid==GetCurrentProcessId()&&fault&&alert&&alert!=INVALID_HANDLE_VALUE;
 }
 [[noreturn]] void abandon(Unknown reason)const noexcept {
  if(usable_here()){InterlockedCompareExchange(fault,LONG(reason),0);SetEvent(alert);}
  // A separate process receives the alert OR loses the retained process
  // handle and marks UNKNOWN durably. Do not run any C++/Kodi unwinder.
  // Do not use EXITPROCESS: global destructors/DllMain can run. Target only
  // THIS process. OS/driver cleanup can still affect the signal; it is unknown.
  TerminateProcess(GetCurrentProcess(),0xD8);
  std::terminate();
 }
};
// Construct only inside an already authenticated, dedicated process. All
// resources whose destructor may change colour/swapchain belong to that
// process. Never instantiate this holder inside Flutter/ordinary playback.
template<class T> class Contained final {
 alignas(T) std::byte storage_[sizeof(T)];
 const EmergencyChannel& emergency_;
 enum class Life:unsigned char{empty,constructing,live,destroying,done} life_=Life::empty;
 T* ptr()noexcept{return std::launder(reinterpret_cast<T*>(storage_));}
public:
 explicit Contained(const EmergencyChannel& e):emergency_(e){}
 Contained(const Contained&)=delete;Contained& operator=(const Contained&)=delete;
 ~Contained()noexcept{if(life_!=Life::empty&&life_!=Life::done)emergency_.abandon(Unknown::unwind);}
 template<class...Args> T* create(Args&&...args){
  if(life_!=Life::empty||!emergency_.usable_here())return nullptr;
  life_=Life::constructing;
  T* t=::new(static_cast<void*>(storage_))T(std::forward<Args>(args)...);
  life_=Life::live;return t;
 }
 // Called after the original Reset and authenticated independent restoration.
 // Failed evidence does not trigger a fallback destructor: actual process is
 // contained immediately; watchdog reports unknown/manual recovery.
 template<class SameTarget,class DualExact> bool destroy_verified(SameTarget&& same,DualExact&& exact)noexcept {
  if(life_!=Life::live)return false;
  try{
   if(!same())emergency_.abandon(Unknown::target_changed);
   if(!exact())emergency_.abandon(Unknown::receipt_missing);
   life_=Life::destroying;std::destroy_at(ptr());life_=Life::done;return true;
  }catch(...){emergency_.abandon(Unknown::driver_failure);}
 }
};
}
