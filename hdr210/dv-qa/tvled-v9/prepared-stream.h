// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "prepared-clip.h"
#include <atomic>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>

namespace v9movie {
// First-stage optical P7/software decoder only. FFmpeg runs on a worker with
// CPU AVFrames; all GPU upload, FEL/RPU render and presentation remains on the
// original owner thread and one D3D11 device. No shared immediate-context use.
// Keep the original 24-picture preparation plus four queued CPU pairs.
// The frozen decoder's 14s I/O limit and outer owner deadline both remain.
class PreparedStream {
    struct Pair {
        AVFrame* bl{};AVFrame* el{};AVRational tb{};int profile{},compat{};
        Pair()=default;
        Pair(Pair&& p)noexcept:bl(std::exchange(p.bl,nullptr)),el(std::exchange(p.el,nullptr)),
            tb(p.tb),profile(p.profile),compat(p.compat){}
        Pair(const Pair&)=delete;
        ~Pair(){av_frame_free(&bl);av_frame_free(&el);}
    };
    struct Frame {Texture texture;int64_t pts;};
    static constexpr unsigned queue_max=4;
    std::deque<Pair> queue;
    std::mutex mu;
    std::condition_variable cv;
    std::atomic<bool> stop{false};
    bool done=false,decode_ok=false,attempted=false,prepared=false,consumed=false;
    unsigned highwater=0,produced=0;
    std::thread worker;
    std::vector<Frame> prefix;
    std::unique_ptr<Renderer> renderer;
    std::function<bool()> gate;
    ComPtr<ID3D11Device> device;
    unsigned frame_count=0;uint64_t decode_deadline=0;
    // Do not join while a physical display is still owned.
    void cancel()noexcept{stop.store(true,std::memory_order_release);cv.notify_all();}
    static int worker_alive(void* self){
        auto& s=*static_cast<PreparedStream*>(self);
        return !s.stop.load(std::memory_order_acquire)&&GetTickCount64()<s.decode_deadline;
    }
    static int push(void* ptr,AVFrame* bl,AVFrame* el,AVRational tb,int profile,int compat){
        auto& self=*static_cast<PreparedStream*>(ptr);
        try{
            std::unique_lock l(self.mu);
            while(self.queue.size()>=queue_max&&worker_alive(&self))
                self.cv.wait_for(l,std::chrono::milliseconds(5));
            if(!worker_alive(&self))return 0;
            Pair p;p.bl=av_frame_clone(bl);p.el=av_frame_clone(el);
            if(!p.bl||!p.el)return 0;
            p.tb=tb;p.profile=profile;p.compat=compat;
            self.queue.emplace_back(std::move(p));
            ++self.produced;
            self.highwater=std::max(self.highwater,static_cast<unsigned>(self.queue.size()));
            l.unlock();self.cv.notify_all();return 1;
        }catch(...){return 0;}
    }
    std::optional<Pair> next() {
        while(!stop.load()&&gate()){
            std::unique_lock l(mu);
            if(done&&!decode_ok)return std::nullopt;
            if(!queue.empty()){
                Pair frame(std::move(queue.front()));queue.pop_front();
                l.unlock();cv.notify_all();return std::optional<Pair>(std::move(frame));
            }
            if(done)return std::nullopt;
            cv.wait_for(l,std::chrono::milliseconds(3));
        }
        return std::nullopt;
    }
    bool render_next() {
        auto p=next();
        return p&&gate()&&renderer->frame(p->bl,p->el,p->tb,p->profile,p->compat);
    }
    bool producer_complete() {
        while(gate()&&!stop.load()){
            std::unique_lock l(mu);
            if(done)return decode_ok&&produced==frame_count&&queue.empty();
            cv.wait_for(l,std::chrono::milliseconds(3));
        }
        return false;
    }
public:
    static constexpr unsigned prefix_count=24;
    #ifdef YU_V9_STREAM15
    static constexpr unsigned motion_count=360;
    static constexpr unsigned decode_budget_ms=46000;
    static constexpr int64_t playback_budget_us=16000000;
#else
    static constexpr unsigned motion_count=191; // exact original 23.976 sample frameLimit
    static constexpr unsigned decode_budget_ms=14000;
    static constexpr int64_t playback_budget_us=8000000;
#endif
    struct Result {
        unsigned submitted=0,queued_peak=0,prepared_count=0;
        int64_t first=-1,last=-1,firstWall=-1,lastWall=-1;
        bool complete=false;
    };
    PreparedStream()=default;
    PreparedStream(const PreparedStream&)=delete;
    ~PreparedStream(){
        cancel();
        // Owner explicitly finishes original display restore BEFORE this
        // object goes out of scope. A blocked device/media I/O join cannot
        // postpone the Start/Reset cleanup path.
        if(worker.joinable())worker.join();
    }
    bool prepare(ID3D11Device* d,const char* source,const char* route,unsigned count,
                 std::function<bool()> admissible)noexcept {
        if(attempted||!d||!source||!route||strcmp(route,"software")||!admissible||count<prefix_count||count>motion_count)return false;
        attempted=true;
        try{
            gate=std::move(admissible);if(!gate())return false;
            device=d;frame_count=count;prefix.reserve(prefix_count);
            renderer=std::unique_ptr<Renderer>(new Renderer{nullptr,"software",1});
            renderer->host.gpu=d;renderer->host.context=&gate;
            renderer->host.admitted=[](void* p){return (*static_cast<std::function<bool()>*>(p))();};
            renderer->retain=[&](ID3D11Texture2D* t,int64_t pts){
                if(!gate()||prefix.size()>=prefix_count||!valid_target(d,t)||
                   (!prefix.empty()&&(pts<=prefix.back().pts||pts-prefix.back().pts>100000)))return false;
                prefix.push_back({Texture(t),pts});return true;
            };
            if(!renderer->init())return false;
            decode_deadline=GetTickCount64()+decode_budget_ms;
            worker=std::thread([this,path=std::string(source),count]{
                bool ok=false;
                try{
                    // No D3D11 device is passed to the software decode worker.
                    ok=v9_decode(path.c_str(),"software",nullptr,count,0,this,worker_alive,push)!=0;
                }catch(...){}
                {std::lock_guard l(mu);decode_ok=ok;done=true;}
                cv.notify_all();
            });
            for(unsigned i=0;i<prefix_count;i++)if(!render_next()){cancel();return false;}
            if(!gate()||prefix.size()!=prefix_count){cancel();return false;}
            renderer->retain={};prepared=true;
            printf("{\"evidence\":\"stream_prepared\",\"gpu_frames\":%u,\"gpu_bytes\":%llu,"
                   "\"planned_frames\":%u,\"physical_present\":false}\n",prefix_count,
                   static_cast<unsigned long long>(prefix_count)*3840*2160*4,frame_count);
            return true;
        }catch(...){cancel();return false;}
    }
    Result play(const Host& host,const std::function<bool()>& admitted)noexcept {
        Result result;result.prepared_count=prepared?prefix_count:0;
        if(!prepared||consumed||!host.publish||!admitted||!same_device(device.Get(),host.gpu))
            return result;
        consumed=true;
        MovieClock clock;
        try{
            // Main-thread gate, including owner/sentinel/window/lease. Worker
            // observes atomic cancellation only, never invokes any UI APIs.
            gate=[&](){
                return !stop.load()&&admitted()&&(!host.admitted||host.admitted(host.context))&&
                       SUCCEEDED(device->GetDeviceRemovedReason())&&
                       (result.firstWall<0||now_us()-result.firstWall<playback_budget_us);
            };
            auto submit=[&](ID3D11Texture2D* t,int64_t pts){
                if(!valid_target(device.Get(),t))return false;
                bool due=false;
                while(gate()){
                    auto decision=clock.poll(pts,now_us(),false,0);
                    if(decision==MovieClock::Decision::due){due=true;break;}
                    if(decision==MovieClock::Decision::stop)break;
                    Sleep(1);
                }
                if(!due||!gate()||!host.publish(host.context,host.gpu,t,&gate,
                    [](void* p){return int((*static_cast<std::function<bool()>*>(p))());}))return false;
                const auto wall=now_us();
                if(!result.submitted){
                    result.first=pts;result.firstWall=wall;clock.anchor=wall;clock.last_wall=wall;
                }
                clock.accepted(pts);result.last=pts;result.lastWall=wall;++result.submitted;
                return true;
            };
            bool all=true;
            for(auto& frame:prefix){
                if(!submit(frame.texture.Get(),frame.pts)){all=false;break;}
                frame.texture.Reset(); // release original GPU prefix incrementally
            }
            prefix.clear();
            if(all){
                renderer->retain=submit;
                while(result.submitted<frame_count){
                    if(!render_next()){all=false;break;}
                }
            }
            result.complete=all&&result.submitted==frame_count&&producer_complete();
        }catch(...){}
        // No dangling stack lambdas or future GPU submissions.
        cancel();prefix.clear();renderer->retain={};gate={};
        {std::lock_guard l(mu);result.queued_peak=highwater;}
        return result;
    }
};
} // namespace v9movie
