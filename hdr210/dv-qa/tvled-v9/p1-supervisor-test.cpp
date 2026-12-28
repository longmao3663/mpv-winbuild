// SPDX-License-Identifier: GPL-2.0-or-later
// Mock contract test; no physical entry. Only creates an isolated evidence file.
#include "p1-supervisor-lease.h"
#include "p1-supervisor-journal-win.h"
#include <vector>
#include <functional>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <thread>
using namespace tvled_p1::supervision;
static unsigned n=0;
#define CHECK(x) do{++n;if(!(x)){std::fprintf(stderr,"FAIL %d: %s\n",__LINE__,#x);std::exit(1);}}while(0)
static Digest dg(uint8_t c){Digest d{};d[0]=c;return d;}
static Actor actor(unsigned id){return {id,uint64_t(id)+100,1,dg(uint8_t(id))};}
static Binding binding(){
 Key k{};k.run=1;k.nonce[0]=1;k.target=dg(11);k.baseline=dg(12);k.approval=dg(13);
 return {k,actor(1),actor(2),actor(3),actor(4),100,12000000};
}
struct MockClock final:Clock {
 uint64_t t=100;
 uint64_t now_ms()const noexcept override{return t;}
};
struct MockAuth final:Auth {
 std::array<bool,5> retained{false,true,true,true,true};
 std::vector<Receipt> trusted;bool actual_owner=true;
 bool live(const Actor& a)const noexcept override{return a.pid<retained.size()&&retained[a.pid]&&a==actor(unsigned(a.pid));}
 bool verify(const Receipt& r)const noexcept override{return live(r.actor)&&std::find(trusted.begin(),trusted.end(),r)!=trusted.end();}
 bool original_caller(const Actor& a,const Key&,uint64_t sw)const noexcept override{return actual_owner&&sw&&a==actor(1)&&live(a);}
 Receipt sign(Receipt r){r.mac=dg(133);trusted.push_back(r);return r;}
};
struct MockJournal final:Journal {
 std::vector<Record> records;
 bool fail=false;std::function<void()> during;
 bool append(const Record& r)noexcept override{
    if(during)during();
    if(fail)return false;records.push_back(r);return true;
 }
};
struct Case {
 Binding b=binding();MockClock clk;MockAuth auth;MockJournal j;Lease l{b,j,clk};
 Receipt r(Role role,uint64_t seq,uint64_t ack,Purpose p=Purpose::renew,uint64_t sw=0){
    Actor a=role==Role::owner?b.owner:role==Role::controller?b.controller:b.observer;
    return auth.sign({b.key,a,role,p,seq,ack,clk.t,sw,true,p==Purpose::restore?b.key.baseline:dg(20),{}});
 }
 Renewal renewals(uint64_t seq,uint64_t ack){return {r(Role::owner,seq,ack),r(Role::controller,seq,ack),r(Role::observer,seq,ack)};}
 Restoration restored(){return {r(Role::owner,l.seq_for_transport(),l.until_for_transport(),Purpose::restore,l.stop_word()),
     r(Role::observer,l.seq_for_transport(),l.until_for_transport(),Purpose::restore,l.stop_word())};}
 bool arm(){return l.arm(clk.t,renewals(1,0),auth)&&l.acknowledge_grant(clk.t,renewals(1,l.until_for_transport()),auth);}
 bool renew(){return l.renew(clk.t,renewals(l.seq_for_transport()+1,l.until_for_transport()),auth)&&l.acknowledge_grant(clk.t,renewals(l.seq_for_transport(),l.until_for_transport()),auth);}
 void stop(Stop why){l.urgent_stop(why,clk.t);}
 bool live(){return !l.cancelled(clk.t);}
};
int wmain(int argc,wchar_t** argv){
 if(argc!=2||wcscmp(argv[1],L"--self-test"))return 64;
 static_assert(!Lease::physical_authority);
 {Case c;CHECK(c.l.cancelled(100));CHECK(c.arm());CHECK(c.l.until_for_transport()==3100);
  CHECK(c.live());CHECK(c.j.records.size()==2);CHECK(!c.l.physically_confirmed());
  for(unsigned i=1;i<=10800;++i){c.auth.trusted.clear();c.clk.t=100+1000ULL*i;CHECK(c.renew());CHECK(c.live());CHECK(c.l.until_for_transport()==c.clk.t+3000);}
  CHECK(c.j.records.size()==21602);CHECK(c.l.seq_for_transport()==10801);
  CHECK(!c.l.current_public_state(c.clk.t,actor(2),c.b.key.target).admitted);
  CHECK(!c.l.current_public_state(c.clk.t,c.b.owner,dg(99)).admitted);
  c.clk.t+=100;c.stop(Stop::eof);auto sw=c.l.stop_word();CHECK(!c.live());
  c.clk.t+=10;c.stop(Stop::user);CHECK(sw==c.l.stop_word());
  CHECK(!c.l.claim_restore(c.clk.t,c.b.controller,c.auth));
  c.auth.actual_owner=false;CHECK(!c.l.claim_restore(c.clk.t,c.b.owner,c.auth));c.auth.actual_owner=true;
  CHECK(c.l.claim_restore(c.clk.t,c.b.owner,c.auth));CHECK(!c.l.claim_restore(c.clk.t,c.b.owner,c.auth));
  CHECK(c.l.finish(c.clk.t,c.restored(),c.auth));CHECK(c.l.phase()==Phase::exact);
  CHECK(!c.l.physically_confirmed());CHECK(!c.renew());CHECK(!c.arm());}
 // A single preparation grant has an absolute startup deadline. Independent
 // READY/tagged proofs must not downgrade to 3s before the first film Present.
 auto prepare=[](Case& c){
   c.clk.t=1000;auto r=c.renewals(2,c.l.until_for_transport());
   r.owner.observed_state=r.observer.observed_state=c.b.key.baseline;
   r.owner=c.auth.sign(r.owner);r.observer=c.auth.sign(r.observer);
   return c.l.renew(c.clk.t,r,c.auth,true)&&c.l.acknowledge_grant(c.clk.t,c.renewals(2,c.l.until_for_transport()),c.auth);
 };
 auto hold=[](Case& c){
   return c.l.renew(c.clk.t,c.renewals(c.l.seq_for_transport()+1,c.l.until_for_transport()),c.auth,false,true)&&
      c.l.acknowledge_grant(c.clk.t,c.renewals(c.l.seq_for_transport(),c.l.until_for_transport()),c.auth);
 };
 {Case c;CHECK(c.arm());CHECK(prepare(c));CHECK(c.l.until_for_transport()==16000);
   c.clk.t=7500;CHECK(hold(c));CHECK(c.l.until_for_transport()==16000);
   c.clk.t=10700;CHECK(hold(c));CHECK(c.l.until_for_transport()==16000);
   c.clk.t=11200;CHECK(c.renew());CHECK(c.l.until_for_transport()==14200);
   c.clk.t=11700;CHECK(!hold(c));CHECK(c.l.until_for_transport()==14200);}
 {Case c;CHECK(c.arm());c.clk.t=1000;CHECK(!hold(c));CHECK(c.l.until_for_transport()==3100);}
 {Case c;CHECK(c.arm());CHECK(prepare(c));c.clk.t=16000;CHECK(!hold(c));CHECK(!c.live());CHECK(c.l.current_public_state(c.clk.t,c.b.owner,c.b.key.target).reason==Stop::expired);}
 {Case c;CHECK(c.arm());CHECK(prepare(c));c.clk.t=9000;c.stop(Stop::user);CHECK(!hold(c));CHECK(!c.live());}
 // Cold launch can take longer than a sample. It never extends a sample.
 {Case c;c.clk.t=1400;CHECK(c.arm());CHECK(c.live());}
 {Case c;auto old=c.renewals(1,0);c.clk.t=1400;CHECK(!c.l.arm(c.clk.t,old,c.auth));}
 {Case c;c.clk.t=c.b.start_ms+bootstrap_ms;CHECK(!c.arm());}
 // Simulate a decoder/DRS/driver hang: read-only worker view expires without
 // having to run renew() or process the ordinary control queue.
 {Case c;CHECK(c.arm());c.clk.t=3100;CHECK(!c.live());c.l.poll(c.clk.t,c.auth);
  CHECK(c.l.phase()==Phase::stopping);CHECK(c.l.current_public_state(c.clk.t,c.b.owner,c.b.key.target).reason==Stop::expired);
  c.clk.t+=recovery_ms;c.l.poll(c.clk.t,c.auth);CHECK(c.l.phase()==Phase::unknown);
  CHECK(!c.l.claim_restore(c.clk.t,c.b.owner,c.auth));CHECK(!c.l.physically_confirmed());}
 for(unsigned i=1;i<=4;++i){Case c;CHECK(c.arm());c.clk.t=200;c.auth.retained[i]=false;c.l.poll(c.clk.t,c.auth);
    CHECK(!c.live());CHECK(c.l.phase()==(i==1?Phase::unknown:Phase::stopping));
    if(i==1)CHECK(!c.l.claim_restore(c.clk.t,c.b.owner,c.auth));}
 // Every authenticated field: replay and tamper, stale ACK, wrong role/target,
 // owner generation, observed link drift, stale/future read, health failure.
 for(unsigned i=0;i<13;++i){
   Case c;CHECK(c.arm());c.clk.t=1000;auto r=c.renewals(2,3100);
   switch(i){
       case 0:r.owner.seq=1;break;
       case 1:r.controller.ack_until=3000;break;
       case 2:r.observer.key.target=dg(200);break;
       case 3:r.owner.actor.birth++;break;
       case 4:r.observer.key.run++;break;
       case 5:r.observer.role=Role::owner;break;
       case 6:r.owner.mac={};break;
       case 7:r.observer.healthy=false;r.observer=c.auth.sign(r.observer);break;
       case 8:r.observer.observed_state=dg(30);r.observer=c.auth.sign(r.observer);break;
       case 9:r.observer.sample_ms=99;r.observer=c.auth.sign(r.observer);break;
       case 10:r.observer.sample_ms=1001;r.observer=c.auth.sign(r.observer);break;
       case 11:r.controller.purpose=Purpose::restore;r.controller=c.auth.sign(r.controller);break;
       case 12:r.owner.stop_word=1;r.owner=c.auth.sign(r.owner);break;
   }
   CHECK(!c.l.renew(c.clk.t,r,c.auth));CHECK(c.l.until_for_transport()==3100);
   CHECK(c.l.phase()==Phase::stopping);CHECK(!c.live());
 }
 {Case c;CHECK(c.arm());c.clk.t=110;CHECK(!c.renew());CHECK(c.live());CHECK(c.j.records.size()==2);}
 {Case c;CHECK(c.arm());c.clk.t=3000;auto r=c.renewals(2,3100);
  c.j.during=[&]{c.clk.t=3150;};CHECK(!c.l.renew(3000,r,c.auth));CHECK(!c.live());
  CHECK(c.l.until_for_transport()==3100);CHECK(c.l.seq_for_transport()==1);}
 {Case c;CHECK(c.arm());c.clk.t=1000;c.j.during=[&]{std::thread t([&]{c.stop(Stop::pipe_closed);});t.join();};
  CHECK(!c.renew());CHECK(!c.live());CHECK(c.l.seq_for_transport()==1);}
 {Case c;c.j.fail=true;CHECK(!c.arm());CHECK(c.l.phase()==Phase::refused);CHECK(!c.live());}
 {Case c;CHECK(c.arm());c.clk.t=1000;c.j.fail=true;CHECK(!c.renew());CHECK(!c.live());
  CHECK(c.l.claim_restore(c.clk.t,c.b.owner,c.auth));CHECK(!c.l.finish(c.clk.t,c.restored(),c.auth));
  CHECK(c.l.phase()==Phase::unknown);}
 {Case c;CHECK(c.arm());c.clk.t=200;c.stop(Stop::focus);c.l.poll(c.clk.t,c.auth);
  CHECK(c.l.claim_restore(c.clk.t,c.b.owner,c.auth));auto rr=c.restored();rr.observer.observed_state=dg(90);rr.observer=c.auth.sign(rr.observer);
  CHECK(!c.l.finish(c.clk.t,rr,c.auth));CHECK(c.l.phase()==Phase::unknown);}
 {Case c;CHECK(c.arm());c.clk.t=200;c.stop(Stop::fullscreen_exit);c.l.poll(c.clk.t,c.auth);
  CHECK(!c.l.finish(c.clk.t,c.restored(),c.auth));CHECK(c.l.phase()==Phase::stopping);}
 {Case c;CHECK(c.arm());c.clk.t=200;c.stop(Stop::pipe_closed);c.l.poll(c.clk.t,c.auth);
  CHECK(c.l.claim_restore(c.clk.t,c.b.owner,c.auth));auto rr=c.restored();rr.owner.stop_word=0;rr.owner=c.auth.sign(rr.owner);
  CHECK(!c.l.finish(c.clk.t,rr,c.auth));CHECK(c.l.phase()==Phase::unknown);}
 {auto b=binding();b.hard_until=1100;MockJournal j;MockClock clk;MockAuth a;Lease l(b,j,clk);
  Case c;auto q=c.renewals(1,0);a.trusted=c.auth.trusted;CHECK(l.arm(100,q,a));auto g=c.renewals(1,1100);a.trusted=c.auth.trusted;CHECK(l.acknowledge_grant(100,g,a));CHECK(l.until_for_transport()==1100);
  c.clk.t=900;clk.t=900;auto r=c.renewals(2,1100);a.trusted=c.auth.trusted;CHECK(l.renew(900,r,a));auto h=c.renewals(2,1100);a.trusted=c.auth.trusted;CHECK(l.acknowledge_grant(900,h,a));
  CHECK(l.until_for_transport()==1100);CHECK(l.cancelled(1100));}
 {Case c;CHECK(c.arm());c.clk.t=99;c.l.poll(99,c.auth);CHECK(!c.live());}
 {Case c;CHECK(c.l.arm(c.clk.t,c.renewals(1,0),c.auth));CHECK(c.l.cancelled(c.clk.t));
  CHECK(c.l.acknowledge_grant(c.clk.t,c.renewals(1,3100),c.auth));CHECK(c.live());c.clk.t=2000;
  CHECK(c.l.renew(c.clk.t,c.renewals(2,3100),c.auth));CHECK(c.l.until_for_transport()==5000);
  CHECK(c.l.current_public_state(c.clk.t,c.b.owner,c.b.key.target).lease_until==3100);
  c.clk.t=3100;CHECK(!c.live());CHECK(!c.l.acknowledge_grant(c.clk.t,c.renewals(2,5000),c.auth));}
 // Genuine Windows durable file journal, synthetic record only. File remains
 // for external inspection; a second handle may not overwrite the pending file.
 {std::wstring path=L"p1-supervisor-journal-"+std::to_wstring(GetCurrentProcessId())+L"-"+std::to_wstring(GetTickCount64())+L".log";
  FileJournal file;CHECK(file.create_new(path.c_str()));auto b=binding();
  CHECK(file.append({Kind::armed,b,1,100,3100,0,dg(20),dg(20)}));
  CHECK(file.append({Kind::renewed,b,2,400,3400,0,dg(21),dg(21)}));
  FileJournal foreign;CHECK(!foreign.create_new(path.c_str()));
  std::printf("durable mock journal: %ls\n",path.c_str());}
 {HANDLE ev=CreateEventW(nullptr,TRUE,FALSE,nullptr);CHECK(ev);CHECK(!urgent_event_ready(ev));
  CHECK(SetEvent(ev));CHECK(urgent_event_ready(ev));CloseHandle(ev);CHECK(urgent_event_ready(nullptr));}
 {HANDLE events[5]{};for(auto& h:events){h=CreateEventW(nullptr,TRUE,FALSE,nullptr);CHECK(h);}
  NativeWaits w{events[0],events[1],events[2],events[3],events[4]};
  const Stop want[]{Stop::user,Stop::owner_dead,Stop::controller_dead,Stop::observer_dead,Stop::watchdog_dead};
  CHECK(native_wait_cancel(w,0)==Stop::none);
  for(unsigned i=0;i<5;++i){CHECK(SetEvent(events[i]));CHECK(native_wait_cancel(w,0)==want[i]);CHECK(ResetEvent(events[i]));}
  auto b=binding();MockAuth a;CHECK(!verified_waits(w,b,a)); // anonymous events cannot be accepted as process roles
  for(auto h:events)CloseHandle(h);
  CHECK(native_wait_cancel({},0)==Stop::protocol);}
 std::printf("PASS %u assertions; disarmed supervisor, no HDMI/DRS/driver operations.\n",n);
 return 0;
}
