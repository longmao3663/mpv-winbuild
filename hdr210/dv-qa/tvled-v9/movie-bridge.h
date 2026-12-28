// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <chrono>
#include <cstdint>
#include <d3d11.h>
#include <wrl/client.h>

// Single render thread/epoch. No window, hardware policy or display control here.
namespace v9movie {
inline int64_t now_us() {
    return std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}
struct MovieClock {
    int64_t first=-1,last=-1,anchor=-1,last_wall=-1,last_media=-1;
    unsigned waits=0,late=0;
    enum class Decision { stop, wait, due };
    // pts and external audio-clock position, if enabled, are in the same movie
    // timeline (microseconds). Never rebase on each frame or silently drop FEL.
    Decision poll(int64_t pts,int64_t wall,bool audio,int64_t media) {
        if(pts<0||wall<0||wall<last_wall||pts<=last||
           (last>=0&&pts-last>250000)||(audio&&(media<0||media<last_media))) return Decision::stop;
        if(first<0){first=pts;anchor=wall;}
        last_wall=wall;
        if(audio)last_media=media;
        const auto delta=audio?pts-media:(pts-first)-(wall-anchor);
        if(delta< -500000||delta>250000)return Decision::stop;
        if(delta>0){++waits;return Decision::wait;}
        if(delta< -2000)++late;
        return Decision::due;
    }
    void accepted(int64_t pts){last=pts;}
};
inline bool same_device(ID3D11Device* a,ID3D11Device* b) {
    if(!a||!b)return false;
    Microsoft::WRL::ComPtr<IUnknown> lhs,rhs;
    return SUCCEEDED(a->QueryInterface(IID_PPV_ARGS(&lhs)))&&
           SUCCEEDED(b->QueryInterface(IID_PPV_ARGS(&rhs)))&&lhs.Get()==rhs.Get();
}
inline bool valid_target(ID3D11Device* host,ID3D11Texture2D* frame) {
    if(!host||!frame)return false;
    D3D11_TEXTURE2D_DESC d{};frame->GetDesc(&d);
    Microsoft::WRL::ComPtr<ID3D11Device> device;frame->GetDevice(&device);
    return same_device(host,device.Get())&&d.Width==3840&&d.Height==2160&&
        d.Format==DXGI_FORMAT_B8G8R8A8_UNORM&&d.SampleDesc.Count==1&&
        !d.SampleDesc.Quality&&d.ArraySize==1&&d.MipLevels==1&&
        (d.BindFlags&D3D11_BIND_RENDER_TARGET)&&d.Usage==D3D11_USAGE_DEFAULT;
}
// Owns no objects; synchronous call on the owning Kodi/D3D thread only.
// 'present' is deliberately injected: the release CLI has no HDMI continuation.
// The real owner supplies its own already-admitted controller and resources.
// SetFrame accepts a texture reference; no UI compositor or second RGB transfer.
template<class Controller,class StillAdmitted,class Next>
bool deliver(Controller& output,ID3D11Device* device,ID3D11Texture2D* frame,
             StillAdmitted admitted,Next next) {
    if(!admitted()||!output.IsCandidate()||!valid_target(device,frame))return false;
    output.SetFrame(frame,{});
    if(!admitted()||!output.IsCandidate())return false;
    return next(output);
}
// For wiring inside the admitted original realOwner loop, *not* an authority
// to enter it. No hardware entry, mode setting or recovery is implemented here.
template<class Controller,class Resources,class StillAdmitted>
bool present_admitted(Controller& output,Resources& host,ID3D11Texture2D* frame,
                      StillAdmitted admitted) {
    return deliver(output,host.GetD3DDevice(),frame,admitted,[&](Controller& c){
        return host.PresentHost(c)==S_OK&&c.IsActive();
    });
}
// Borrowed for one synchronous decode epoch. References/predicate must live
// until decoding has drained. Use ONLY within the frozen realOwner's approved
// interval; the owner retains its own supervisor, display lease and recovery.
struct Host {
    ID3D11Device* gpu{};
    void* context{};
    bool (*publish)(void*,ID3D11Device*,ID3D11Texture2D*,void*,int(*)(void*)){};
    int64_t (*audio_media_us)(void*){};
    bool (*admitted)(void*){};
    bool submits_present{};
};
template<class Controller,class Resources,class StillAdmitted>
struct OriginalOwnerMovie {
    Controller& controller;
    Resources& resources;
    StillAdmitted admitted;
    Host bind() {
        return {resources.GetD3DDevice(),this,
            [](void* ctx,ID3D11Device* decodedOn,ID3D11Texture2D* frame,
                void* epoch,int(*epochAlive)(void*)){
                auto& self=*static_cast<OriginalOwnerMovie*>(ctx);
                if(!same_device(decodedOn,self.resources.GetD3DDevice()))return false;
                return present_admitted(self.controller,self.resources,frame,[&]{
                    return epochAlive(epoch)&&self.admitted();
                });
            },nullptr,[](void* ctx){return (*static_cast<OriginalOwnerMovie*>(ctx)).admitted();},true};
    }
};
} // namespace v9movie
