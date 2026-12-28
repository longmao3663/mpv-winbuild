// SPDX-License-Identifier: GPL-2.0-or-later
#include "p1-entry-gate.h"
#include "p1-onetrial-folder.h"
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
 {Op o;Gate g;o.await_ready=301;o.frozen=true;check(g.arm(o));check(!g.begin(o,&tex));check(o.stops==1&&o.prime==0);}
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
 check(s.observe(100,12100,true,false,V::unknown,I::hdr_rgb8,false,true)==N::wait_without_renew);
 check(s.observe(i==0?10100:5000,i==1?5000:12100,true,i==2,V::unknown,i==3?I::unknown:I::hdr_rgb8,false,true)==N::stop);}}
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
 ++valid.owner.birth;check(bytes!=p1trial::record(valid,cohort));--valid.owner.birth;
 ++valid.hard_until;check(!p1trial::first_scope(valid,cohort,100));check(bytes!=p1trial::record(valid,cohort));
 check(!p1trial::verify_consumed(files,good,valid,cohort,100,valid.owner));} printf("P1 entry gate: %d assertions; original black pre-roll permitted, movie Present1/audio remain closed until independent tagged proof, physical=0\n",tests);return 0;
 }catch(...){fprintf(stderr,"entry gate failed %d\n",tests);return 1;}
}
