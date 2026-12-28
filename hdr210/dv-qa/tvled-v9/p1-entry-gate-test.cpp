// SPDX-License-Identifier: GPL-2.0-or-later
#include "p1-entry-gate.h"
#include "p1-onetrial-folder.h"
#include "p1-supervisor-journal-win.h"
#include <fstream>
#include "p1-trial-scheduler.h"
#include <vector>
#include <cstdio>
#include <stdexcept>
using namespace p1entry;
struct Op{
 uint64_t t=1000;bool consent=true,used=false,grant=true,clean=true,unique=true,media=true,device=true,prep_ok=true,prime_ok=true,wait_ok=true;
 unsigned stops{},prep{},prime{},waits{},set_tag_after=2,await_ready=0;int deny=-1;Proof p=Proof::origin;
 bool simulate_drift=false,interrupted=false,stale_clock=false,frozen=false;uint64_t now(){return t;}
 bool live_private_grant(){return grant;}bool clean_exact_target(){return clean;}
 bool unique_clean_journal(){return unique;}bool source_device_audio_preflight(){return media;}
 bool consume_one_trial(){if(!consent||used)return false;return used=true;}
 Proof confirmed_pair(){return p;}bool record(Edge e){return int(e)!=deny;}
 void post_priority_stop()noexcept{++stops;}
 bool same_device_valid_frame(int*){return device;}
 bool original_prepare_to_sdr(){++prep;p=await_ready?Proof::origin:Proof::ready_sdr;if(simulate_drift)clean=false;return prep_ok;}
 bool original_prime_without_movie_flip(int*){++prime;if(interrupted)grant=false;return prime_ok;}
 bool wait_for_next_sample(){++waits;if(!frozen)t=stale_clock?t-1:t+100;if(!prime&&await_ready&&waits>=await_ready)p=Proof::ready_sdr;else if(prime&&set_tag_after&&waits>=set_tag_after+await_ready)p=Proof::tagged;return wait_ok;}
};
int main(){
 int tests=0,tex=3;auto check=[&](bool v){++tests;if(!v)throw tests;};
 try{
 {using namespace p1trial;using V=p1kodi_get::Observed;using I=p1kodi_get::PrepTransient;
  check(renewal_due(100,100,3100)==Next::wait_without_renew);
  check(renewal_due(100,349,3100)==Next::wait_without_renew);
  check(renewal_due(100,350,3100)==Next::cycle);
  check(renewal_due(100,99,3100)==Next::stop);
  check(renewal_due(100,3100,3100)==Next::stop);
  for(int i=0;i<6;i++){
   Settle s;check(s.observe(200,3200,true,false,V::ready_sdr,I::unknown)==Next::cycle);
   check(s.observe(500,3200,true,false,V::unknown,I::tagged_sdr,i!=1)==(i==1?Next::stop:Next::wait_without_renew));
   check(s.observe(i==2?2500:700,i==3?700:3200,true,i==4,
       i==2?V::unknown:i==5?V::ready_sdr:V::tagged_carrier,i==2?I::tagged_sdr:I::unknown,true)==
       (i==0?Next::cycle:Next::stop));
  }}
 {Op o;Gate g;check(!g.permit_movie(o));check(g.arm(o));check(!g.arm(o));check(!g.permit_movie(o));check(g.begin(o,&tex));
  check(!g.begin(o,&tex));check(!g.permit_movie(o));check(o.prime==1);check(g.await_tag(o));check(g.permit_movie(o));
  o.t+=20000;check(g.permit_movie(o));o.p=Proof::ready_sdr;check(!g.permit_movie(o));check(o.stops==1);g.stop(o);check(o.stops==1);}
 {Op o;Gate g;o.await_ready=3;check(g.arm(o));o.p=Proof::unknown;
 check(!g.permit_movie(o));}
 {Op o;Gate g;o.await_ready=3;check(g.arm(o));check(g.begin(o,&tex));check(o.waits==3&&o.prime==1);check(!g.permit_movie(o));check(g.await_tag(o));check(o.waits==5&&g.permit_movie(o));}
 {Op o;Gate g;o.await_ready=1501;o.frozen=true;check(g.arm(o));check(!g.begin(o,&tex));check(o.stops==1&&o.prime==0);}
 for(int i=0;i<11;++i){Op o;Gate g;switch(i){case 0:o.grant=false;break;case 1:o.clean=false;break;case 2:o.consent=false;break;
 case 3:o.used=true;break;case 4:o.unique=false;break;case 5:o.media=false;break;case 6:o.p=Proof::tagged;break;
 case 7:o.p=Proof::unknown;break;case 8:o.p=Proof::ready_sdr;break;case 9:o.deny=int(Edge::intent);break;case 10:o.t=UINT64_MAX;break;}
 check(!g.arm(o));check(o.stops==1&&!o.prep&&!o.prime&&!g.permit_movie(o));}
 for(int i=0;i<9;++i){Op o;Gate g;check(g.arm(o));int *t=&tex;switch(i){case 0:t=nullptr;break;case 1:o.device=false;break;case 2:o.prep_ok=false;break;case 3:o.simulate_drift=true;break;
 case 4:o.deny=int(Edge::prepare);break;case 5:o.deny=int(Edge::ready);break;case 6:o.deny=int(Edge::enable_attempt);break;case 7:o.prime_ok=false;break;case 8:o.interrupted=true;break;}
 check(!g.begin(o,t));check(o.stops==1&&!g.permit_movie(o));}
 {Op o;Gate g;check(g.arm(o)&&g.begin(o,&tex));o.p=Proof::expired_ready;check(g.await_tag(o)&&o.waits==2);}
 {Op o;Gate g;check(g.arm(o)&&g.begin(o,&tex));o.p=Proof::expired_ready;o.set_tag_after=0;check(!g.await_tag(o));}
 for(int i=0;i<8;++i){Op o;Gate g;check(g.arm(o)&&g.begin(o,&tex));switch(i){case 0:o.p=Proof::unknown;break;case 1:o.p=Proof::origin;break;case 2:o.grant=false;break;case 3:o.set_tag_after=0;break;
 case 4:o.wait_ok=false;break;case 5:o.set_tag_after=0;o.frozen=true;break;case 6:o.stale_clock=true;break;case 7:o.deny=int(Edge::tagged);break;}
 check(!g.await_tag(o));check(o.stops==1&&!g.permit_movie(o)&&o.prime==1);}
 for(int i=0;i<4;++i){Op o;Gate g;check(g.arm(o)&&g.begin(o,&tex)&&g.await_tag(o));switch(i){case 0:o.grant=false;break;case 1:o.clean=false;break;case 2:o.p=Proof::unknown;break;case 3:o.t--;break;}
 check(!g.permit_movie(o));check(o.stops==1);g.stop(o);check(o.stops==1);}
 {using V=p1kodi_get::Observed;using I=p1kodi_get::PrepTransient;using N=p1trial::Next;p1trial::Settle s;
 check(s.observe(10,1000,false,false,V::origin,I::unknown)==N::cycle);check(s.observe(20,1000,true,false,V::unknown,I::hdr_rgb8)==N::wait_without_renew);
 check(s.observe(30,1000,true,false,V::unknown,I::sdr_wcg)==N::wait_without_renew);check(s.observe(40,1000,true,false,V::ready_sdr,I::unknown)==N::cycle);
 check(s.observe(50,1000,true,false,V::tagged_carrier,I::unknown)==N::cycle);check(s.observe(60,1000,true,false,V::origin,I::unknown)==N::stop);}
 {using V=p1kodi_get::Observed;using I=p1kodi_get::PrepTransient;using N=p1trial::Next;for(int i=0;i<7;++i){
  p1trial::Settle s;check(s.observe(10,9000,true,false,V::unknown,I::sdr_wcg)==N::wait_without_renew);
  check(s.observe(i==0?2010:20,i==1?20:9000,i!=2,i==3,i==4?V::origin:(i==5?V::tagged_carrier:V::unknown),
                  i==6?I::hdr_rgb8:I::sdr_wcg)==N::stop);}}
 {using V=p1kodi_get::Observed;using I=p1kodi_get::PrepTransient;using N=p1trial::Next;p1trial::Settle s;
 check(s.observe(100,4000,true,false,V::origin,I::unknown)==N::wait_without_renew);
 check(s.observe(200,4000,true,false,V::ready_sdr,I::unknown)==N::cycle);
 check(s.observe(300,4000,true,false,V::ready_sdr,I::unknown,true)==N::wait_without_renew);
 check(s.observe(430,4000,true,false,V::tagged_carrier,I::unknown,true)==N::cycle);}
 {using V=p1kodi_get::Observed;using I=p1kodi_get::PrepTransient;using N=p1trial::Next;p1trial::Settle s;
 check(s.observe(100,4000,true,false,V::origin,I::unknown)==N::wait_without_renew);
 check(s.observe(2100,4000,true,false,V::origin,I::unknown)==N::stop);}
 {using V=p1kodi_get::Observed;using I=p1kodi_get::PrepTransient;using N=p1trial::Next;p1trial::Settle s;
 check(s.observe(100,12100,true,false,V::origin,I::unknown,false,true)==N::wait_without_renew);
 check(s.observe(4900,12100,true,false,V::unknown,I::hdr_rgb8,false,true)==N::wait_without_renew);
 check(s.observe(8600,12100,true,false,V::unknown,I::sdr_wcg,false,true)==N::wait_without_renew);
 check(s.observe(9000,12100,true,false,V::ready_sdr,I::unknown,false,true)==N::cycle);}
 {using V=p1kodi_get::Observed;using I=p1kodi_get::PrepTransient;using N=p1trial::Next;
 for(unsigned i=0;i<4;++i){p1trial::Settle s;
 check(s.observe(100,17100,true,false,V::unknown,I::hdr_rgb8,false,true)==N::wait_without_renew);
 check(s.observe(i==0?15100:5000,i==1?5000:17100,true,i==2,V::unknown,i==3?I::unknown:I::hdr_rgb8,false,true)==N::stop);}}
 {using V=p1kodi_get::Observed;using I=p1kodi_get::PrepTransient;using Q=p1kodi_get::SampleQuality;using N=p1trial::Next;
  // Two GETs straddled HDR->SDR; next complete sample is ready. No second
  // independently timed transient probe and no renewal while unavailable.
  p1trial::Settle s;
  check(s.observe(100,12100,true,false,V::unknown,I::hdr_rgb8,false,true)==N::wait_without_renew);
  check(s.observe(5600,12100,true,false,V::unknown,I::unknown,false,true,Q::unavailable)==N::wait_without_renew);
  check(s.observe(6060,12100,true,false,V::ready_sdr,I::unknown,false,true,Q::stable)==N::cycle);
  check(s.observe(6500,9500,true,false,V::unknown,I::unknown,true,true,Q::unavailable)==N::wait_without_renew);
  check(s.observe(6800,9500,true,false,V::tagged_carrier,I::unknown,true,true,Q::stable)==N::cycle);
  for(int i=0;i<5;++i){p1trial::Settle d;
    check(d.observe(100,17100,true,false,V::unknown,I::hdr_rgb8,false,true)==N::wait_without_renew);
    check(d.observe(i==0?15100:200,i==1?200:17100,true,i==2,V::unknown,I::unknown,false,i!=3,
          i==4?Q::invalid:Q::unavailable)==N::stop);
    check(d.observe(300,12100,true,false,V::ready_sdr,I::unknown,false,true)==N::stop);
  }
  p1trial::Settle before;check(before.observe(100,3100,false,false,V::unknown,I::unknown,false,false,Q::unavailable)==N::stop);
  p1trial::Settle slow;check(slow.observe(1000,16000,true,false,V::ready_sdr,I::unknown)==N::cycle);
  check(slow.observe(2000,16000,true,false,V::unknown,I::unknown,true,true,Q::unavailable)==N::wait_without_renew);
  check(slow.observe(7500,16000,true,false,V::tagged_carrier,I::unknown,true,true)==N::cycle);
  p1trial::Settle mode;check(mode.observe(100,3100,true,false,V::ready_sdr,I::unknown)==N::cycle);
  check(mode.observe(200,3100,true,false,V::unknown,I::unknown,true,true,Q::unavailable)==N::wait_without_renew);
  check(mode.observe(3100,3100,true,false,V::tagged_carrier,I::unknown,true,true)==N::stop);
 }
 {std::wstring good=L"p1-hdmi-00000000000000000000000000000001";
 check(p1trial::leaf_ok(good));for(auto wrong:{L"v9-core15",L"p1-hdmi-..",L"p1-hdmi-0000000000000000000000000000000Z",L"p1-hdmi-0000000000000000000000000000000/"})check(!p1trial::leaf_ok(wrong));
 p1trial::Files files;
 tvled_p1::supervision::Binding invalid{};tvled_p1::supervision::Digest none{};
 check(!p1trial::open_once(files,L"D:\\tvled-workspace\\br_dev_dv\\qa",good,invalid,none,[](auto&,auto&,auto&){return true;}));
 check(files.dir==INVALID_HANDLE_VALUE&&files.once==INVALID_HANDLE_VALUE);
 namespace sv=tvled_p1::supervision;sv::Binding valid{};valid.key.nonce[0]=1;valid.key.run=1;valid.key.target[0]=1;valid.key.baseline[0]=2;valid.key.approval[0]=3;
 uint32_t pid=70;for(auto a:{&valid.owner,&valid.controller,&valid.observer,&valid.watchdog}){a->pid=++pid;a->session=1;a->birth=1;a->image[0]=1;}
 valid.start_ms=100;valid.hard_until=valid.start_ms+sv::max_session_ms;sv::Digest cohort{};cohort[0]=1;check(p1trial::first_scope(valid,cohort,100));
 check(!p1trial::first_scope(valid,cohort,99));check(p1trial::first_scope(valid,cohort,60101));check(!p1trial::first_scope(valid,cohort,valid.hard_until));
 auto bytes=p1trial::record(valid,cohort);
 std::array<uint8_t,400> prior{};check(bytes.size()==prior.size());std::copy(bytes.begin(),bytes.end(),prior.begin());
 const auto leaf=L"p1-hdmi-"+p1trial::nonce_hex(valid.key.nonce);
 check(p1trial::matches_history(prior,leaf,valid.key.target,valid.key.baseline));
 for(int pos:{0,8,32,64}){prior[pos]^=1;check(!p1trial::matches_history(prior,leaf,valid.key.target,valid.key.baseline));prior[pos]^=1;}
 check(!p1trial::matches_history(prior,leaf,valid.key.baseline,valid.key.target));
 check(p1trial::matches_history(prior,leaf,valid.key.baseline,valid.key.target,true));
 check(!p1trial::matches_history(prior,leaf,none,valid.key.target,true));
 for(int pos:{0,8,32,64}){auto broken=prior;broken[pos]=0;check(!p1trial::matches_history(broken,leaf,valid.key.target,valid.key.baseline,true));}
  // Closed session's authenticated terminal receipts describe its old baseline.
 auto b=p1trial::history_binding(prior,leaf);check(bool(b));if(!b)throw tests;
 const auto hx=[](const auto& v){return p1trial::history_hex(v);};
 std::string identity=hx(b->key.nonce)+" "+std::to_string(b->key.run)+" "+hx(b->key.target)+" "+hx(b->key.baseline)+" "+hx(b->key.approval);
 for(const auto& a:{b->owner,b->controller,b->observer,b->watchdog})
   identity+=" "+std::to_string(a.pid)+" "+std::to_string(a.birth)+" "+std::to_string(a.session)+" "+hx(a.image);
 identity+=" "+std::to_string(b->start_ms)+" "+std::to_string(b->hard_until);
 auto make_tail=[&](int fault){
   std::string prev(64,'0'),out,zero(64,'0'),base=hx(b->key.baseline);
   for(unsigned i=0;i<4;++i){
      const unsigned kinds[]={2,9,3,4};
      const auto kind=i==1&&fault==1?5:kinds[i];
      const auto hashprev=i==2&&fault==2?zero:prev;
      const auto baselines=i==1||i==3?base+" "+(i==3&&fault==3?zero:base):zero+" "+zero;
      const auto payload=i==1?base+" 1 1100 1100 1":zero+" 0 0 0 0";
      auto row="YU-P1-LEASE 2 "+std::to_string(i+10)+" "+hashprev+" "+std::to_string(kind)+" "+
        identity+" 4 "+std::to_string(1200+i*100)+" 3100 "+std::to_string((1000ULL<<8)|12)+" "+baselines+" "+payload;
      if(i==2&&fault==4)row.replace(row.find(hx(b->key.target)),64,zero);
      sv::Digest h{};check(BCryptHash(BCRYPT_SHA256_ALG_HANDLE,nullptr,0,reinterpret_cast<PUCHAR>(row.data()),
                                 ULONG(row.size()),h.data(),ULONG(h.size()))==0);
      prev=hx(h);out+=row+" "+prev+"\n";
   }return out;
 };
 check(p1trial::history_recovered(make_tail(0),*b));
 for(int i=1;i<=4;++i)check(!p1trial::history_recovered(make_tail(i),*b));
 auto truncated=make_tail(0);truncated.pop_back();check(!p1trial::history_recovered(truncated,*b));
 auto other=*b;other.key.baseline[0]^=1;check(!p1trial::history_recovered(make_tail(0),other));
 check(p1trial::matches_history(prior,leaf,other.key.target,other.key.baseline,true));
 check(!p1trial::matches_history(prior,leaf,other.key.target,other.key.baseline,false));
  // Generate another terminal chain using the exact production journal writer.
 const auto fixture=L"p1-history-contract-"+std::to_wstring(GetCurrentProcessId())+L"-"+
                    std::to_wstring(GetTickCount64())+L".log";
 {
  sv::FileJournal log;check(log.create_new(fixture.c_str()));
  for(unsigned i=0;i<4;++i){
    const sv::Kind kinds[]={sv::Kind::stop,sv::Kind::finalize_ready,sv::Kind::claimed,sv::Kind::exact};
    sv::Record rec{kinds[i],*b,4,1200+i*100,3100,(1000ULL<<8)|12};
    if(i==1||i==3)rec.owner_state=rec.observer_state=b->key.baseline;
    if(i==1){rec.phase_pair=b->key.baseline;rec.phase_epoch=1;rec.owner_sample_ms=rec.observer_sample_ms=1100;rec.phase_class=1;}
    check(log.append(rec));
  }
 }
 std::string generated;{
   std::ifstream in(std::filesystem::path(fixture),std::ios::binary);
   check(in.good());generated.assign(std::istreambuf_iterator<char>(in),std::istreambuf_iterator<char>());
 }
 check(p1trial::history_recovered(generated,*b));check(DeleteFileW(fixture.c_str())!=FALSE);
 ++valid.owner.birth;check(bytes!=p1trial::record(valid,cohort));--valid.owner.birth;
 ++valid.hard_until;check(!p1trial::first_scope(valid,cohort,100));check(bytes!=p1trial::record(valid,cohort));
 check(!p1trial::verify_consumed(files,good,valid,cohort,100,valid.owner));} printf("P1 entry gate: %d assertions; original black pre-roll permitted, movie Present1/audio remain closed until independent tagged proof, physical=0\n",tests);return 0;
 }catch(...){fprintf(stderr,"entry gate failed %d\n",tests);return 1;}
}
