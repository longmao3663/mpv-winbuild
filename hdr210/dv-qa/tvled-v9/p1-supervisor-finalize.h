// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
// Recovery proof primitives for new P1 shadow owner only. No hardware APIs.
#include "p1-supervisor-lease.h"
namespace tvled_p1::supervision::native {
inline uint64_t absolute_recovery_until(uint64_t sw,uint64_t now)noexcept{
    const auto t=sw>>8;const auto reason=uint8_t(sw&255);
    if(!t||t>max_clock||!reason||reason>uint8_t(Stop::fullscreen_exit)||now<t||
       now-t>=recovery_ms)return 0;
    return t+recovery_ms;
}
template<class Envelope> struct RecoveryPair {
    Envelope owner{},observer{};
    bool operator==(const RecoveryPair&)const=default;
    bool coherent(const Key& k,uint64_t seq,uint64_t grant_until,uint64_t sw,uint64_t now)const noexcept{
        const auto& a=owner.receipt;const auto& b=observer.receipt;
        return absolute_recovery_until(sw,now)&&k.valid()&&
            a.key==k&&b.key==k&&a.actor.valid()&&b.actor.valid()&&a.actor.pid!=b.actor.pid&&a.actor.session==b.actor.session&&
            a.role==Role::owner&&b.role==Role::observer&&a.purpose==Purpose::restore&&b.purpose==Purpose::restore&&
            a.seq==seq&&b.seq==seq&&a.ack_until==grant_until&&b.ack_until==grant_until&&a.stop_word==sw&&b.stop_word==sw&&
            a.healthy&&b.healthy&&owner.phase.target==k.target&&observer.phase.target==k.target&&
            uint8_t(owner.phase.phase)==1&&uint8_t(observer.phase.phase)==1&&owner.phase.epoch==1&&observer.phase.epoch==1&&
            a.observed_state==k.baseline&&b.observed_state==k.baseline&&nonzero(a.mac)&&nonzero(b.mac)&&
            a.sample_ms>=(sw>>8)&&b.sample_ms>=(sw>>8)&&a.sample_ms<=now&&b.sample_ms<=now&&
            now-a.sample_ms<=max_sample_age_ms&&now-b.sample_ms<=max_sample_age_ms;
    }
    bool matches(uint64_t now,const Digest& target,const Digest& local,uint64_t sw)const noexcept{
        return owner.phase.target==target&&owner.receipt.observed_state==local&&
               coherent(owner.receipt.key,owner.receipt.seq,owner.receipt.ack_until,sw,now);
    }
};
} // namespace tvled_p1::supervision::native
