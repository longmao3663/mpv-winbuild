// SPDX-License-Identifier: GPL-2.0-or-later
// Explicit offscreen test. No swapchain, HDMI setter, live audio or display owner.
#include "p1-mpls-origin.h"
#include "windows-tvled-p1-video-session.h"
#include "windows-tvled-p1-video-gpu.hpp"
#include "p1-audio-session.h"
#include <cstdio>
#include <iostream>
using namespace tvled_p1_mpls;
namespace au=tvled_p1_audio;
using Microsoft::WRL::ComPtr;
struct Sink {
 Cursor& cursor;size_t item;uint64_t epoch;P1VideoGpu gpu;
 tick first=-1,last=-1;unsigned limit=0,n=0;bool boundary=false;
 static int poll(void*){return P1_CONTINUE;}
 static int pair(void*p,unsigned e,AVFrame*b,AVFrame*el,int64_t abs,int64_t)noexcept{
  try{
   auto& s=*static_cast<Sink*>(p);auto pts=from_us(abs);
   if(e!=s.epoch)return P1_SINK_ERROR;
   if(pts>=s.cursor.target().raw_out90){s.boundary=true;return P1_REQUEST_STOP;}
   auto mapped=s.cursor.accept(s.item,e,pts);
   if(!mapped || (s.n&&*mapped<=s.last) || !s.gpu.render(e,b,el,abs,[]{return true;}))return P1_SINK_ERROR;
   if(!s.n)s.first=*mapped;s.last=*mapped;s.n++;
   return s.limit&&s.n>=s.limit?P1_REQUEST_STOP:P1_CONTINUE;
  }catch(...){return P1_SINK_ERROR;}
 }
};
int main(int argc,char**argv)try{
 if(argc!=4)return 64;
 const bool fixture=std::string_view(argv[1])=="--offscreen-repeated-main";
 if(!fixture&&std::string_view(argv[1])!="--offscreen-mpls-seam")return 64;
 auto tl=Timeline::open(argv[2],argv[3]);
 if(fixture){
  require(tl.clips().size()==1,"explicit single-item source required for repeat fixture");
  auto a=tl.clips()[0],b=a;auto old_out=a.out90;
  // Frame-aligned windows on this 23.976 case: four frames = 15015 ticks.
  a.in90+=15015*180;a.out90=a.in90+15015*16;a.start90=0;
  b.in90+=15015*540;b.out90=b.in90+15015*16;b.start90=a.out90-a.in90;
  require(b.out90<=old_out,"source shorter than fixture");
  tl=Timeline::checked({a,b},{{0,0},{1,b.start90}},b.start90+b.out90-b.in90);
  std::cout<<"fixture=two-noncontiguous-windows-from-one-real-clip NOT authored multi-item"<<std::endl;
 }
 require(tl.clips().size()>=2,"requires multi-item playlist");
 auto seam=tl.clips()[1].start90;require(seam>180000,"first clip too short for seam test");
 Cursor c(tl);ComPtr<ID3D11Device> dev;
 require(SUCCEEDED(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_HARDWARE,nullptr,D3D11_CREATE_DEVICE_BGRA_SUPPORT|D3D11_CREATE_DEVICE_VIDEO_SUPPORT,nullptr,0,D3D11_SDK_VERSION,&dev,nullptr,nullptr)),"D3D11 device");
 tick before=-1,after=-1;bool has_audio=false;
 for(size_t i=0;i<2;++i){
  auto e=c.begin(i?seam:seam-180000);auto a=c.target();require(a.item==i&&(!i||!c.accept(0,e-1,tl.clips()[0].out90-1)),"stale epoch");
  const auto&clip=tl.clips()[i];auto u8=clip.path.u8string();auto path=reinterpret_cast<const char*>(u8.c_str());
  auto seek=a.video_relative_us(probe_bl_start_us(clip));Sink s{c,i,e};s.limit=i?12:0;
  require(s.gpu.open(dev.Get(),unsigned(e)),"GPU branch init");
  au::Session audio; // never choose a physical AO
  require(audio.open(path,au::Sink::Null,false),"null audio open");
  auto deadline=GetTickCount64()+6000;
  while(!audio.loaded()&&GetTickCount64()<deadline){if(audio.poll()==au::Phase::Failed)break;Sleep(3);}
  auto tracks=audio.tracks();bool verified_audio=false;int64_t audio_error_us=-1;
  if(!tracks.empty()){
   require(audio.select_track(tracks.front().id)&&audio.seek_raw(a.raw_us()/1e6),"audio seek");
   deadline=GetTickCount64()+5000;
   do{auto clock=audio.paused_clock();if(clock.valid&&clock.epoch==audio.epoch()&&audio.output().ao=="null"){
    audio_error_us=std::llabs(std::llround(clock.seconds*1e6)-a.raw_us());verified_audio=audio_error_us<=125000;break;
   }Sleep(3);}while(GetTickCount64()<deadline);
   require(verified_audio,"no corresponding decoded audio timestamp");
  }
  require(!i||verified_audio==has_audio,"inconsistent audio availability");has_audio=verified_audio;
  p1_video_request r{path,dev.Get(),seek,unsigned(e),12000,&s,Sink::poll,Sink::pair};p1_video_receipt q{};auto status=p1_video_run(&r,&q);
  std::cout<<"playlist="<<argv[3]<<" item="<<i<<" clip="<<clip.id<<" epoch="<<e<<" pairs="<<s.n<<" first="<<s.first<<" last="<<s.last<<" status="<<int(status)<<" line="<<q.line<<" av_error="<<q.averror<<" null_audio="<<verified_audio<<" audio_seek_error_us="<<audio_error_us<<std::endl;
  require(s.n>0&&s.gpu.completed==s.n&&((i&&s.n==12&&status==P1_STOP)||(!i&&(status==P1_EOF||(status==P1_STOP&&s.boundary)))),"FEL pair or seam guard rejected");
  if(!i)before=s.last;else after=s.first;
 }
 auto delta=after-before;
 require(before<seam&&after>=seam&&delta>=3700&&delta<=3800,"unexpected discontinuity at 23.976 seam");
 std::cout<<"PASS seam_delta90="<<delta<<" physical_display=0 audible_output=0 audio_pts="<<has_audio<<"\n";return 0;
}catch(const std::exception&e){std::cerr<<"FAIL "<<e.what()<<"\n";return 1;}
