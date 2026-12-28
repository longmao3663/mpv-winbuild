// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "p1-supervisor-native-transport.h"
namespace p1proc {
// Controller/watchdog attest actual retained guardian liveness and their own CPU
// process identity. They do NOT represent a third/fourth display observation.
// The two real display roles must independently sample the GPU at every grant.
inline std::optional<tvled_p1::supervision::native::WorkSample> health(const tvled_p1::supervision::native::Context& c){
 namespace nt=tvled_p1::supervision::native;namespace sv=tvled_p1::supervision;
 const auto now=GetTickCount64();if((c.index!=1&&c.index!=3)||c.cancelled()||
  !sv::actual_process(c.parent,c.issuer)||WaitForSingleObject(c.parent,0)!=WAIT_TIMEOUT)return {};
 FILETIME cr{},ex{},k{},u{};if(!GetProcessTimes(GetCurrentProcess(),&cr,&ex,&k,&u)||GetCurrentProcessId()!=c.self.pid||
   ((uint64_t(cr.dwHighDateTime)<<32)|cr.dwLowDateTime)!=c.self.birth)return {};
 nt::Encode z;z.u(c.index);z.u(c.self.pid);z.u(c.self.birth);z.u(c.issuer.pid);z.u(c.issuer.birth);
 z.u(k.dwLowDateTime);z.u(u.dwLowDateTime);z.u(now);z.add(c.key.nonce);
 sv::Digest state{};if(!nt::old::sha256(z.data.data(),z.data.size(),state))return {};
 return nt::WorkSample{state,now,true}; // deliberately unknown display classification
}
}
