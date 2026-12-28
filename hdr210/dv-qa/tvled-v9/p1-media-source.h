// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "p1-app-trial-wire.h"
#include "p1-title.h"
#include <map>
#include <bluray.h>
#include <filesystem>
#include <chrono>
#include <memory>
#include <cstdio>
extern "C" {
#include <libavformat/avformat.h>
#include <libavutil/dovi_meta.h>
#include <libavutil/mathematics.h>
}
namespace p1media {
namespace fs=std::filesystem;
using p1app::Digest;using p1app::Media;using p1app::Handle;
struct Video {
 int bl=-1,el=-1,bl_pid=-1,el_pid=-1;
 int64_t origin_us=-1,duration_us=-1;
 bool split=false;
};
inline const AVDOVIDecoderConfigurationRecord* config(const AVCodecParameters* c){
 auto* s=av_packet_side_data_get(c->coded_side_data,c->nb_coded_side_data,AV_PKT_DATA_DOVI_CONF);
 return s&&s->size>=sizeof(AVDOVIDecoderConfigurationRecord)?
    reinterpret_cast<const AVDOVIDecoderConfigurationRecord*>(s->data):nullptr;
}
inline bool picture(const AVStream* s){
 return s&&s->codecpar->codec_type==AVMEDIA_TYPE_VIDEO&&!(s->disposition&AV_DISPOSITION_ATTACHED_PIC);
}
// This read-only qualification mirrors the actual continuous paired decoder's
// supported geometry and cadence. It is not a claim of realized FEL: the
// decoder still proves every same-PTS RPU and residual before the first SET.
inline std::optional<Video> probe(std::string_view path,std::string& reason){
 // A demux diagnostic such as missing PGS size is not a failed native proof.
 // Each preflight process has its own FFmpeg log level; restore on return.
 struct Quiet {int before=av_log_get_level();Quiet(){av_log_set_level(AV_LOG_QUIET);}~Quiet(){av_log_set_level(before);}} quiet;
 using Clock=std::chrono::steady_clock;
 auto deadline=Clock::now()+std::chrono::seconds(12);
 struct Close{
  AVFormatContext* f=avformat_alloc_context();AVDictionary* d=nullptr;
  ~Close(){if(f)avformat_close_input(&f);av_dict_free(&d);}
 } g;
 if(!g.f){reason="demux";return {};}
 g.f->interrupt_callback={[](void* t)->int{return Clock::now()>=*static_cast<Clock::time_point*>(t);},&deadline};
 g.f->probesize=32*1024*1024;g.f->max_analyze_duration=3000000;
 av_dict_set(&g.d,"protocol_whitelist","file",0);
 av_dict_set(&g.d,"format_whitelist","mov,matroska,mpegts",0);
 if(avformat_open_input(&g.f,std::string(path).c_str(),nullptr,&g.d)<0||
    avformat_find_stream_info(g.f,nullptr)<0){reason="demux";return {};}
 const auto f=g.f;Video o{};unsigned count=0,audio=0;
 for(unsigned i=0;i<f->nb_streams;++i){
  if(picture(f->streams[i])){o.bl=int(i);++count;}
  if(f->streams[i]->codecpar->codec_type==AVMEDIA_TYPE_AUDIO)++audio;
 }
 reason="unsupported-p7-layer-layout";
 if(count==2){
  unsigned groups=0;
  for(unsigned i=0;i<f->nb_stream_groups;i++){
   const auto* group=f->stream_groups[i];if(group->type!=AV_STREAM_GROUP_PARAMS_DOLBY_VISION)continue;
   ++groups;if(group->nb_entries!=2||!group->params.layered_video||group->params.layered_video->el_index>1||!group->entries||
      !group->entries[0]||!group->entries[1]||group->entries[0]->type!=AV_STREAM_GROUP_ENTRY_STREAM||group->entries[1]->type!=AV_STREAM_GROUP_ENTRY_STREAM)return {};
   const unsigned e=group->params.layered_video->el_index;auto* b=group->entries[1-e]->stream;auto* el=group->entries[e]->stream;
   if(!picture(b)||!picture(el)||b==el||b->index<0||el->index<0||
     unsigned(b->index)>=f->nb_streams||unsigned(el->index)>=f->nb_streams||
     f->streams[b->index]!=b||f->streams[el->index]!=el)return {};
   o.bl=b->index;o.el=el->index;
  }
  if(groups!=1||o.el<0)return {};
  o.split=true;
 }else if(count!=1||o.bl<0)return {};
 auto* b=f->streams[o.bl];auto* c=b->codecpar;auto* dv=config(c);
 auto cadence=[&](AVStream* s){return s->time_base.num>0&&s->time_base.den>0&&
   av_cmp_q(av_guess_frame_rate(f,s,nullptr),AVRational{24000,1001})==0;};
 reason="unsupported-p7-format";
 if(c->codec_id!=AV_CODEC_ID_HEVC||c->width!=3840||c->height!=2160||!cadence(b)||
    b->start_time==AV_NOPTS_VALUE||b->start_time<0)return {};
 auto p7=[](const AVDOVIDecoderConfigurationRecord* d){return !d||(d->dv_profile==7&&d->dv_bl_signal_compatibility_id==6);};
 if(!p7(dv))return {};
 if(o.split){
  auto* e=f->streams[o.el];auto* ec=e->codecpar;
  if(ec->codec_id!=AV_CODEC_ID_HEVC||ec->width!=1920||ec->height!=1080||!cadence(e)||!p7(config(ec))||
     av_cmp_q(b->time_base,e->time_base)!=0||
     (e->start_time!=AV_NOPTS_VALUE&&b->start_time!=e->start_time))return {};
  o.el_pid=e->id;
 }else if(!dv||!dv->bl_present_flag||!dv->el_present_flag||!dv->rpu_present_flag)return {};
 reason="no-audio-clock";if(!audio)return {}; // actual A/V clock currently uses libmpv audio.
 o.bl_pid=b->id;o.origin_us=av_rescale_q(b->start_time,b->time_base,AV_TIME_BASE_Q);
 o.duration_us=b->duration!=AV_NOPTS_VALUE&&b->duration>0?av_rescale_q(b->duration,b->time_base,AV_TIME_BASE_Q):f->duration;
 reason="unknown-media-duration";if(o.duration_us<=0)return {};
 reason.clear();return o;
}
inline bool sample(HANDLE h,uint64_t at,uint64_t len,Digest& out){
 LARGE_INTEGER pos{};pos.QuadPart=at;
 if(!SetFilePointerEx(h,pos,nullptr,FILE_BEGIN)||!len||len>1024*1024)return false;
 std::vector<uint8_t> b(size_t(len),0);DWORD n=0;
 return ReadFile(h,b.data(),DWORD(b.size()),&n,nullptr)&&n==b.size()&&p1app::sha(b.data(),b.size(),out);
}
inline bool locked_file(const fs::path& p,Handle& held,std::vector<uint8_t>& evidence){
 held=Handle(CreateFileW(p.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
 BY_HANDLE_FILE_INFORMATION i{};LARGE_INTEGER size{};
 if(!held.ok()||!p1app::canonical_file(held.h,p.wstring())||!GetFileInformationByHandle(held.h,&i)||
    !GetFileSizeEx(held.h,&size)||size.QuadPart<=0)return false;
 Digest first{},last{};const auto n=uint64_t(size.QuadPart),take=(std::min)(n,uint64_t(1024*1024));
 if(!sample(held.h,0,take,first)||!sample(held.h,n-take,take,last))return false;
 auto num=[&](uint64_t v){for(int j=0;j<8;++j){evidence.push_back(uint8_t(v));v>>=8;}};
 num(i.dwVolumeSerialNumber);num((uint64_t(i.nFileIndexHigh)<<32)|i.nFileIndexLow);
 num(p1app::ticks(i.ftLastWriteTime));num(n);
 evidence.insert(evidence.end(),first.begin(),first.end());evidence.insert(evidence.end(),last.begin(),last.end());
 return true;
}
inline std::optional<std::string> main_title(const std::wstring& disc){
 // These public libbluray symbols are resolved from the already retained,
 // pinned SDK module. The normal title selection uses its relevant title set.
 auto h=GetModuleHandleW(L"libbluray-4.dll");if(!h)return {};
 auto open=reinterpret_cast<decltype(&bd_open)>(GetProcAddress(h,"bd_open"));
 auto close=reinterpret_cast<decltype(&bd_close)>(GetProcAddress(h,"bd_close"));
 auto info=reinterpret_cast<decltype(&bd_get_disc_info)>(GetProcAddress(h,"bd_get_disc_info"));
 auto titles=reinterpret_cast<decltype(&bd_get_titles)>(GetProcAddress(h,"bd_get_titles"));
 auto main=reinterpret_cast<decltype(&bd_get_main_title)>(GetProcAddress(h,"bd_get_main_title"));
 auto get=reinterpret_cast<decltype(&bd_get_title_info)>(GetProcAddress(h,"bd_get_title_info"));
 auto free_info=reinterpret_cast<decltype(&bd_free_title_info)>(GetProcAddress(h,"bd_free_title_info"));
 if(!open||!close||!info||!titles||!main||!get||!free_info)return {};
 auto name=p1app::utf8(disc);
 std::unique_ptr<BLURAY,decltype(close)> b(open(name.c_str(),nullptr),close);
 if(!b)return {};auto d=info(b.get());if(!d||d->aacs_detected||d->bdplus_detected)return {};
 uint32_t count=titles(b.get(),TITLES_RELEVANT,0);auto index=main(b.get());
 if(!count||index<0||uint32_t(index)>=count)return {};
 std::unique_ptr<BLURAY_TITLE_INFO,decltype(free_info)> t(get(b.get(),uint32_t(index),0),free_info);
 if(!t||t->playlist>99999)return {};char id[6]{};std::snprintf(id,sizeof id,"%05u",unsigned(t->playlist));return std::string(id);
}
struct Source {
 Media request{};Digest identity{};std::string file,playlist;
 Video video{};int64_t duration_us{};
 std::vector<Handle> locks;
 std::optional<p1film::Title> title;
 std::string audio_path()const{return title?title->audio_url():file;}
 bool ready()const{return !file.empty()&&p1app::nz(identity)&&!locks.empty()&&
    std::all_of(locks.begin(),locks.end(),[](auto& x){return x.ok();});}
};
inline std::optional<Source> open(const Media& request,std::string& reason){
 reason="invalid-local-source";if(!request.valid())return {};
 try{
 auto path=fs::path(p1app::utf8_path(p1app::get_text(request.path)));Source s;s.request=request;
 auto request_digest=request.request_hash();if(!p1app::nz(request_digest))return {};
 std::vector<uint8_t> evidence(request_digest.begin(),request_digest.end());
 auto add=[&](std::string_view v){evidence.insert(evidence.end(),v.begin(),v.end());evidence.push_back(0);};
 auto lock=[&](const fs::path& f){Handle h;if(!locked_file(f,h,evidence))return false;
    s.locks.push_back(std::move(h));add(p1app::utf8(f.wstring()));return true;};
 auto num=[&](uint64_t v){for(int j=0;j<8;++j){evidence.push_back(uint8_t(v));v>>=8;}};
 auto video_identity=[&](const Video& v){num(v.bl);num(v.el);num(v.origin_us);num(v.duration_us);};
 if(p1app::get_text(request.kind)=="bd"){
  reason="bdmv-root-or-title";
  auto id=p1app::get_text(request.playlist);
  if(id=="auto"){auto main=main_title(path.wstring());if(!main){reason="bdmv-main-title-unavailable";return {};}id=*main;}
  if(!p1app::playlist_id(id))return {};
  s.playlist=id;add(id);
  auto metadata=path/L"BDMV"/L"PLAYLIST"/(std::wstring(id.begin(),id.end())+L".mpls");
  if(!lock(metadata))return {};
  auto timeline=tvled_p1_mpls::Timeline::open(path,id);
  namespace bd=tvled_p1_mpls;
  s.duration_us=bd::to_us(timeline.duration90());
  s.title.emplace(p1film::Title{std::move(timeline),{}});
  std::map<fs::path,Video> checked;
  for(const auto& c:s.title->timeline.clips()){
   const auto name=p1app::utf8(c.path.wstring());
   auto found=checked.find(c.path);
   if(found==checked.end()){
    reason="source-file-changed-or-not-readable";if(!lock(c.path))return {};
    auto video=probe(name,reason);if(!video)return {};
    found=checked.emplace(c.path,*video).first;
   }
   const auto& v=found->second;
   reason="bdmv-unmatched-playitem";
   if(!v.split||!c.bl_pid||!c.el_pid||int(c.bl_pid)!=v.bl_pid||int(c.el_pid)!=v.el_pid||
      v.origin_us>bd::to_us(c.in90)+42000||bd::to_us(c.out90)-v.origin_us>v.duration_us+42000)return {};
   if(s.title->items.empty()){s.file=name;s.video=v;}
   s.title->items.push_back({name,v.origin_us});
   add(c.id);num(c.start90);num(c.in90);num(c.out90);num(c.bl_pid);num(c.el_pid);video_identity(v);
  }
 }else{
  reason="source-file-changed-or-not-readable";if(!lock(path))return {};
  s.file=p1app::utf8(path.wstring());auto v=probe(s.file,reason);if(!v)return {};
  s.video=*v;s.duration_us=v->duration_us;video_identity(*v);
 }
 reason="source-identity";num(s.duration_us);
 if(!p1app::sha(evidence.data(),evidence.size(),s.identity)||!s.ready())return {};
 reason.clear();return s;
 }catch(...){if(reason.empty())reason="source-resolver";return {};}
}
} // namespace p1media
