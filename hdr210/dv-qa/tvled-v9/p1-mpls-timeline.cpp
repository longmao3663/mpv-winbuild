// SPDX-License-Identifier: GPL-2.0-or-later
#include "p1-mpls-timeline.h"
#include <bluray.h>
#include <fstream>
#include <memory>
namespace fs=std::filesystem;
namespace tvled_p1_mpls {
namespace {
using Bytes=std::vector<unsigned char>;
struct Reader {
 const Bytes& b; size_t p,end;
 void bounds(size_t n)const{require(p<=end&&n<=end-p,"truncated MPLS");}
 uint32_t n(unsigned count){bounds(count);uint32_t v=0;while(count--)v=(v<<8)|b[p++];return v;}
 std::string str(size_t n){bounds(n);auto s=std::string((const char*)b.data()+p,n);p+=n;return s;}
 void skip(size_t n){bounds(n);p+=n;}
 Reader sub(size_t n){bounds(n);Reader r{b,p,p+n};p+=n;return r;}
};
Bytes metadata(const fs::path& p){
 std::ifstream f(p,std::ios::binary|std::ios::ate);require(!!f,"cannot open explicit playlist");
 const auto len=f.tellg();require(len>=32&&len<=4*1024*1024,"invalid playlist metadata size");
 Bytes b(static_cast<size_t>(len),0);f.seekg(0);require(!!f.read((char*)b.data(),std::streamsize(b.size())),"short metadata");return b;
}
// libbluray's public title info omits the actual filenames of dependent
// SubPlayItems. Prove the main file carries the co-timed DV stream for our
// SINGLE-M2TS reader; an external EL, distinct STC, still or angle must not
// silently turn into a "dual-layer" receipt. Not a replacement MPLS parser.
bool verify_mux(const Bytes&b,const std::vector<Clip>& clips){
 Reader h{b,0,b.size()};auto magic=h.str(8);
 require(magic=="MPLS0100"||magic=="MPLS0200"||magic=="MPLS0300","unsupported MPLS version");
 auto at=h.n(4),mark=h.n(4);require(at>=32&&at<mark&&mark<=b.size(),"invalid playlist offsets");
 Reader top{b,at,mark};auto length=top.n(4);auto pl=top.sub(length);pl.skip(2);
 require(pl.n(2)==clips.size(),"libbluray PlayItem count differs");auto ns=pl.n(2);
 require(ns<=1,"multiple subpaths not supported");
 for(const auto&c:clips){
  auto len=pl.n(2);auto pi=pl.sub(len);
  require(pi.str(5)==c.id&&pi.str(4)=="M2TS","main clip id/codec differs");
  auto flags=pi.n(2);require(!(flags&16)&&pi.n(1)==0,"angle or nonzero STC unsupported");
  auto in=pi.n(4),out=pi.n(4);require(2LL*in==c.in90&&2LL*out==c.out90,"main timing differs");
 }
 if(!ns){require(pl.p==pl.end,"unexpected trailing PlayList bytes");return false;}
 auto sz=pl.n(4);auto sp=pl.sub(sz);sp.skip(1);
 require(sp.n(1)==10,"non-DV dependent subpath unsupported");
 require(!(sp.n(2)&1),"repeating subpath unsupported");sp.skip(1);
 require(sp.n(1)==clips.size(),"non-1:1 dependent subpath unsupported");
 for(size_t i=0;i<clips.size();++i){
  auto len=sp.n(2);auto si=sp.sub(len);const auto&c=clips[i];
  require(si.str(5)==c.id&&si.str(4)=="M2TS","external EL clip unsupported");
  auto flags=si.n(4);require(!(flags&1)&&si.n(1)==0,"multi-clip dependent path or nonzero STC unsupported");
  auto in=si.n(4),out=si.n(4),ref=si.n(2),sync=si.n(4);
  require(2LL*in==c.in90&&2LL*out==c.out90&&ref==i&&2LL*sync==c.in90,"dependent timing differs");
  require(si.p==si.end,"dependent PlayItem extension unsupported");
 }
 require(sp.p==sp.end&&pl.p==pl.end,"unexpected trailing subpath bytes");return true;
}
fs::path enclosed(const fs::path& root,const fs::path& leaf){
 const auto p=fs::canonical(leaf);auto rel=p.lexically_relative(root);
 require(!rel.empty()&&!rel.is_absolute()&&*rel.begin()!=".."&&fs::is_regular_file(p),"source escapes selected disc or is not regular");return p;
}
}
Timeline Timeline::open(const fs::path&disc,std::string_view id){
 require(id5(id),"explicit five-digit MPLS ID required");const auto root=fs::canonical(disc);
 const auto pl=enclosed(root,root/"BDMV"/"PLAYLIST"/(std::string(id)+".mpls"));auto bytes=metadata(pl);
 require(!fs::exists(root/"AACS")&&!fs::exists(root/"BDSVM"),"protected disc unsupported");
 auto path=root.u8string();std::unique_ptr<BLURAY,decltype(&bd_close)> bd(bd_open(reinterpret_cast<const char*>(path.c_str()),nullptr),bd_close);
 require(!!bd,"cannot open BDMV root");auto discinfo=bd_get_disc_info(bd.get());
 require(discinfo&&!discinfo->aacs_detected&&!discinfo->bdplus_detected,"unsupported protected/unknown disc");
 const auto num=unsigned(std::stoul(std::string(id)));
 std::unique_ptr<BLURAY_TITLE_INFO,decltype(&bd_free_title_info)> ti(bd_get_playlist_info(bd.get(),num,0),bd_free_title_info);
 require(ti&&ti->playlist==num&&ti->angle_count==1&&ti->clips&&ti->clip_count>0&&ti->clip_count<=65535,"playlist unavailable or multi-angle");
 std::vector<Clip> v;std::vector<Mark> m;v.reserve(ti->clip_count);
 for(unsigned i=0;i<ti->clip_count;i++){
  const auto& c=ti->clips[i];std::string cid(c.clip_id,5);require(c.clip_id[5]==0&&id5(cid),"invalid clip filename");
  require(!c.still_mode&&c.video_stream_count==1&&c.video_streams&&c.dv_stream_count<=1,"unsupported still/multi-video presentation");
  auto path=enclosed(root,root/"BDMV"/"STREAM"/(cid+".m2ts"));
  unsigned el=0;if(c.dv_stream_count){require(c.dv_streams!=nullptr,"missing DV stream descriptors");el=c.dv_streams[0].pid;}
  require(c.in_time<=INT64_MAX&&c.out_time<=INT64_MAX&&c.start_time<=INT64_MAX,"unsupported timestamp");
  v.push_back({cid,path,tick(c.in_time),tick(c.out_time),tick(c.start_time),c.video_streams[0].pid,el});
 }
 const bool mux=verify_mux(bytes,v);
 for(const auto&c:v)require(!c.el_pid||mux,"DV stream lacks verified muxed path");
 // Only entry marks are selectable chapters, not link/cut marks.
 require(!ti->chapter_count||ti->chapters,"chapter metadata missing");
 for(unsigned i=0;i<ti->chapter_count;++i){const auto &c=ti->chapters[i];require(c.start<=INT64_MAX,"unsupported chapter");m.push_back({c.clip_ref,tick(c.start)});}
 require(ti->duration<=INT64_MAX,"unsupported duration");
 return checked(std::move(v),std::move(m),tick(ti->duration));
}
} // namespace tvled_p1_mpls
