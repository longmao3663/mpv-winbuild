// SPDX-License-Identifier: GPL-2.0-or-later
#include "p1-mpls-origin.h"
#include <iostream>
using namespace tvled_p1_mpls;
static unsigned assertions=0;
static void check(bool x){require(x,"test assertion failed");++assertions;}
template<class F> void rejects(F&& f){try{f();}catch(const std::exception&){++assertions;return;}throw std::runtime_error("expected rejection");}
int main(int argc,char**argv)try{
 std::vector<Clip> clips={{"10000","a",45000,135000,0},{"10001","b",450000,540000,90000},{"10000","a",45000,135000,180000}};
 auto t=Timeline::checked(clips,{{0,0},{1,90001},{2,180002}},270000);
 check(t.locate(89999).item==0);check(t.locate(90000).item==1);
 check(t.locate(90000).raw90==450000);check(t.locate(180000).item==2);
 check(t.chapter(2).raw90==45002);check(t.locate(90000).raw_us()==5000000);
 check(t.locate(90000).video_relative_us(3000000)==2000000);
 check(t.locate(90000).video_relative_us(5000001)==0);
 Cursor c(t);auto e1=c.begin(88888);check(!c.accept(0,e1,133887));check(c.accept(0,e1,134999)==89999);check(!c.accept(0,e1,135000));
 auto e2=c.begin(90000);check(!c.accept(0,e1,134999));check(!c.accept(0,e2,450000));check(c.accept(1,e2,450000)==90000);
 auto e3=c.begin(180000);check(!c.accept(0,e1,45000));check(c.accept(2,e3,45000)==180000);
 c.stop();check(!c.accept(2,e3,45001));rejects([&]{t.locate(-1);});rejects([&]{t.locate(t.duration90());});rejects([&]{t.chapter(3);});
 rejects([&]{Timeline::checked(clips,{},9);});rejects([&]{Timeline::checked(clips,{{0,90000}},270000);});rejects([&]{Timeline::checked(clips,{{3,0}},270000);});
 auto v=clips;v[1].start90--;rejects([&]{Timeline::checked(v,{},270000);});v=clips;v[0].out90=v[0].in90;rejects([&]{Timeline::checked(v,{},270000);});
 v=clips;v[2].out90=INT64_C(1)<<33;rejects([&]{Timeline::checked(v,{},270000);});
 rejects([&]{Timeline::open({},"../00");});rejects([&]{t.locate(0).video_relative_us(-1);});rejects([&]{from_us(INT64_MAX);});
 std::cout<<"synthetic_assertions="<<assertions<<" hdmi=0 audio=0\n";
 if(argc==1)return 0;if(argc!=3)return 64;
 auto real=Timeline::open(argv[1],argv[2]);std::cout<<"playlist="<<argv[2]<<" playitems="<<real.clips().size()<<" chapters="<<real.chapters().size()<<" duration90="<<real.duration90()<<"\n";
 for(size_t i=0;i<(std::min)(real.clips().size(),size_t(3));++i){const auto&clip=real.clips()[i];auto target=real.locate(clip.start90);auto origin=probe_bl_start_us(clip);
  std::cout<<"item="<<i<<" clip="<<clip.id<<" start90="<<clip.start90<<" IN90="<<clip.in90<<" OUT90="<<clip.out90<<" BL_PID="<<clip.bl_pid<<" EL_PID="<<clip.el_pid<<" bl_start_us="<<origin<<" relative_seek_us="<<target.video_relative_us(origin)<<"\n";
 }
 if(real.chapters().size()>1){auto a=real.chapter(1);std::cout<<"chapter_index=1 item="<<a.item<<" playlist90="<<a.playlist90<<" raw90="<<a.raw90<<"\n";}
 return 0;
}catch(const std::exception&e){std::cerr<<"FAIL "<<e.what()<<"\n";return 1;}
