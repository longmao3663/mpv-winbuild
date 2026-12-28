// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "render.h"
namespace v9movie {
// Bounded silent first-stage specimen, not a production buffering strategy.
// 24x4K BGRA8 = 796,262,400 bytes, excluding decoder and intermediate textures.
// The same owner thread retains the prepared frames; no renderer thread survives
// preflight, no display changes or cross-device copies before movie admission.
class PreparedClip {
    struct Frame { Texture texture; int64_t pts; };
    std::vector<Frame> frames;
    ComPtr<ID3D11Device> gpu;
    bool attempted=false,sealed=false,consumed=false;
public:
    static constexpr unsigned maximum=24;
    struct Result { unsigned submitted=0; int64_t first=-1,last=-1,firstWall=-1,lastWall=-1; bool complete=false; };
    unsigned size()const{return static_cast<unsigned>(frames.size());}
    bool prepare(ID3D11Device* d,const char* source,const char* route,unsigned count,
                 std::function<bool()> admissible) noexcept {
        if(!d||!source||!route||!admissible||!count||count>maximum||attempted||sealed||consumed||!frames.empty())
            return false;
        attempted=true;
        try{
            if(!admissible())return false;
            gpu=d;
            frames.reserve(count);
            Renderer decoder{nullptr,route,1};
            decoder.host.gpu=d;decoder.host.context=&admissible;
            decoder.host.admitted=[](void* p){return (*static_cast<std::function<bool()>*>(p))();};
            decoder.retain=[&](ID3D11Texture2D* texture,int64_t pts){
                if(!admissible()||size()>=count||!valid_target(gpu.Get(),texture)||
                   (!frames.empty()&&(pts<=frames.back().pts||pts-frames.back().pts>100000)))return false;
                frames.push_back({Texture(texture),pts});
                return true;
            };
            if(decoder.run(source,count)&&admissible()&&size()==count){
                sealed=true;
                printf("{\"evidence\":\"prepared_clip\",\"frames\":%u,\"first_pts_us\":%lld,"
                       "\"last_pts_us\":%lld,\"gpu_bytes\":%llu,\"physical_present\":false}\n",
                       size(),frames.front().pts,frames.back().pts,
                       static_cast<unsigned long long>(size())*3840*2160*4);
                return true;
            }
        }catch(...){}
        frames.clear();gpu.Reset();return false;
    }
    Result play(const Host& host,const std::function<bool()>& admissible) noexcept {
        Result result;
        if(consumed||!sealed||!host.publish||!admissible||
           !same_device(gpu.Get(),host.gpu))return result;
        consumed=true;
        MovieClock clock;
        auto check=[&](){return admissible()&&(!host.admitted||host.admitted(host.context))&&
                               SUCCEEDED(gpu->GetDeviceRemovedReason());};
        try{
            std::function<bool()> gate=check;
            for(auto& frame:frames){
                bool due=false;
                while(gate()){
                    const auto decision=clock.poll(frame.pts,now_us(),false,0);
                    if(decision==MovieClock::Decision::due){due=true;break;}
                    if(decision==MovieClock::Decision::stop)break;
                    Sleep(1);
                }
                if(!due||!gate()||!host.publish(host.context,host.gpu,frame.texture.Get(),
                    &gate,[](void* p){return int((*static_cast<std::function<bool()>*>(p))());}))break;
                clock.accepted(frame.pts);
                const auto wall=now_us();
                if(!result.submitted){
                    result.first=frame.pts;result.firstWall=wall;
                    // The first actual Kodi PresentHost includes HDMI entry.
                    // PTS wall time begins only once that first Present succeeds.
                    clock.anchor=wall;clock.last_wall=wall;
                }
                result.last=frame.pts;result.lastWall=wall;++result.submitted;
            }
            result.complete=result.submitted==size();
        }catch(...){}
        // The original controller may retain the last submitted COM reference;
        // it drops that reference when the unchanged owner cleanup resets it.
        frames.clear();gpu.Reset();return result;
    }
};
} // namespace v9movie
