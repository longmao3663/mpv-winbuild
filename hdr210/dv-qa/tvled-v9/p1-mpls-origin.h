// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "p1-mpls-timeline.h"
#include <chrono>
extern "C" {
#include <libavformat/avformat.h>
#include <libavutil/mathematics.h>
}
namespace tvled_p1_mpls {
// No codecs, HDMI, audio output or player session. Probe the exact demuxed BL
// PID identified by the selected MPLS; AVFormatContext::start_time or the first
// audio timestamp are not substitutes for this origin.
inline tick probe_bl_start_us(const Clip& c){
 using Clock=std::chrono::steady_clock;
 auto path=c.path.u8string();auto deadline=Clock::now()+std::chrono::seconds(12);
 struct Guard{ AVFormatContext* p=avformat_alloc_context(); AVDictionary* d=nullptr;
  ~Guard(){if(p)avformat_close_input(&p);av_dict_free(&d);} } g;
 require(g.p!=nullptr,"AVFormat allocation failed");
 g.p->interrupt_callback={[](void* t)noexcept->int{return Clock::now()>=*static_cast<Clock::time_point*>(t);},&deadline};
 require(av_dict_set(&g.d,"protocol_whitelist","file",0)>=0,"could not restrict FFmpeg input");
 require(avformat_open_input(&g.p,reinterpret_cast<const char*>(path.c_str()),nullptr,&g.d)>=0,"cannot open local clip");
 require(avformat_find_stream_info(g.p,nullptr)>=0,"cannot identify local BL");
 AVStream* found=nullptr;
 for(unsigned i=0;i<g.p->nb_streams;i++){
  auto *s=g.p->streams[i];if(s->id!=int(c.bl_pid)||s->codecpar->codec_type!=AVMEDIA_TYPE_VIDEO)continue;
  require(!found,"ambiguous BL PID");found=s;
 }
 require(found&&found->start_time!=AV_NOPTS_VALUE&&found->start_time>=0&&found->time_base.num>0&&found->time_base.den>0,"BL PID or timing unknown");
 auto us=av_rescale_q(found->start_time,found->time_base,AVRational{1,1000000});require(us>=0,"BL origin overflow");return us;
}
}
