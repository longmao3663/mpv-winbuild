// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "tvled/renderer.hpp"
#include "movie-bridge.h"
#include <bcrypt.h>
#include <functional>
extern "C" {
#include <libavutil/hwcontext.h>
#include <libavutil/frame.h>
int v9_decode(const char*,const char*,ID3D11Device*,unsigned,int,void*,int(*)(void*),
              int(*)(void*,AVFrame*,AVFrame*,AVRational,int,int));
}
using Microsoft::WRL::ComPtr;
using Texture=ComPtr<ID3D11Texture2D>;
struct Renderer {
    ow::OwnerSession* owner;
    std::string route;
    unsigned epoch,frames=0,uploads=0,downloads=0,copies=0,direct=0;
    bool accepting=true,diagnostic=false;
    int offset=0;unsigned readbacks=0;Texture staging;
    bool paced=false,cancelled=false;unsigned stop_after=0;
    int64_t first_submit=-1,last_submit=-1;
    v9movie::MovieClock clock;
    // Owned by the caller for the full synchronous epoch. Future real owner
    // supplies its existing GPU and gated SetFrame/PresentHost continuation.
    v9movie::Host host;
    // Preflight-only sink: retain immutable frame + PTS. Never invokes SetFrame
    // or Present; used before the original owner's first display mutation.
    std::function<bool(ID3D11Texture2D*,int64_t)> retain;
    bool schedule(int64_t pts) {
        if(!paced)return alive(this)!=0;
        while(alive(this)){
            auto now=v9movie::now_us();
            auto decision=clock.poll(pts,now,host.audio_media_us!=nullptr,
                host.audio_media_us?host.audio_media_us(host.context):0);
            if(decision==v9movie::MovieClock::Decision::due)return true;
            if(decision==v9movie::MovieClock::Decision::stop)return false;
            Sleep(1); // stop/owner deadline checked between sleeps
        }
        return false;
    }
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    ComPtr<ID3D11Query> fence;
    Texture target,stage[2];
    tvled::carrier::Preparer prep;
    tvled::carrier::OffscreenRenderer gpu;
    bool init(){
        D3D_FEATURE_LEVEL level{};
        if(host.gpu){
            device=host.gpu;device->GetImmediateContext(&context);
            if(!context||(!host.publish&&!retain))return false;
        }else if(FAILED(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_HARDWARE,nullptr,
            D3D11_CREATE_DEVICE_BGRA_SUPPORT|D3D11_CREATE_DEVICE_VIDEO_SUPPORT,nullptr,0,
            D3D11_SDK_VERSION,&device,&level,&context)))return false;
        std::string why;HRESULT hr{};
        if(!gpu.initialize(device.Get(),hr,why)||!gpu.composer_available()){
            fprintf(stderr,"Kodi GPU init %lx %s\n",hr,why.c_str());return false;
        }
        D3D11_QUERY_DESC q{D3D11_QUERY_EVENT,0};
        return SUCCEEDED(device->CreateQuery(&q,&fence))&&
            allocate(target,3840,2160,DXGI_FORMAT_B8G8R8A8_UNORM,D3D11_BIND_RENDER_TARGET);
    }
    bool allocate(Texture& t,UINT w,UINT h,DXGI_FORMAT format,UINT bind){
        D3D11_TEXTURE2D_DESC d{w,h,1,1,format,{1,0},D3D11_USAGE_DEFAULT,bind};
        return SUCCEEDED(device->CreateTexture2D(&d,nullptr,&t));
    }
    bool upload(AVFrame* f,Texture& tex){
        const int w=f->width,h=f->height;
        if(f->format!=AV_PIX_FMT_P010LE&&f->format!=AV_PIX_FMT_YUV420P10LE)return false;
        std::vector<uint16_t> data(size_t(w)*h*3/2);
        for(int y=0;y<h+h/2;y++){
            bool uv=y>=h;
            auto row=[&](int i){return reinterpret_cast<const uint16_t*>(
                f->data[i]+ptrdiff_t(uv?y-h:y)*f->linesize[i]);};
            auto out=data.data()+size_t(y)*w;
            if(f->format==AV_PIX_FMT_P010LE)memcpy(out,row(uv),w*2);
            else if(!uv){auto a=row(0);for(int x=0;x<w;x++)out[x]=a[x]<<6;}
            else {auto a=row(1),b=row(2);for(int x=0;x<w/2;x++){out[2*x]=a[x]<<6;out[2*x+1]=b[x]<<6;}}
        }
        context->UpdateSubresource(tex.Get(),0,nullptr,data.data(),w*2,0);
        ++uploads;return true;
    }
    bool map(AVFrame* f,unsigned layer,DVTUNNEL::DvPicture& pic){
        const UINT w=f->width,h=f->height;
        auto& tex=stage[layer];
        auto src=reinterpret_cast<ID3D11Texture2D*>(f->data[0]);
        UINT slice=UINT(uintptr_t(f->data[1]));
        if(route=="d3d11va"){
            if(!src)return false;
            ComPtr<ID3D11Device> decodedOn;src->GetDevice(&decodedOn);
            if(!v9movie::same_device(device.Get(),decodedOn.Get()))return false;
            D3D11_TEXTURE2D_DESC d{};src->GetDesc(&d);
            if(slice>=d.ArraySize||d.MipLevels!=1||d.Format!=DXGI_FORMAT_P010||w>d.Width||h>d.Height)return false;
            if(d.Width==w&&d.Height==h&&(d.BindFlags&D3D11_BIND_SHADER_RESOURCE)){
                pic={src,slice,w,h};++direct;return true;
            }
        }
        if(!tex&&!allocate(tex,w,h,DXGI_FORMAT_P010,D3D11_BIND_SHADER_RESOURCE))return false;
        if(route=="d3d11va"){
            D3D11_BOX box{0,0,0,w,h,1};
            context->CopySubresourceRegion(tex.Get(),0,0,0,0,src,slice,&box);++copies;
        }else if(route=="d3d11va-copy"){
            AVFrame* cpu=av_frame_alloc();
            bool ok=cpu&&av_hwframe_transfer_data(cpu,f,0)>=0;
            if(ok)++downloads;
            ok=ok&&cpu->format==AV_PIX_FMT_P010LE&&cpu->width==w&&cpu->height==h&&upload(cpu,tex);
            av_frame_free(&cpu);if(!ok)return false;
        }else if(!upload(f,tex))return false;
        pic={tex.Get(),0,w,h};return true;
    }
    bool digest(int64_t pts){
        if(!staging){
            D3D11_TEXTURE2D_DESC d{};target->GetDesc(&d);
            d.BindFlags=0;d.Usage=D3D11_USAGE_STAGING;d.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
            if(FAILED(device->CreateTexture2D(&d,nullptr,&staging)))return false;
        }
        context->CopyResource(staging.Get(),target.Get());
        D3D11_MAPPED_SUBRESOURCE m{};
        if(FAILED(context->Map(staging.Get(),0,D3D11_MAP_READ,0,&m)))return false;
        ++readbacks;
        BCRYPT_HASH_HANDLE h{};unsigned char hash[32]{};
        bool ok=BCryptCreateHash(BCRYPT_SHA256_ALG_HANDLE,&h,nullptr,0,nullptr,0,0)>=0;
        for(unsigned y=0;ok&&y<2160;++y)
            ok=BCryptHashData(h,static_cast<PUCHAR>(m.pData)+y*m.RowPitch,3840*4,0)>=0;
        context->Unmap(staging.Get(),0);
        ok=ok&&BCryptFinishHash(h,hash,sizeof hash,0)>=0;
        if(h)BCryptDestroyHash(h);
        if(!ok)return false;
        printf("{\"evidence\":\"diagnostic_bgra8\",\"pts\":%lld,\"sha256\":\"",pts);
        for(auto b:hash)printf("%02x",b);
        puts("\"}");return true;
    }
    bool frame(AVFrame* bl,AVFrame* el,AVRational tb,int profile,int compat){
        if(!target&&!allocate(target,3840,2160,DXGI_FORMAT_B8G8R8A8_UNORM,D3D11_BIND_RENDER_TARGET))
            return false;
        auto meta=av_frame_get_side_data(bl,AV_FRAME_DATA_DOVI_METADATA);
        if(!meta||!alive(this))return false;
        auto p=prep.prepare({{meta->data,meta->size},3840,2160,profile,compat,bl->pts*av_q2d(tb)},true);
        if(!p||!p->tables.residual){fprintf(stderr,"Preparer rejected %lld\n",bl->pts);return false;}
        DVTUNNEL::DvPicture b{},e{};
        if(!map(bl,0,b)||!map(el,1,e)||!alive(this))return false;
        if(!gpu.render(*p,b,&e,bl->chroma_location==AVCHROMA_LOC_TOPLEFT,target.Get()))return false;
        context->End(fence.Get());context->Flush();
        HRESULT hr;
        while((hr=context->GetData(fence.Get(),nullptr,0,D3D11_ASYNC_GETDATA_DONOTFLUSH))==S_FALSE){
            if(!alive(this))return false;
            Sleep(1);
        }
        if(hr!=S_OK||FAILED(device->GetDeviceRemovedReason())||!alive(this)||(diagnostic&&!digest(bl->pts)))return false;
        if(tb.num<=0||tb.den<=0||bl->pts<0||bl->pts!=el->pts)return false;
        const auto pts=av_rescale_q(bl->pts,tb,AVRational{1,1000000});
        if(!schedule(pts)||!alive(this))return false;
        if(stop_after&&frames==stop_after){
            cancelled=owner&&owner->request_stop();accepting=false;return false;
        }
        const bool submitted=retain?retain(target.Get(),pts):host.publish?
            host.publish(host.context,device.Get(),target.Get(),this,alive):
            submit_exact(device.Get(),target.Get(),this,alive);
        if(!submitted)return false;
        if(retain)target.Reset(); // each retained frame owns its own texture

        clock.accepted(pts);
        last_submit=v9movie::now_us();if(first_submit<0)first_submit=last_submit;
        ++frames;
        fprintf(stderr,"epoch=%u pts=%lld metadata_id=%u packets=%zu chroma=%d\n",
                epoch,bl->pts,p->metadata_id,p->packets.size(),int(bl->chroma_location));
        return true;
    }
    static int alive(void* ptr){
        auto& r=*static_cast<Renderer*>(ptr);
        if(!r.accepting)return false;
        if(r.owner){
            if(r.epoch!=r.owner->binding().generation||!r.owner->entry_ready())return false;
        }else if(!r.retain||!r.host.gpu||!r.host.admitted)return false;
        return !r.host.admitted||r.host.admitted(r.host.context);
    }
    static int consume(void* ptr,AVFrame* b,AVFrame* e,AVRational tb,int profile,int compat){
        try{return static_cast<Renderer*>(ptr)->frame(b,e,tb,profile,compat);}catch(...){return 0;}
    }
    bool run(const char* path,unsigned n){
        bool ok=init()&&v9_decode(path,route.c_str(),device.Get(),n,offset,this,alive,consume);
        accepting=false;
        if(paced)printf("{\"evidence\":\"movie_bridge\",\"epoch\":%u,\"frames\":%u,"
                "\"first_pts_us\":%lld,\"last_pts_us\":%lld,\"wall_span_us\":%lld,\"late\":%u,"
                "\"wait_polls\":%u,\"host_device\":%d,\"cancelled\":%d,\"clock\":\"%s\","
                "\"present_calls\":%u,\"physical_picture_confirmed\":false}\n",
                epoch,frames,clock.first,clock.last,first_submit<0?-1:last_submit-first_submit,clock.late,
                clock.waits,host.gpu!=nullptr,cancelled,host.audio_media_us?"external_media":"video_pts",host.submits_present?frames:0);
        printf("{\"evidence\":\"%s\",\"route\":\"%s\",\"epoch\":%u,\"frames\":%u,"
               "\"gpu_direct\":%u,\"gpu_copies\":%u,\"downloads\":%u,\"uploads\":%u,"
               "\"carrier_readbacks\":%u,\"present\":%u,\"complete\":%s}\n",
               host.submits_present?"host_submission":"real_offscreen",route.c_str(),epoch,frames,direct,copies,downloads,uploads,readbacks,host.submits_present?frames:0,ok?"true":"false");
        return ok;
    }
};
