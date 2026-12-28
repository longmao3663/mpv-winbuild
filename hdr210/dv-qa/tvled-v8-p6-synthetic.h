// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "tvled-v8-recovery-mock.h"
#include "tvled-v8-p6-native-timing.h"
namespace tvled_v8::p6_native_timing {
inline HdmiLinkState synthetic(Profile p,uint64_t begin,uint64_t end){
    auto s=mock::neutral(begin);s.begin_ms=begin;s.end_ms=end;
    auto&t=*s.timing.value;auto&w=*s.windows.value;auto&a=*s.avi.value;auto&c=*s.color.value;auto&h=*s.hdr.value;
    t.logical_rr=24;t.aspect=0x100009;t.repetition=1;
    t.name=p==Profile::tagged?"CUST:3840x2160x23.976Hz":"HDMI EXT: 3840x2160x23.98/24hz";
    if(p==Profile::tagged)t.status_bits=0x57401b00; // synthetic observation only
    a.rgb_range=a.ycc_range=2;a.it_content=1;
    if(p==Profile::original_hdr){w.hdr_user=true;w.active_mode=2;a.colorimetry=3;a.extended_colorimetry=6;
        c.colorimetry=8;h.mode=2;*s.output.value=1;}
    return s;
}
}
