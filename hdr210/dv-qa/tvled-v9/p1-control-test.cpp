#include "p1-control-session.h"
#include <cstdio>
#include <iostream>
#include <vector>
#ifdef _WIN32
#include "p1-control-pipe.h"
#include "p1-control-shortcuts.h"
#include <fcntl.h>
#include <io.h>
#endif
using namespace tvled_p1;
struct Fake : Effects {
  int pauses=0, seeks=0, restores=0, primes=0; bool pass=true, held=false;
  uint32_t e=0;int64_t target=0; End reason=End::user;
  bool pause(bool) noexcept override { ++pauses; return pass; }
  bool prime_seek_resume(uint32_t ep) noexcept override {++primes;return pass && ep==e;}
  bool seek(uint32_t ep,int64_t us,bool on) noexcept override {++seeks;e=ep;target=us;held=on;return pass;}
  void request_restore(End why) noexcept override {++restores;reason=why;}
};
static int assertions=0;
#define REQUIRE(x) do{++assertions;if(!(x)){std::cerr<<__LINE__<<": "<<#x<<"\n";return 1;}}while(0)
static int selftest(){
  Fake f;std::string out;Session s(f,[&](std::string v){out+=v;},2000000);
  REQUIRE(!s.attach(false,true));REQUIRE(!s.attach(true,false));REQUIRE(s.attach(true,true));
  REQUIRE(!s.attach(true,true));REQUIRE(out=="P1 READY 1\n");REQUIRE(s.may_present(1));
  s.feed("C 1 1 PA");REQUIRE(f.pauses==0);s.feed("USE 0\nC 2 1 PAUSE 0\n");
  REQUIRE(f.pauses==1);REQUIRE(!s.may_present(1));REQUIRE(out.find("A 2 1 PAUSED\n")!=std::string::npos);
  s.feed("C 3 1 SEEK 1000000\n");REQUIRE(s.epoch()==2 && !s.may_present(1) && !s.may_present(2));
  REQUIRE(f.seeks==1 && f.e==2 && f.target==1000000 && f.held);
  s.seek_ready(1,1000000,true,true);s.seek_ready(2,999999,true,true);
  s.seek_ready(2,1000001,false,true);s.seek_ready(2,1000001,true,false);
  REQUIRE(s.state()==State::seeking);REQUIRE(out.find("A 3 ")==std::string::npos);
  s.seek_ready(2,1000010,true,true); REQUIRE(s.state()==State::paused && !s.may_present(2));
  s.feed("C 4 2 RESUME 0\n");REQUIRE(f.pauses==2 && s.may_present(2) && !s.may_present(1));
  s.feed("C 5 2 SEEK 0\n");s.feed("C 6 2 STOP 0\n"); // old epoch valid only to stop
  REQUIRE(s.state()==State::restoring && f.restores==1);s.end(End::focus_loss);
  s.seek_ready(3,1,true,true);REQUIRE(s.state()==State::restoring && f.restores==1);
  s.restore_receipt(true);s.restore_receipt(false);s.feed("C 7 3 RESUME 0\n");
  REQUIRE(s.state()==State::closed && out.ends_with("P1 STOPPING\nP1 END EXACT\n") && !s.may_present(3));
  {
    Fake fx;Session a(fx,[](std::string){},100);a.attach(true,true);
    a.track_drained(1,Track::audio);REQUIRE(a.state()==State::playing);
    a.feed("C 1 1 SEEK 40\n");a.track_drained(1,Track::video);
    a.seek_ready(2,41,true,true);REQUIRE(a.state()==State::playing);
    a.track_drained(2,Track::video);REQUIRE(a.state()==State::playing);
    a.track_drained(2,Track::audio);REQUIRE(fx.restores==1 && fx.reason==End::eof);
  }
  {
    Fake fx;Session a(fx,[](std::string){},100,false);a.attach(true,true);
    a.feed("C 1 1 SEEK 5\n");a.seek_ready(2,5,true,false);REQUIRE(a.state()==State::playing);
    a.track_drained(2,Track::video);REQUIRE(fx.reason==End::eof && fx.restores==1);
  }
  {
    Fake fx;std::string o;Session a(fx,[&](std::string x){o+=x;},100);a.attach(true,true);
    a.feed("C 1 1 PAUSE 0\nC 2 1 SEEK 4\nC 3 2 RESUME 0\n");
    REQUIRE(o.ends_with("P1 SEEK_PENDING 2 2\n") && fx.primes==0 && fx.pauses==1);
    a.seek_ready(1,9,true,true);a.seek_ready(2,4,true,false);
    REQUIRE(!a.may_present(2) && a.state()==State::seeking && fx.pauses==1 && fx.primes==1);
    a.seek_ready(2,4,true,true);
    REQUIRE(o.ends_with("A 2 2 PAUSED\nA 3 2 PLAYING\n") && a.may_present(2) && fx.pauses==2);
  }
  {
    Fake fx;std::string o;Session a(fx,[&](std::string x){o+=x;},100);a.attach(true,true);
    a.feed("C 1 1 PAUSE 0\nC 2 1 SEEK 4\nC 3 2 RESUME 0\nC 4 1 STOP 0\n");
    a.seek_ready(2,4,true,true);REQUIRE(a.state()==State::restoring && !a.may_present(2));
    REQUIRE(o.find("A 2 2")==std::string::npos && fx.restores==1);
  }
  for(auto why:{End::fullscreen_exit,End::focus_loss,End::eof,End::pipe_closed,End::backend,End::timeout}){
    Fake fx;std::string o;Session a(fx,[&](std::string v){o+=v;},10);
    REQUIRE(a.attach(true,true));a.end(why);a.end(End::user);a.restore_receipt(false);
    REQUIRE(fx.restores==1 && fx.reason==why && o.ends_with("P1 END UNKNOWN\n"));
  }
  for(const std::string& bad:std::vector<std::string>{
         "C 0 1 PAUSE 0\n","C 02 1 PAUSE 0\n","C 1 2 RESUME 0\n","C 1 1 SEEK -1\n",
         "C 1 1 SEEK 100\n","C 1 1 RESUME 1\n","C 1 1 EXIT 0\n",
         "C 1 1 PAUSE 0\r\n","\n",std::string(97,'x'),std::string(1,char(0)),
         "C 1 1 PAUSE 0\nC 1 1 RESUME 0\n","C 1 1 SEEK 2\nC 2 2 RESUME 0\n"}){
    Fake fx; Session a(fx,[](std::string){},100);a.attach(true,true);a.feed(bad);
    REQUIRE(a.state()==State::restoring && fx.restores==1 && fx.reason==End::protocol);
  }
  for(auto cmd:{"C 1 1 PAUSE 0\n","C 1 1 SEEK 20\n"}){
    Fake fx;Session a(fx,[](std::string){},100);a.attach(true,true);fx.pass=false;
    a.feed(cmd);REQUIRE(a.state()==State::restoring && fx.restores==1 && fx.reason==End::backend);
  }
#ifdef _WIN32
  {
    Fake fx;std::string o;Session a(fx,[&](std::string x){o+=x;},100);
    auto emit=[&](std::string x){o+=x;}; KeyBindings k;
    REQUIRE(k.parse("P2000.B2500.F2700.X1b00.X4601"));
    REQUIRE(k.match(0x20,0,false)==KeyAction::play);
    REQUIRE(k.match(0x20,0,true)==KeyAction::none);
    REQUIRE(k.match(0x46,1,false)==KeyAction::leave);
    REQUIRE(k.match(0x46,0,false)==KeyAction::none);
    REQUIRE(!dispatch_shortcut(KeyAction::play,a,0,100,emit));
    a.attach(true,true);
    REQUIRE(!handle_carrier_key(nullptr,nullptr,WM_KEYDOWN,0x20,0,k,a,0,100,emit));
    REQUIRE(dispatch_shortcut(KeyAction::play,a,0,100,emit) && o.ends_with("P1 KEY PAUSE 1 0\n"));
    REQUIRE(dispatch_shortcut(KeyAction::forward,a,3,100,emit) && o.ends_with("P1 KEY SEEK 1 99\n"));
    REQUIRE(dispatch_shortcut(KeyAction::forward,a,5000000,12012000,emit) && o.ends_with("P1 KEY SEEK 1 11970000\n"));
    auto len=o.size();
    REQUIRE(dispatch_shortcut(KeyAction::forward,a,11970289,12012000,emit)&&o.size()==len);
    REQUIRE(dispatch_shortcut(KeyAction::back,a,10,100,emit) && o.ends_with("P1 KEY SEEK 1 0\n"));
    REQUIRE(!dispatch_shortcut(KeyAction::forward,a,-1,100,emit));
    a.feed("C 1 1 PAUSE 0\nC 2 1 SEEK 3\n");
    REQUIRE(dispatch_shortcut(KeyAction::play,a,0,100,emit) && o.ends_with("P1 KEY RESUME 2 0\n"));
    REQUIRE(dispatch_shortcut(KeyAction::leave,a,0,100,emit) && fx.reason==End::fullscreen_exit);
    for(auto bad:{"P7302","B1b05","F420d","P2e03","P2c00","P2500.F2500","P0000","zzz","P2000."}){
      REQUIRE(!k.parse(bad) && k.match(0x20,0,false)==KeyAction::none);
    }
  }
  {
    HANDLE r=nullptr,w=nullptr; REQUIRE(CreatePipe(&r,&w,nullptr,0));
    Fake fx;std::string o;Session a(fx,[&](std::string x){o+=x;},100);
    a.attach(true,true);poll_pipe(a,r);REQUIRE(a.state()==State::playing);
    const char one[]="C 1 1 PA"; DWORD n=0;
    REQUIRE(WriteFile(w,one,sizeof(one)-1,&n,nullptr));poll_pipe(a,r);
    REQUIRE(a.state()==State::playing && fx.pauses==0);
    const char two[]="USE 0\n";REQUIRE(WriteFile(w,two,sizeof(two)-1,&n,nullptr));
    poll_pipe(a,r);REQUIRE(a.state()==State::paused && fx.pauses==1);
    CloseHandle(w);poll_pipe(a,r);CloseHandle(r);
    REQUIRE(a.state()==State::restoring && fx.reason==End::pipe_closed);
    poll_pipe(a,INVALID_HANDLE_VALUE);REQUIRE(fx.restores==1);
  }
#endif
  std::cout<<"P1 control: "<<assertions<<" assertions passed (mock, no display/audio)\n";return 0;
}
// Offline protocol peer only: no dependencies, display handles, HDMI setters,
// device or process launch; reconstructs no movie. NEVER package as a real owner.
int main(int argc,char** argv){
  if(argc==1)return selftest();
  if(argc!=2||std::string_view(argv[1])!="--p1-mock-stdio")return 64;
#ifdef _WIN32
  _setmode(_fileno(stdin),_O_BINARY);_setmode(_fileno(stdout),_O_BINARY);
#endif
  Fake f;Session s(f,[](std::string l){std::cout<<l<<std::flush;},7200000000LL);
  s.attach(true,true);
  for(int c; s.state()!=State::restoring && (c=std::getchar())!=EOF;){
    const char b=char(c);s.feed({&b,1});
    if(s.state()==State::seeking){s.seek_ready(s.epoch(),f.target,true,!f.held || f.primes>0);
      if(f.primes>0) s.seek_ready(s.epoch(),f.target,true,true); }
  }
  s.end(End::pipe_closed);s.restore_receipt(true);return 0;
}
