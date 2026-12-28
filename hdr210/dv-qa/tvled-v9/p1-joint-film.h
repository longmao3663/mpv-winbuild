// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
// One playback session across all PlayItems. Byte-exact BGRA8 carrier texture,
// same-device synchronous publish only. No display setters, app capture,
// automatic re-entry or application audio duplication.
#include "p1-title.h"
#include "windows-tvled-p1-video-session.h"
#ifdef YU_P1_CB1_MASTER
#include "p1-master-gpu.h"
using FilmGpu=P1MasterGpu;
#else
#include "windows-tvled-p1-video-gpu.hpp"
using FilmGpu=P1VideoGpu;
#endif
#include "p1-audio-session.h"
#include "p1-control-session.h"
#include <atomic>
#include <memory>
#include <cstdio>
namespace p1trial {class OpticalOwner;}
namespace p1film {
namespace ctrl=tvled_p1; namespace au=tvled_p1_audio;
enum class Target { offscreen, physical };
struct Host {
    virtual Target target() const noexcept=0;
    // Generation is checked again immediately before each publish. Guard and
    // lifecycle are external; losing the sink is terminal, not an arbitration retry.
    virtual bool admitted() const noexcept=0;
    virtual bool cancelled() const noexcept=0; // thread-safe, no UI/mpv work
    virtual void pump(ctrl::Session&) =0; // nonblocking owner-thread IPC
    virtual bool prepare_first(ID3D11Texture2D*,unsigned,int64_t){return target()==Target::offscreen;}
    virtual bool publish(ID3D11Texture2D*,unsigned epoch,int64_t relative_us) =0;
    virtual void receipt(std::string) =0;
    virtual void post_restore(ctrl::End) noexcept=0; // request, not a "restored" receipt
    virtual ~Host()=default;
};
struct Totals { uint64_t pairs{},sent{},gpu_bl{},gpu_el{};unsigned epochs{},restores{},tail_frames{};int64_t peak_error_us{}; };
// Only OpticalOwner can bind the signed application physical session.
// The public run() entry remains offscreen-only.
class Film final : private ctrl::Effects {
    Host& host;ID3D11Device* device;au::Session& audio;ctrl::Session control;
    std::unique_ptr<FilmGpu> gpu;Totals stats{};
    ctrl::End end_reason=ctrl::End::backend;int signal=P1_CONTINUE;unsigned epoch=0;int64_t target_us=0;uint64_t audio_generation=0;
    bool output_ready=false,fresh=true,from_pause=false,resume_wanted=false,used=false;
    int64_t last_audio_us=-1;std::chrono::steady_clock::time_point last_audio_wall{};
    std::string fault;
    const Title* title;
    bd::Target segment{};
    bool at_out=false,seam=false;
    int64_t last_title_us=-1;
    // Raw timestamps restart across M2TS files. Only the decoder sees raw
    // file offsets. Both CB1 and mpv audio follow a single title clock.
    int mapped(unsigned e,AVFrame* b,AVFrame* el,int64_t raw,int64_t rel){
        if(!title)return one(e,b,el,raw,rel);
        if(e!=epoch||e!=control.epoch())return reject("stale PlayItem");
        const auto& c=title->timeline.clips()[segment.item];
        const auto t=bd::from_us(raw);
        if(t>=c.out90){at_out=true;return P1_REQUEST_STOP;}
        if(t<segment.raw90)return P1_CONTINUE;
        auto us=bd::to_us(c.start90+t-c.in90);
        if(us<=last_title_us)return reject("non-monotonic title clock");
        if(seam){
#ifdef YU_P1_CB1_MASTER
            if(!gpu->refresh())return reject("CB1 PlayItem reset");
#endif
        }
        const int rc=one(e,b,el,us,us);
        if(rc!=P1_CONTINUE)return rc;
        last_title_us=us;
        return P1_CONTINUE;
    }
    p1_video_status decode(const std::string& path,p1_video_receipt& v){
        last_title_us=-1;seam=false;
        if(!title){
            p1_video_request r{path.c_str(),device,target_us,epoch,10000,this,poll,pair};
            return p1_video_run(&r,&v);
        }
        if(title->items.size()!=title->timeline.clips().size()||title->items.front().path!=path)return P1_REJECT;
        auto pos=bd::from_us(target_us);
        while(pos<title->timeline.duration90()){
            segment=title->timeline.locate(pos);
            const auto& item=title->items.at(segment.item);
            const auto& clip=title->timeline.clips().at(segment.item);
            at_out=false;
            const auto before=last_title_us;
            p1_video_request r{item.path.c_str(),device,segment.video_relative_us(item.origin_us),epoch,10000,this,poll,pair};
            auto status=p1_video_run(&r,&v);
            if(status!=P1_EOF&&!(status==P1_STOP&&at_out))return status;
            pos=clip.start90+clip.out90-clip.in90;
            if(last_title_us==before||bd::to_us(pos)-last_title_us>42000){
                reject("incomplete PlayItem");return P1_REJECT;
            }
            if(pos<title->timeline.duration90()){
                if(!tick())return signal==P1_REQUEST_SEEK?P1_SEEK:P1_STOP;
                if(!audio.pause(true))return P1_REJECT;
                seam=true;
            }
        }
        return P1_EOF;
    }
    int reject(const char* why){fault=why;return P1_SINK_ERROR;}
    bool pause(bool on)noexcept override {
        if(!audio.pause(on))return false;
        audio_generation=audio.epoch();
        if(!on&&control.state()==ctrl::State::seeking)resume_wanted=true;
        return true;
    }
    bool prime_seek_resume(uint32_t e)noexcept override {
        if(e!=control.epoch()||!from_pause)return false;
        resume_wanted=true;if(fresh||signal==P1_REQUEST_SEEK)return true;
        if(!audio.pause(false))return false;audio_generation=audio.epoch();return true;
    }
    bool seek(uint32_t,int64_t rel,bool paused)noexcept override{
        if(!audio.pause(true))return false;
        target_us=rel;from_pause=paused;resume_wanted=false;signal=P1_REQUEST_SEEK;return true;
    }
    void request_restore(ctrl::End why)noexcept override{
        end_reason=why;signal=P1_REQUEST_STOP;++stats.restores;host.post_restore(why);
    }
    bool tick(){
        if(host.cancelled()||!host.admitted()){control.end(ctrl::End::focus_loss);return false;}
        host.pump(control);return signal==P1_CONTINUE;
    }
    int one(unsigned e,AVFrame*b,AVFrame*el,int64_t abs,int64_t rel) {
        if(!tick())return signal;
        if(e!=epoch||e!=control.epoch())return reject("stale frame");
        auto texture=gpu->render(e,b,el,abs,[&]{return !host.cancelled()&&host.admitted();});
        if(!texture)return reject("carrier render");
        ++stats.pairs;
        if(!output_ready){if(!host.prepare_first(texture,e,rel)||!host.admitted()||host.cancelled())return reject("first frame/independent output not ready");output_ready=true;}
        if(seam){
            if(control.state()==ctrl::State::playing&&!audio.pause(false))return reject("resume PlayItem");
            audio_generation=audio.epoch();last_audio_us=-1;seam=false;
        }
        if(fresh){
            if((target_us||epoch>1)&&!audio.seek_raw(abs/1e6))return reject("audio seek");
            if((!from_pause||resume_wanted)&&!audio.pause(false))return reject("audio start");
            audio_generation=audio.epoch();fresh=false;
        }
        auto until=GetTickCount64()+5000;
        for(;;){
            if(!tick())return signal;
            auto state=control.state();
            if(state==ctrl::State::paused){until=GetTickCount64()+5000;Sleep(3);continue;}
            if(state==ctrl::State::seeking&&from_pause&&!resume_wanted){
                control.seek_ready(epoch,rel,true,false); if(resume_wanted)continue;
                auto ck=audio.paused_clock();
                if(ck.valid&&ck.epoch==audio_generation)
                    control.seek_ready(epoch,rel,true,std::llabs(abs-int64_t(std::llround(ck.seconds*1e6)))<=125000);
                // A paused audio decoder needn't produce a PCM timestamp. Keep
                // old frames blocked, process STOP/RESUME, do not start sound just to ACK.
                until=GetTickCount64()+5000;Sleep(3);continue;
            }
            auto ck=audio.clock();const auto ended=audio.last_audio_before_eof();bool tail=false;
            if(ck.valid&&ck.epoch==audio_generation){
                last_audio_us=int64_t(std::llround(ck.seconds*1e6));last_audio_wall=std::chrono::steady_clock::now();
            }else if(audio.phase()==au::Phase::Eof&&ended.valid&&ended.epoch==audio_generation&&control.state()==ctrl::State::playing&&
                     last_audio_us>=0&&abs>=last_audio_us-125000&&abs-last_audio_us<=2000000){
                // Verified source audio ends before video. Pace only the short tail from the
                // last observed clock on this epoch; do not report synthetic values as audio.
                auto dt=std::chrono::duration_cast<std::chrono::microseconds>(
                    std::chrono::steady_clock::now()-last_audio_wall).count();
                if(dt<0||dt>2500000)return reject("audio-ended tail timeout");
                control.track_drained(epoch,ctrl::Track::audio);
                ck={true,audio_generation,(last_audio_us+dt)/1e6};tail=true;
            }
            if(ck.valid&&ck.epoch==audio_generation){
                int64_t delta=abs-int64_t(std::llround(ck.seconds*1e6));
                if(delta<=21000){
                    // Temporary diagnostic tolerance for continuous-film lateness only.
                    // This does not re-synchronize or drop late frames. Preserve all
                    // existing Seek/EOF thresholds and independent TV-led authority.
                    constexpr auto exceeds_diagnostic_limit=[](int64_t d){return d< -3000000;};
                    static_assert(!exceeds_diagnostic_limit(-125001)&&!exceeds_diagnostic_limit(-3000000)&&
                                  exceeds_diagnostic_limit(-3000001));
                    if(exceeds_diagnostic_limit(delta)){
                        fault="video missed audio deadline delta_us="+std::to_string(delta)+" limit_us=3000000";
                        return P1_SINK_ERROR;
                    }
                    if(state==ctrl::State::seeking)control.seek_ready(epoch,rel,true,true);
                    if(!control.may_present(epoch)||!host.admitted()||host.cancelled())return reject("owner revoked");
                    if(!host.publish(texture,epoch,rel))return reject("sink rejected texture");
#ifdef YU_P1_CB1_MASTER
                    if(!gpu->commit(epoch,abs))return reject("CB1 Master metadata commit");
#endif
                    if(tail)++stats.tail_frames;else stats.peak_error_us=(std::max)(stats.peak_error_us,std::llabs(delta));++stats.sent;
                    return P1_CONTINUE;
                }
            }
            if(GetTickCount64()>=until||(!tail&&audio.phase()==au::Phase::Eof)||audio.phase()==au::Phase::Stopped||audio.phase()==au::Phase::Failed)
                return reject("no matching audio clock");
            Sleep(2);
        }
    }
    static int poll(void*p){
        auto& f=*static_cast<Film*>(p);
        // FFmpeg may ask from demux internals; this callback is intentionally
        // independent of control state/IPC and does not invoke a GUI or libmpv.
        return f.host.cancelled()?P1_REQUEST_STOP:P1_CONTINUE;
    }
    static int pair(void*p,unsigned e,AVFrame*b,AVFrame*el,int64_t abs,int64_t rel)noexcept{
        try{return static_cast<Film*>(p)->mapped(e,b,el,abs,rel);}catch(...){return P1_SINK_ERROR;}
    }
public:
    // audio must already have opened same clip, selected the desired actual track
    // and be paused before entering. Caller owns final audio teardown; no duplicate AO.
    Film(Host& h,ID3D11Device* d,au::Session& a,int64_t duration,const Title* playlist=nullptr):host(h),device(d),audio(a),
        control(*this,[&h](std::string s){h.receipt(std::move(s));},duration),title(playlist){}
    const Totals& totals()const noexcept{return stats;}
    ctrl::End ended_by()const noexcept{return end_reason;}
    const std::string& error()const noexcept{return fault;}
    bool run(const std::string& path,int64_t initial_us=0) {
        return run_bound(path,initial_us,Target::offscreen);
    }
private:
    // Only the original, nonce-scoped native trial owner may dispatch to a
    // physical target; the public offscreen API cannot be reinterpreted.
    friend class p1trial::OpticalOwner;
    bool run_bound(const std::string& path,int64_t initial_us,Target actual) {
        if(used||initial_us<0||host.target()!=actual||!device||
           !host.admitted()||host.cancelled()||!audio.loaded()||audio.phase()!=au::Phase::Paused)return false;
        used=true;target_us=initial_us;
        if(!control.attach(true,true))return false;
        bool result=false;
        try{
            for(;;){
                epoch=control.epoch();signal=P1_CONTINUE;fresh=true;last_audio_us=-1;gpu=std::make_unique<FilmGpu>();
                if(!gpu->open(device,epoch)){fault="GPU init";break;}++stats.epochs;
                p1_video_receipt v{};
                auto status=decode(path,v);stats.gpu_bl+=gpu->copies[0]+gpu->direct[0];
                stats.gpu_el+=gpu->copies[1]+gpu->direct[1];gpu.reset();
                if(status==P1_SEEK&&control.state()==ctrl::State::seeking)continue;
                if(status==P1_STOP){result=control.state()==ctrl::State::restoring;break;}
                if(status!=P1_EOF){if(fault.empty())fault="video rejection line "+std::to_string(v.line);break;}
                control.track_drained(epoch,ctrl::Track::video);
                // Don't truncate the longer audio track (the optical sample has an audio tail).
                // No unbounded wait for a dead AO; pause resets this watchdog while controls remain live.
                auto budget=GetTickCount64()+10000;
                while(tick()){
                    auto a=audio.poll();
                    if(a==au::Phase::Eof){control.track_drained(epoch,ctrl::Track::audio);result=true;break;}
                    if(a==au::Phase::Failed||a==au::Phase::Stopped){fault="unexpected audio termination";break;}
                    if(control.state()==ctrl::State::paused)budget=GetTickCount64()+10000;
                    if(GetTickCount64()>budget){fault="audio tail stalled";break;}
                    Sleep(3);
                }
                if(signal==P1_REQUEST_SEEK&&control.state()==ctrl::State::seeking)continue;
                if(control.state()==ctrl::State::restoring&&fault.empty())result=true;
                break;
            }
        }catch(...){fault="uncaught pipeline failure";}
        if(control.state()!=ctrl::State::restoring)control.end(ctrl::End::backend);
        const bool orderly=end_reason==ctrl::End::user||end_reason==ctrl::End::fullscreen_exit||end_reason==ctrl::End::eof;
        return result&&orderly&&fault.empty()&&stats.restores==1;
    }
};
} // namespace p1film
