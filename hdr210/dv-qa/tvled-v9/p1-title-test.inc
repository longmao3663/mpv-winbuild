// SPDX-License-Identifier: GPL-2.0-or-later
// Compiled only into the offscreen audit. Exercise production Film, including
// real mpv audio timestamps, repeated clips, trim, and title-relative seeks.
#include "p1-joint-film.h"
#include "p1-shadow-audio-pin.h"
struct TitleSink final:p1film::Host{
 int64_t last=-1;unsigned frames=0,prepares=0,restores=0;
 p1film::Target target()const noexcept override{return p1film::Target::offscreen;}
 bool admitted()const noexcept override{return true;}
 bool cancelled()const noexcept override{return false;}
 void pump(tvled_p1::Session&)override{}
 bool prepare_first(ID3D11Texture2D*,unsigned,int64_t)override{return ++prepares==1;}
 bool publish(ID3D11Texture2D*,unsigned,int64_t at)override{
    if(at<=last||at>=6006000)return false;
    last=at;frames++;return true;
 }
 void receipt(std::string)override{}
 void post_restore(tvled_p1::End)noexcept override{++restores;}
};
static int audit_title(){
 namespace bd=tvled_p1_mpls;
 candidate_pin::Guard sdk;UniqueAudioRuntime pins;
 if(!sdk.verify(true,false)||!pins.load())return 66;
 Microsoft::WRL::ComPtr<ID3D11Device> dev;
 if(FAILED(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_HARDWARE,nullptr,D3D11_CREATE_DEVICE_VIDEO_SUPPORT,
     nullptr,0,D3D11_SDK_VERSION,&dev,nullptr,nullptr)))return 67;
 const std::string path=R"(D:\tvled-workspace\br_dev_dv\qa\v9-core15\master\title23976.mp4)";
 constexpr int64_t second=90090;
 p1film::Title title{bd::Timeline::checked({
    {"00001",path,second,4*second,0},
    {"00001",path,0,3*second,3*second}}, {},6*second),{{path,0},{path,0}}};
 for(int64_t pos:{0,4004000}){
  TitleSink host;
  p1film::au::Session audio;
  if(!audio.open(title.audio_url(),p1film::au::Sink::Null,false))return 68;
  auto end=GetTickCount64()+10000;
  while(!audio.loaded()){if(audio.poll()==p1film::au::Phase::Failed||GetTickCount64()>=end)return 69;Sleep(2);}
  p1film::Film film(host,dev.Get(),audio,6006000,&title);
  const auto ok=film.run(path,pos);
  printf("title start=%lld frames=%u last=%lld prepared=%u restore=%u error=%s audio=%s physical=false\n",
      pos,host.frames,host.last,host.prepares,host.restores,film.error().c_str(),audio.error().c_str());
  if(!ok||host.frames!=(pos?48u:144u)||host.restores!=1||host.prepares!=1)return 70;
 }
 return 0;
}

// The fixture is authored as a 12.012 s title. Exercise the same locked
// source, audio EDL, paired native decoder and CB1 submit/commit as the app.
// Only the display and AO are replaced. Never linked into the signed player.
struct DiscSink final:p1film::Host{
 unsigned scenario{},step{},frames{},prepares{},restores{},last_epoch{};
 int64_t last=-1,duration=0;
 uint64_t paused_at{};
 tvled_p1::End ended{};
 std::string lines;
 p1film::Target target()const noexcept override{return p1film::Target::offscreen;}
 bool admitted()const noexcept override{return true;}
 bool cancelled()const noexcept override{return false;}
 bool prepare_first(ID3D11Texture2D*,unsigned,int64_t)override{return ++prepares==1;}
 void receipt(std::string line)override{lines+=line;}
 void post_restore(tvled_p1::End reason)noexcept override{++restores;ended=reason;}
 void pump(tvled_p1::Session& session)override{
    if(step==0&&frames==18){
       session.feed("C 1 1 PAUSE 0\n");step=1;paused_at=GetTickCount64();
    }else if(step==1&&GetTickCount64()-paused_at>=350){
       if(scenario==2){session.feed("C 2 1 STOP 0\n");step=4;return;}
       if(scenario==1){session.feed("C 2 1 SEEK 8008000\n");step=2;return;}
       session.feed("C 2 1 RESUME 0\n");step=3;
    }else if(step==2){
       session.feed("C 3 2 RESUME 0\n");step=3;
    }
 }
 bool publish(ID3D11Texture2D* texture,unsigned epoch,int64_t at)override{
    if(!texture||step==1||step==2||step==4||at<=last||at>=duration||
       (frames&&epoch==last_epoch&&std::abs(at-last-41708)>20)||
       (epoch==2&&at<8008000))return false;
    last=at;last_epoch=epoch;++frames;return true;
 }
};
static int audit_disc(const wchar_t* root,const wchar_t* id){
 namespace au=p1film::au;
 candidate_pin::Guard sdk;UniqueAudioRuntime pins;
 if(!sdk.verify(true,false)||!pins.load())return 66;
 const auto path=std::wstring(candidate_pin::runtime_path)+L"\\libbluray-4.dll";
 if(!LoadLibraryExW(path.c_str(),nullptr,LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR|LOAD_LIBRARY_SEARCH_SYSTEM32|LOAD_LIBRARY_SEARCH_USER_DIRS))return 67;
 auto media=p1app::make_media("bd",p1app::utf8(root),p1app::utf8(id));if(!media)return 68;
 std::string why;auto source=p1media::open(*media,why);
 if(!source||!source->title||(source->duration_us!=12012000&&source->duration_us!=120120000)){
    printf("disc probe failed %s\n",why.c_str());return 69;
 }
 const bool endurance=source->duration_us==120120000;
 Microsoft::WRL::ComPtr<ID3D11Device> dev;
 if(FAILED(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_HARDWARE,nullptr,D3D11_CREATE_DEVICE_VIDEO_SUPPORT,
     nullptr,0,D3D11_SDK_VERSION,&dev,nullptr,nullptr)))return 70;
 for(unsigned scenario=0;scenario<(endurance?1u:3u);++scenario){
  DiscSink host;host.scenario=scenario;host.duration=source->duration_us;
  au::Session audio;
  if(!audio.open(source->audio_path(),au::Sink::Null,false))return 71;
  auto end=GetTickCount64()+10000;
  while(!audio.loaded()){if(audio.poll()==au::Phase::Failed||GetTickCount64()>=end)return 72;Sleep(2);}
  p1film::Film film(host,dev.Get(),audio,source->duration_us,&*source->title);
  const auto ok=film.run(source->file);
  const auto& stats=film.totals();
  printf("disc=%s items=%zu scenario=%u frames=%u last=%lld epochs=%u prepare=%u restore=%u peak_us=%lld error=%s audio=%s physical=false\n%s",
    source->playlist.c_str(),source->title->items.size(),scenario,host.frames,host.last,stats.epochs,
    host.prepares,host.restores,stats.peak_error_us,film.error().c_str(),audio.error().c_str(),host.lines.c_str());
  if(!ok||host.prepares!=1||host.restores!=1||host.frames!=stats.sent||
     host.frames!=(endurance?2880u:scenario==0?288u:scenario==1?114u:18u)||stats.epochs!=(scenario==1?2u:1u)||
     host.ended!=(scenario==2?tvled_p1::End::user:tvled_p1::End::eof)||
     host.lines.find("A 1 1 PAUSED\n")==std::string::npos)return 73;
 }
 return 0;
}
