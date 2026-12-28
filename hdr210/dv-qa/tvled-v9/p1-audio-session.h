// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <mpv/client.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <limits>
#include <string>
#include <vector>

// Single owner thread. Never call libmpv under a graphics/HDMI lock.
// Standalone movie owner has no audio core: use one bounded audio-only mpv client.
// Application must not play the same audio in its existing YU instance.
namespace tvled_p1_audio {
enum class Sink { Null, Wasapi };
enum class FormatPolicy { Pcm, PreferEncoded, RequireEncoded };
enum class AOStatus { Closed, Pending, Pcm, Encoded, FallbackPcm, Rejected, Failed, Ended, Stopped, Stopping };
enum class EndpointState { NotPhysical, Pending, Verified, Rejected };
inline std::string full_endpoint_id(std::string id) {
    const std::string prefix="{0.0.0.00000000}.";
    if(id.rfind("wasapi/",0)==0)id.erase(0,7);
    if(id.rfind(prefix,0)==0)id.erase(0,prefix.size());
    // mpv list exposes the GUID suffix for Windows render endpoints.
    if(id.size()!=38 || id.front()!='{' || id.back()!='}')return {};
    for(size_t i=1;i<37;++i){
        if(i==9||i==14||i==19||i==24){if(id[i]!='-')return {};}
        else if(!((id[i]>='0'&&id[i]<='9')||(id[i]>='a'&&id[i]<='f')||(id[i]>='A'&&id[i]<='F')))return {};
    }
    return prefix+id; // Windows ID is opaque: preserve the exact spelling.
}
class EndpointLock {
    std::string expected_;
    EndpointState state_=EndpointState::NotPhysical;
public:
    bool configure(Sink sink,const std::string& device){
        expected_.clear();state_=EndpointState::NotPhysical;
        if(sink==Sink::Null){if(device.empty())return true;state_=EndpointState::Rejected;return false;}
        expected_=device.rfind("wasapi/",0)==0?full_endpoint_id(device):std::string{};
        state_=expected_.empty()?EndpointState::Rejected:EndpointState::Pending;
        return !expected_.empty();
    }
    const std::string& expected()const{return expected_;}
    EndpointState state()const{return state_;}
    // Only the engine's actual endpoint receipt is accepted. Never infer from
    // the current default endpoint, audio-device option or renderer name.
    EndpointState observe(const std::string& configured,const std::string& ao,const std::string& actual){
        if(state_==EndpointState::Rejected || state_==EndpointState::NotPhysical)return state_;
        bool had=state_==EndpointState::Verified;
        bool config_ok=configured.rfind("wasapi/",0)==0 && full_endpoint_id(configured)==expected_;
        if(!config_ok || (!ao.empty() && ao!="wasapi") ||
           (!actual.empty() && (actual!=expected_ || ao!="wasapi")) ||
           (had && (actual.empty() || ao.empty())))return state_=EndpointState::Rejected;
        if(actual==expected_ && ao=="wasapi")return state_=EndpointState::Verified;
        return state_=EndpointState::Pending;
    }
    void reject(){state_=EndpointState::Rejected;}
    void begin_explicit_reconfigure(){if(state_==EndpointState::Verified)state_=EndpointState::Pending;}
};
struct Track { int64_t id=-1, ff_index=-1, pid=-1; std::string codec, language, title; bool selected=false; };
struct Clock { bool valid=false; uint64_t epoch=0; double seconds=0; };
struct Output { std::string ao, format, channels, decoder_format, decoder_channels, configured_device, confirmed_device_id, expected_device_id; EndpointState endpoint_state=EndpointState::NotPhysical; bool endpoint_verified=false; int64_t rate=0, track=-1, decoder_rate=0; bool encoded=false, encoded_unchanged=false; };
enum class Phase { Closed, Loading, Preroll, Running, Paused, Eof, Failed, Stopped, Stopping };
inline Phase classify_end(int reason) {
    switch(reason) {
      case MPV_END_FILE_REASON_EOF:return Phase::Eof;
      case MPV_END_FILE_REASON_STOP:case MPV_END_FILE_REASON_QUIT:return Phase::Stopped;
      default:return Phase::Failed; // redirect is not EOF for this single opened media
    }
}
enum class Decision { Hold, Present, Drop };
inline Decision pace(const Clock& c, uint64_t expected, double video_pts, double frame_seconds) {
    if (!c.valid || c.epoch!=expected || !std::isfinite(video_pts) || !std::isfinite(frame_seconds) || frame_seconds<=0) return Decision::Hold;
    double delta=video_pts-c.seconds;
    return delta > frame_seconds*0.5 ? Decision::Hold : delta < -frame_seconds*2 ? Decision::Drop : Decision::Present;
}
class Session {
    mpv_handle* h=nullptr;
    EndpointLock endpoint;
    Sink requested_sink=Sink::Null; FormatPolicy policy=FormatPolicy::Pcm;
    Phase state=Phase::Closed;
    bool loaded_=false, paused=true, expect_seek=false, saw_seek=false, restarted=false;
    bool track_pending=false, explicit_seek=false;
    uint64_t generation=0, confirmed_seek=0;
    double requested_pts=std::numeric_limits<double>::quiet_NaN();
    int64_t expected_id=-1;
    Clock terminal_sample{};
    double last=std::numeric_limits<double>::quiet_NaN();
    std::string error_;
    static const mpv_node* key(const mpv_node& n,const char* k){
        if(n.format!=MPV_FORMAT_NODE_MAP || !n.u.list) return nullptr;
        for(int i=0;i<n.u.list->num;++i) if(std::string(n.u.list->keys[i])==k) return &n.u.list->values[i];
        return nullptr;
    }
    static std::string text(const mpv_node& n,const char* k){auto p=key(n,k);return p && p->format==MPV_FORMAT_STRING?p->u.string:"";}
    static int64_t num(const mpv_node& n,const char* k){auto p=key(n,k);return p && p->format==MPV_FORMAT_INT64?p->u.int64:-1;}
    std::string prop(const char* k) const {if(!h)return {};char* p=mpv_get_property_string(h,k);std::string v=p?p:"";mpv_free(p);return v;}
    int64_t integer(const char* k) const { int64_t v=-1;return h && mpv_get_property(h,k,MPV_FORMAT_INT64,&v)>=0?v:-1; }
    bool is_active() const {return h && loaded_ && state!=Phase::Eof && state!=Phase::Failed && state!=Phase::Stopped && state!=Phase::Stopping;}
    void invalidate(){confirmed_seek=0;explicit_seek=false;++generation;last=std::numeric_limits<double>::quiet_NaN();}
    void reject_endpoint() {
        endpoint.reject();invalidate();loaded_=false;paused=true;state=Phase::Failed;
        error_="WASAPI exact endpoint lost or changed";
        if(h){int on=1;mpv_set_property_async(h,0,"pause",MPV_FORMAT_FLAG,&on);
            const char* stop[]={"stop",nullptr};mpv_command_async(h,0,stop);}
    }
    void check_endpoint() {
        if(!h || !loaded_ || requested_sink!=Sink::Wasapi)return;
        if(endpoint.observe(prop("audio-device"),prop("current-ao"),prop("current-audio-device-id"))==EndpointState::Rejected)
            reject_endpoint();
    }
    bool result(int rc,const char* what){if(rc>=0)return true;error_=std::string(what)+": "+mpv_error_string(rc);return false;}
    bool init_fail(){auto msg=error_;close();if(requested_sink==Sink::Wasapi)endpoint.reject();error_=msg;state=Phase::Failed;return false;}
public:
    Session()=default;Session(const Session&)=delete;Session& operator=(const Session&)=delete;
    ~Session(){close();}
    bool open(const std::string& utf8_path,Sink sink,bool prefer_passthrough=false){
        return open(utf8_path,sink,prefer_passthrough?FormatPolicy::PreferEncoded:FormatPolicy::Pcm);
    }
    bool open(const std::string& utf8_path,Sink sink,FormatPolicy requested,const std::string& named_device={}){
        close();requested_sink=sink;policy=requested;
        bool prefer_passthrough=requested!=FormatPolicy::Pcm;
        error_.clear();
        if(!endpoint.configure(sink,named_device)){error_="explicit WASAPI render endpoint GUID required; Null disallows devices";state=Phase::Failed;return false;}
        h=mpv_create();if(!h){error_="mpv_create";state=Phase::Failed;return false;}
        // Null is an explicit sink, never an ambient device selected from user config.
        const char* opts[][2]={{"config","no"},{"load-scripts","no"},{"load-stats-overlay","no"},{"osc","no"},{"input-default-bindings","no"},{"input-terminal","no"},{"terminal","no"},
          {"audio-display","no"},{"vid","no"},{"sid","no"},{"vo","null"},{"sub-auto","no"},{"audio-file-auto","no"},
          {"rebase-start-time","no"},{"pause","yes"},{"keep-open","no"},{"idle","yes"},
          {"cache","no"},{"demuxer-max-bytes","8MiB"},{"demuxer-max-back-bytes","1MiB"},{"demuxer-readahead-secs","1"},
          {"ao",sink==Sink::Null?"null":"wasapi"},{"audio-exclusive",(sink==Sink::Wasapi && prefer_passthrough)?"yes":"no"},
          {"audio-fallback-to-null","no"},{"ad",requested==FormatPolicy::RequireEncoded?"-":""},{"speed","1.0"},{"af",""},{"audio-samplerate","0"},
          {"audio-spdif",prefer_passthrough?"ac3,eac3,dts,dts-hd,truehd":""}};
        for(auto& opt:opts) if(!result(mpv_set_option_string(h,opt[0],opt[1]),opt[0]))return init_fail();
        if(sink==Sink::Wasapi){
            // Older SDKs lack the strict option: refuse before initializing
            // anything that could send audio to an unintended endpoint.
            std::string name="wasapi/"+endpoint.expected();
            if(!result(mpv_set_option_string(h,"wasapi-exact-device","yes"),"engine exact-endpoint extension") ||
               !result(mpv_set_option_string(h,"audio-device",name.c_str()),"audio-device"))return init_fail();
        }
        if(!result(mpv_initialize(h),"mpv_initialize"))return init_fail();
        if(sink==Sink::Wasapi){
            mpv_node property{};int r=mpv_get_property(h,"current-audio-device-id",MPV_FORMAT_NODE,&property);
            if(r>=0)mpv_free_node_contents(&property);
            if(r!=MPV_ERROR_PROPERTY_UNAVAILABLE && r<0){error_="engine endpoint receipt unavailable";return init_fail();}
            if(!result(mpv_observe_property(h,0x504131,"current-audio-device-id",MPV_FORMAT_STRING),"observe endpoint"))return init_fail();
        }
        state=Phase::Loading;paused=true;const char* args[]={"loadfile",utf8_path.c_str(),"replace",nullptr};
        if(!result(mpv_command(h,args),"loadfile"))return init_fail();
        return true;
    }
    bool request_stop_async(){
        if(!h)return true;
        if(state==Phase::Stopping||state==Phase::Stopped)return true;
        invalidate();paused=true;state=Phase::Stopping;loaded_=false;
        const char* a[]={"stop",nullptr};
        if(!result(mpv_command_async(h,0,a),"request stop")){state=Phase::Failed;return false;}
        return true; // only enqueued; no claim device released or natural EOF
    }
    void close(){if(h)mpv_terminate_destroy(h);h=nullptr;terminal_sample={};loaded_=false;paused=true;expect_seek=saw_seek=restarted=false;expected_id=-1;track_pending=false;state=Phase::Closed;invalidate();}
    Phase poll(){
        if(!h || state==Phase::Failed)return state;
        // Bound time per iteration; no media packet queue or retained AVFrame here.
        for(unsigned i=0;i<64;++i){auto e=mpv_wait_event(h,0);if(e->event_id==MPV_EVENT_NONE)break;
          switch(e->event_id){
            case MPV_EVENT_FILE_LOADED:loaded_=true;state=Phase::Preroll;break;
            case MPV_EVENT_PROPERTY_CHANGE:
              if(requested_sink==Sink::Wasapi && e->reply_userdata==0x504131){
                auto p=static_cast<mpv_event_property*>(e->data);
                if(endpoint.state()==EndpointState::Verified &&
                   (!p || p->format!=MPV_FORMAT_STRING || !p->data ||
                   !*static_cast<char**>(p->data) || endpoint.expected()!=*static_cast<char**>(p->data))){
                    reject_endpoint();return state;
                }
              }break;
            case MPV_EVENT_AUDIO_RECONFIG:
              if(track_pending && integer("current-tracks/audio/id")==expected_id && integer("audio-out-params/samplerate")>0)track_pending=false;
              break;
            case MPV_EVENT_SEEK:
              if(!expect_seek)invalidate();
              saw_seek=true;expect_seek=true;restarted=false;break;
            case MPV_EVENT_PLAYBACK_RESTART:
              if(!expect_seek || saw_seek){if(explicit_seek && expect_seek && saw_seek)confirmed_seek=generation;explicit_seek=false;expect_seek=false;saw_seek=false;restarted=true;}break;
            case MPV_EVENT_END_FILE:{
              auto d=static_cast<mpv_event_end_file*>(e->data);state=classify_end(d?int(d->reason):-1);
              terminal_sample=(state==Phase::Eof && std::isfinite(last)) ? Clock{true,generation,last}:Clock{};
              invalidate();loaded_=false;
              if(state==Phase::Failed){
                if(d && d->reason==MPV_END_FILE_REASON_ERROR && d->error<0)result(d->error,"end-file");
                else error_="audio file redirected or ended with unknown/error reason";
              } break;}
            case MPV_EVENT_QUEUE_OVERFLOW:case MPV_EVENT_SHUTDOWN:
              invalidate();loaded_=false;state=Phase::Failed;error_="audio client shutdown or event loss";return state;
            default:break;
          }
        }
        check_endpoint();
        if(is_active())state=paused?Phase::Paused:(expect_seek || !restarted || track_pending)?Phase::Preroll:Phase::Running;
        return state;
    }
    Clock last_audio_before_eof()const{return state==Phase::Eof?terminal_sample:Clock{};}
    bool loaded()const{return loaded_;}
    Phase phase()const{return state;}
    const std::string& error()const{return error_;}
    uint64_t epoch()const{return generation;}
    std::vector<Track> tracks() const {
        std::vector<Track> ret;mpv_node n{};if(!is_active() || mpv_get_property(h,"track-list",MPV_FORMAT_NODE,&n)<0)return ret;
        if(n.format==MPV_FORMAT_NODE_ARRAY && n.u.list){
          for(int i=0;i<n.u.list->num && ret.size()<256;++i){auto& item=n.u.list->values[i];
            if(text(item,"type")!="audio")continue;
            auto sel=key(item,"selected");ret.push_back({num(item,"id"),num(item,"ff-index"),num(item,"src-id"),text(item,"codec"),text(item,"lang"),text(item,"title"),sel && sel->format==MPV_FORMAT_FLAG && sel->u.flag!=0});
          }
        }
        mpv_free_node_contents(&n);return ret;
    }
    bool select_track(int64_t id){
        poll();if(!is_active())return false;
        auto ts=tracks();auto it=std::find_if(ts.begin(),ts.end(),[&](const auto& t){return t.id==id;});
        if(it==ts.end()){error_="audio track id unavailable";return false;}
        if(it->selected){expected_id=id;return true;}
        if(requested_sink==Sink::Wasapi){
            if(!paused){error_="pause before changing the physical audio track";return false;}
            endpoint.begin_explicit_reconfigure();
        }
        if(!result(mpv_set_property(h,"aid",MPV_FORMAT_INT64,&id),"aid"))return false;
        expected_id=id;track_pending=true;invalidate();return true;
    }
    bool pause(bool on){
        poll();if(!is_active())return false;if(on==paused)return true;
        if(!on && requested_sink==Sink::Wasapi){
            auto ready=output_status();
            if(ready!=AOStatus::Pcm && ready!=AOStatus::Encoded && ready!=AOStatus::FallbackPcm){
                error_="physical audio endpoint/format not yet verified";return false;
            }
        }
        int f=on;if(!result(mpv_set_property(h,"pause",MPV_FORMAT_FLAG,&f),"pause"))return false;
        paused=on;invalidate();state=on?Phase::Paused:Phase::Preroll;return true;
    }
    // Absolute raw source PTS, NOT elapsed seconds since movie start. Single in-flight seek.
    bool seek_raw(double seconds){
        poll();if(!is_active()||expect_seek||!std::isfinite(seconds)||seconds<0)return false;
        std::string s=std::to_string(seconds);const char* a[]={"seek",s.c_str(),"absolute+exact",nullptr};
        if(!result(mpv_command(h,a),"seek"))return false;
        invalidate();requested_pts=seconds;explicit_seek=true;expect_seek=true;saw_seek=restarted=false;state=Phase::Preroll;return true;
    }
    Output output()const{
        Output o;o.endpoint_state=endpoint.state();o.expected_device_id=endpoint.expected();if(!is_active())return o;
        if(requested_sink==Sink::Wasapi){
            o.confirmed_device_id=prop("current-audio-device-id");
            o.endpoint_verified=endpoint.state()==EndpointState::Verified &&
                o.confirmed_device_id==endpoint.expected();
        }
        o.configured_device=prop("audio-device");o.track=integer("current-tracks/audio/id");o.ao=prop("current-ao");o.format=prop("audio-out-params/format");o.channels=prop("audio-out-params/channels");
        o.rate=integer("audio-out-params/samplerate");o.encoded=o.format.rfind("spdif-",0)==0;
        o.decoder_format=prop("audio-params/format");o.decoder_rate=integer("audio-params/samplerate");
        o.decoder_channels=prop("audio-params/channels");
        o.encoded_unchanged=o.encoded && o.format==o.decoder_format && o.rate>0 && o.rate==o.decoder_rate && !o.channels.empty() && o.channels==o.decoder_channels;return o;
    }
    // Verified AO negotiation, not AVR lock nor physical HDMI audio.
    AOStatus output_status() const{
        if(state==Phase::Failed)return AOStatus::Failed;
        if(state==Phase::Closed)return AOStatus::Closed;
        if(state==Phase::Eof)return AOStatus::Ended;
        if(state==Phase::Stopped)return AOStatus::Stopped;
        if(state==Phase::Stopping)return AOStatus::Stopping;
        auto o=output();
        if(!loaded_ || track_pending || o.track<0 || (expected_id>=0 && expected_id!=o.track) ||
           o.ao.empty() || o.format.empty() || o.rate<=0)return AOStatus::Pending;
        if(o.ao!=(requested_sink==Sink::Null?"null":"wasapi"))return AOStatus::Rejected;
        if(requested_sink==Sink::Wasapi && !o.endpoint_verified)
            return endpoint.state()==EndpointState::Rejected?AOStatus::Rejected:AOStatus::Pending;
        if(o.encoded)return o.encoded_unchanged?AOStatus::Encoded:AOStatus::Rejected;
        if(policy==FormatPolicy::RequireEncoded)return AOStatus::Rejected;
        return policy==FormatPolicy::Pcm?AOStatus::Pcm:AOStatus::FallbackPcm;
    }
    // Evidence-only receipt for paused seeks, never a running presentation clock.
    // A matching command target or time-pos alone does not constitute decoded audio.
    Clock paused_clock(){
        poll();Clock c{false,generation,0};if(requested_sink==Sink::Wasapi && endpoint.state()!=EndpointState::Verified)return c;
        if(state!=Phase::Paused || confirmed_seek!=generation ||
          expect_seek || track_pending || !std::isfinite(requested_pts))return c;
        int seeking=1;double raw=0;
        if((expected_id>=0 && integer("current-tracks/audio/id")!=expected_id) ||
           mpv_get_property(h,"seeking",MPV_FORMAT_FLAG,&seeking)<0 || seeking ||
           mpv_get_property(h,"audio-pts",MPV_FORMAT_DOUBLE,&raw)<0 || !std::isfinite(raw) ||
           std::abs(raw-requested_pts)>0.125)return c;
        return Clock{true,generation,raw};
    }
    Clock clock(){
        poll();Clock c{false,generation,0};
        if(requested_sink==Sink::Wasapi){
            auto status=output_status();
            if(status!=AOStatus::Pcm && status!=AOStatus::Encoded && status!=AOStatus::FallbackPcm)return c;
        }
        if(state!=Phase::Running || (expected_id>=0 && integer("current-tracks/audio/id")!=expected_id))return c;
        double s;int seeking=1,idle=1;
        if(mpv_get_property(h,"core-idle",MPV_FORMAT_FLAG,&idle)<0 || idle || mpv_get_property(h,"seeking",MPV_FORMAT_FLAG,&seeking)<0 || seeking ||
           mpv_get_property(h,"audio-pts",MPV_FORMAT_DOUBLE,&s)<0 || !std::isfinite(s))return c;
        if(std::isfinite(last) && s+0.001<last){invalidate();c.epoch=generation;return c;} // timeline discontinuity
        last=std::isfinite(last)?std::max(last,s):s;c.valid=true;c.seconds=last;return c;
    }
};
} // namespace tvled_p1_audio
