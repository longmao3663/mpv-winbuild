// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <limits>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>
#include <utility>
namespace tvled_p1_mpls {
using tick = std::int64_t; // 90 kHz in *both* clocks, matching libbluray and MPEG-TS
inline void require(bool b,const char* s){if(!b)throw std::runtime_error(s);}
inline bool id5(std::string_view id){return id.size()==5 && std::all_of(id.begin(),id.end(),[](char c){return c>='0'&&c<='9';});}
inline tick to_us(tick x){require(x>=0 && x<=(INT64_MAX-4)/100,"pts conversion overflow");return (x*100+4)/9;}
inline tick from_us(tick x){require(x>=0 && x<=(INT64_MAX-50)/9,"pts conversion overflow");return (x*9+50)/100;}
struct Clip {
 std::string id; std::filesystem::path path;
 tick in90=0,out90=0,start90=0;
 unsigned bl_pid=0,el_pid=0;
};
struct Mark {size_t item;tick start90;};
struct Target {
 size_t item; tick raw90,raw_out90,playlist90;
 tick raw_us() const {return to_us(raw90);}
 tick video_relative_us(tick observed_bl_start_us)const {
  require(observed_bl_start_us>=0,"missing BL stream origin");
  // The first encoded frame can follow the PlayItem IN point.
  return (std::max)(tick(0),raw_us()-observed_bl_start_us);
 }
};
class Timeline {
 std::vector<Clip> list_; std::vector<Mark> chapters_; tick duration_=0;
 Timeline()=default;
public:
 static Timeline open(const std::filesystem::path& disc_root,std::string_view playlist);
 // Also accepts immutable synthetic sections for offscreen contract tests.
 static Timeline checked(std::vector<Clip> v,std::vector<Mark> chapters,tick expected) {
  require(!v.empty()&&v.size()<=65535,"invalid PlayItem count");
  Timeline t;
  for(const auto& c:v){
   require(id5(c.id)&&!c.path.empty()&&c.start90==t.duration_,"discontinuous playlist or invalid clip");
   require(c.in90>=0&&c.out90>c.in90&&c.out90<=((INT64_C(1)<<33)-1),"unsupported clip IN/OUT or PTS wrap");
   t.duration_+=c.out90-c.in90; // bounded by 65535 x 33-bit
  }
  require(expected==t.duration_,"playlist duration mismatch");
  tick prev=-1;
  for(const auto&m:chapters){
   require(m.item<v.size(),"invalid chapter reference");const auto&c=v[m.item];
   require(m.start90>=prev&&m.start90>=c.start90&&m.start90<c.start90+c.out90-c.in90,"invalid chapter time");
   prev=m.start90;
  }
  t.list_=std::move(v);t.chapters_=std::move(chapters);return t;
 }
 const auto& clips()const{return list_;} const auto& chapters()const{return chapters_;}
 tick duration90()const{return duration_;}
 Target locate(tick t)const{
  require(t>=0&&t<duration_,"outside title (OUT is exclusive)");
  auto i=std::upper_bound(list_.begin(),list_.end(),t,[](tick t,const Clip& c){return t<c.start90;})-list_.begin()-1;
  const auto& c=list_[i];return{size_t(i),c.in90+t-c.start90,c.out90,t};
 }
 Target chapter(size_t n)const{return locate(chapters_.at(n).start90);}
};
// Single demux-owner thread. Allocate a NEW epoch for every seek and seam,
// even when the same clip id repeats. Call BEFORE destroying/reopening A/V.
// Audio/video workers must hand off to owner queue, never mutate this cursor.
class Cursor {
 const Timeline& t_;std::optional<Target> active_;uint64_t epoch_=0;
public:
 explicit Cursor(const Timeline&t):t_(t){}
 uint64_t begin(tick pos){auto a=t_.locate(pos);require(epoch_<UINT64_MAX,"epoch exhausted");active_=a;return ++epoch_;}
 const Target& target()const{return active_.value();}
 std::optional<tick> accept(size_t item,uint64_t e,tick raw)const{
  if(!active_||e!=epoch_||item!=active_->item||raw<active_->raw90||raw>=active_->raw_out90)return {};
  const auto& c=t_.clips()[item];return c.start90+raw-c.in90;
 }
 void stop(){active_.reset();}
};
} // namespace tvled_p1_mpls
