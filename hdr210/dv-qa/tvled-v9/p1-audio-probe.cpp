// SPDX-License-Identifier: GPL-2.0-or-later
#include "p1-audio-session.h"
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <thread>
using namespace tvled_p1_audio;
using namespace std::chrono;
template<class F> bool until(F f,int ms) { auto end=steady_clock::now()+milliseconds(ms);do {if(f())return true;std::this_thread::sleep_for(milliseconds(10));}while(steady_clock::now()<end);return false;}
static int step=0;
#define CHECK(e) do{++step;if(!(e)){std::cerr<<"FAIL step "<<step<<" line "<<__LINE__<<": "<<#e<<"; session="<<s.error()<<" phase="<<int(s.phase())<<"\n";return 1;}}while(0)
int main(int argc,char** argv){
    if(argc!=3 && argc!=4 && argc!=5){std::cerr<<"usage: probe FILM LOCAL_SHORT_WAV [sustain_seconds=0..300] [expect_exact_extension=0|1]\n";return 2;}
    int sustain=argc>=4?std::atoi(argv[3]):0;if(sustain<0 || sustain>300)return 2;
    Session s;Clock c;
    const std::string a="wasapi/{11111111-1111-1111-1111-111111111111}";
    const std::string aa="{0.0.0.00000000}.{11111111-1111-1111-1111-111111111111}";
    const std::string bb="{0.0.0.00000000}.{22222222-2222-2222-2222-222222222222}";
    EndpointLock l;
    CHECK(!l.configure(Sink::Wasapi,""));CHECK(!l.configure(Sink::Wasapi,"auto"));
    CHECK(!l.configure(Sink::Wasapi,"wasapi/default"));CHECK(!l.configure(Sink::Wasapi,"wasapi/0"));CHECK(!l.configure(Sink::Wasapi,"wasapi/Sony HDMI"));
    CHECK(!l.configure(Sink::Wasapi,a+"x"));CHECK(!l.configure(Sink::Null,a));
    CHECK(l.configure(Sink::Wasapi,a) && l.expected()==aa);
    CHECK(l.observe(a,"wasapi","")==EndpointState::Pending); // config alone not proof
    CHECK(l.observe(a,"wasapi",aa)==EndpointState::Verified);
    CHECK(l.observe(a,"wasapi",aa)==EndpointState::Verified); // default change elsewhere ignored
    CHECK(l.observe(a,"wasapi",bb)==EndpointState::Rejected);
    CHECK(l.observe(a,"wasapi",aa)==EndpointState::Rejected); // no auto recovery
    CHECK(l.configure(Sink::Wasapi,"wasapi/"+aa));
    CHECK(l.observe(a,"wasapi",aa)==EndpointState::Verified);
    CHECK(l.observe(a,"","")==EndpointState::Rejected); // unplug
    CHECK(l.configure(Sink::Wasapi,a));
    CHECK(l.observe("auto","wasapi",aa)==EndpointState::Rejected);
    CHECK(l.configure(Sink::Wasapi,a));
    CHECK(l.observe(a,"null","")==EndpointState::Rejected);
    CHECK(l.configure(Sink::Wasapi,a));CHECK(l.observe(a,"wasapi",aa)==EndpointState::Verified);
    l.begin_explicit_reconfigure();CHECK(l.observe(a,"","")==EndpointState::Pending);
    CHECK(l.observe(a,"wasapi",aa)==EndpointState::Verified);
    CHECK(l.configure(Sink::Null,"") && l.observe("auto","null","")==EndpointState::NotPhysical);
    // Check extension detection without loading any media or initializing a WASAPI device.
    auto h=mpv_create();CHECK(h);
    CHECK(mpv_set_option_string(h,"config","no")>=0);
    CHECK(mpv_set_option_string(h,"ao","null")>=0);
    int exact_opt=mpv_set_option_string(h,"wasapi-exact-device","yes");
    CHECK(mpv_initialize(h)>=0);
    char* id=nullptr;
    int exact_prop=mpv_get_property(h,"current-audio-device-id",MPV_FORMAT_STRING,&id);
    std::cout<<"extension option="<<exact_opt<<" endpoint_property="<<exact_prop<<" (no audio open)\n";
    if(id)mpv_free(id);
    if(argc==5){
      bool expected=std::atoi(argv[4])!=0;
      if(expected){CHECK(exact_opt>=0&&exact_prop==MPV_ERROR_PROPERTY_UNAVAILABLE);}
      else {CHECK(exact_opt<0 && exact_prop==MPV_ERROR_PROPERTY_NOT_FOUND);}
    }
    mpv_terminate_destroy(h);
    CHECK(!s.open(argv[1],Sink::Wasapi,false)); // no endpoint, refuses before creation
    CHECK(!s.open(argv[1],Sink::Wasapi,FormatPolicy::RequireEncoded,"wasapi/0"));
    CHECK(classify_end(MPV_END_FILE_REASON_EOF)==Phase::Eof && classify_end(MPV_END_FILE_REASON_STOP)==Phase::Stopped &&
          classify_end(MPV_END_FILE_REASON_QUIT)==Phase::Stopped && classify_end(MPV_END_FILE_REASON_REDIRECT)==Phase::Failed &&
          classify_end(MPV_END_FILE_REASON_ERROR)==Phase::Failed && classify_end(999)==Phase::Failed);
    CHECK(!s.open(argv[1],Sink::Null,FormatPolicy::RequireEncoded,"wasapi/invalid-offline-fixture") && s.output_status()==AOStatus::Failed);
    CHECK(s.open(argv[1],Sink::Null));CHECK(until([&]{s.poll();return s.loaded();},10000));
    auto ts=s.tracks(); CHECK(ts.size()>=2);
    for(auto&t:ts)std::cout<<"track "<<t.id<<" ff-index="<<t.ff_index<<" pid="<<t.pid<<" codec="<<t.codec<<" selected="<<t.selected<<"\n";
    CHECK(!s.select_track(-999));CHECK(s.select_track(ts.front().id)); CHECK(!s.clock().valid);CHECK(s.pause(false));
    CHECK(until([&]{c=s.clock();return c.valid;},10000));double first=c.seconds;auto ep=c.epoch;
    CHECK(until([&]{c=s.clock();return c.valid && c.epoch==ep && c.seconds>=first+0.25;},3000));
    auto o=s.output();std::cout<<"first_pts="<<first<<" next_pts="<<c.seconds<<" ao="<<o.ao<<" format="<<o.format<<" Hz="<<o.rate<<"\n";
    if(sustain>0){auto start=steady_clock::now();double base=c.seconds,prev=base,max_gap=0,worst_drift=0;
      size_t n=0;bool good=true;auto end=start+seconds(sustain);
      while(steady_clock::now()<end){std::this_thread::sleep_for(milliseconds(20));auto now=steady_clock::now();c=s.clock();
        if(!c.valid || c.epoch!=ep || c.seconds<prev){good=false;break;}
        max_gap=std::max(max_gap,c.seconds-prev);worst_drift=std::max(worst_drift,std::abs((c.seconds-base)-duration<double>(now-start).count()));prev=c.seconds;++n;
      }
      std::cout<<"sustain seconds="<<(prev-base)<<" valid_samples="<<n<<" max_increment="<<max_gap<<" worst_media_minus_wall_abs="<<worst_drift<<"\n";
      CHECK(good && n>0 && prev-base>sustain-0.5 && worst_drift<0.5);
    }
    CHECK(s.output_status()==AOStatus::Pcm);CHECK(o.track==ts.front().id && o.ao=="null" && !o.encoded && o.rate>0);
    CHECK(pace(c,ep,c.seconds,1./24)==Decision::Present);CHECK(pace(c,ep,c.seconds+1,1./24)==Decision::Hold);CHECK(pace(c,ep,c.seconds-1,1./24)==Decision::Drop);CHECK(pace(c,ep+1,c.seconds,1./24)==Decision::Hold);
    CHECK(s.pause(true));CHECK(!s.clock().valid);CHECK(s.epoch()!=ep);CHECK(s.select_track(ts[1].id));CHECK(s.pause(false));
    CHECK(until([&]{return s.clock().valid && s.output().track==ts[1].id;},10000));
    double target=first+3;CHECK(s.seek_raw(target));CHECK(!s.clock().valid);
    CHECK(until([&]{c=s.clock();return c.valid && c.seconds>=target-0.12 && c.seconds<target+2;},10000));
    std::cout<<"seek_target="<<target<<" observed="<<c.seconds<<" aid="<<s.output().track<<"\n";
    CHECK(s.pause(true)); CHECK(!s.paused_clock().valid); CHECK(s.seek_raw(first+7.0));
    Clock stopped;bool paused_ack=until([&]{stopped=s.paused_clock();return stopped.valid;},2000);
    std::cout<<"paused seek target="<<first+7<<" observed="<<(paused_ack?stopped.seconds:-1)<<" receipt="<<paused_ack<<" (clock remains paused)\n";
    CHECK(!s.clock().valid);CHECK(s.phase()==Phase::Paused);
    CHECK(s.pause(false)); CHECK(until([&]{c=s.clock();return c.valid && c.seconds>=first+6.87 && c.seconds<first+9;},5000));
    auto before_stop=s.epoch();CHECK(s.request_stop_async()&&s.phase()==Phase::Stopping&&s.epoch()!=before_stop);
    CHECK(s.request_stop_async());CHECK(!s.clock().valid);
    CHECK(until([&]{return s.poll()==Phase::Stopped;},3000));CHECK(!s.last_audio_before_eof().valid);
    s.close();CHECK(!s.clock().valid && s.phase()==Phase::Closed);
    CHECK(s.open(argv[1],Sink::Null,FormatPolicy::RequireEncoded));CHECK(until([&]{s.poll();return s.loaded();},10000));
    CHECK(s.select_track(ts.front().id));CHECK(s.pause(false));
    CHECK(until([&]{c=s.clock();return c.valid;},10000));o=s.output();std::cout<<"encoded-null ao="<<o.ao<<" format="<<o.format<<" Hz="<<o.rate<<" decoder="<<o.decoder_format<<"/"<<o.decoder_rate<<" track="<<o.track<<"\n";
    CHECK(o.ao=="null" && o.track==ts.front().id);if(ts.front().codec=="truehd"){CHECK(o.encoded && o.format=="spdif-truehd");CHECK(o.encoded_unchanged);CHECK(s.output_status()==AOStatus::Encoded);}s.close();
    CHECK(s.open(argv[2],Sink::Null));CHECK(until([&]{s.poll();return s.loaded();},5000));CHECK(s.pause(false));
    CHECK(until([&]{c=s.clock();return c.valid;},5000));auto wav_epoch=c.epoch;
    CHECK(until([&]{s.clock();return s.phase()==Phase::Eof;},10000));
    CHECK(!s.clock().valid);auto ended=s.last_audio_before_eof();CHECK(ended.valid && ended.epoch==wav_epoch && ended.seconds>=c.seconds);
    s.close();CHECK(!s.last_audio_before_eof().valid);
    CHECK(s.open(argv[2],Sink::Null,FormatPolicy::PreferEncoded));
    CHECK(until([&]{s.poll();return s.loaded();},5000)); CHECK(s.pause(false));
    CHECK(until([&]{return s.clock().valid && s.output_status()==AOStatus::FallbackPcm;},3000));s.close();
    CHECK(s.open(argv[2],Sink::Null,FormatPolicy::RequireEncoded));
    bool pcm=false;
    CHECK(until([&]{auto ph=s.poll();auto o=s.output();pcm|=!o.format.empty() && !o.encoded;
      if(s.loaded() && ph==Phase::Paused)s.pause(false);
      return ph==Phase::Failed || ph==Phase::Eof;},5000));
    CHECK(!pcm && !s.clock().valid);s.close();
    std::cout<<"PASS "<<step<<" checks, physical HDMI/audio not opened\n";return 0;
}
