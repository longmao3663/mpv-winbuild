// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "candidate-pin.h"
#include "windows-tvled-p1-video-session.h"
#include <chrono>
#include <thread>
#include <wrl/client.h>

// Lifetime is exactly one decoder epoch. The pending metadata is discarded on
// every early return (seek/STOP/failed publication) by master_close.
class P1MasterGpu {
    static constexpr candidate_pin::FilePin pins[]={
#include "master/p1-master-pins.inc"
    };
    static_assert(std::size(pins)==2);
    std::vector<candidate_pin::Held> held;
    HMODULE modules[2]{};
    void *engine{};
    void (*close_)(void*){};
    ID3D11Texture2D *(*render_)(void*,AVFrame*,AVFrame*,int64_t,unsigned*){};
    int (*refresh_)(void*){};
    int (*commit_)(void*,int64_t){};
    unsigned epoch{};
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> ctx;
    Microsoft::WRL::ComPtr<ID3D11Query> fence;
    bool load(unsigned i){
        const auto& p=pins[i];
        held.emplace_back(CreateFileW(p.name,GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,
                                      FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
        HANDLE h=held.back().h;
        LARGE_INTEGER size{};
        if(h==INVALID_HANDLE_VALUE||!candidate_pin::expected_path(h,p.name)||
           !GetFileSizeEx(h,&size)||uint64_t(size.QuadPart)!=p.bytes||
           !candidate_pin::digest(h,0,p.bytes,p.sha))return false;
        modules[i]=LoadLibraryExW(p.name,nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32|LOAD_LIBRARY_SEARCH_USER_DIRS);
        wchar_t actual[32768]{};
        auto n=modules[i]?GetModuleFileNameW(modules[i],actual,DWORD(std::size(actual))):0;
        return n&&n<std::size(actual)&&!_wcsicmp(actual,p.name);
    }
public:
    unsigned copies[2]{},direct[2]{},packets{};
    P1MasterGpu()=default;
    P1MasterGpu(const P1MasterGpu&)=delete;
    P1MasterGpu& operator=(const P1MasterGpu&)=delete;
    ~P1MasterGpu(){
        if(engine)close_(engine);
        if(modules[1])FreeLibrary(modules[1]);
        if(modules[0])FreeLibrary(modules[0]);
    }
    bool open(ID3D11Device *d,unsigned e){
        if(!d||!e||epoch)return false;
        epoch=e;
        if(!load(0)||!load(1))return false;
        auto init=reinterpret_cast<void*(*)(ID3D11Device*)>(GetProcAddress(modules[1],"master_open"));
        close_=reinterpret_cast<decltype(close_)>(GetProcAddress(modules[1],"master_close"));
        render_=reinterpret_cast<decltype(render_)>(GetProcAddress(modules[1],"master_render"));
        refresh_=reinterpret_cast<decltype(refresh_)>(GetProcAddress(modules[1],"master_refresh"));
        commit_=reinterpret_cast<decltype(commit_)>(GetProcAddress(modules[1],"master_commit"));
        d->GetImmediateContext(&ctx);
        D3D11_QUERY_DESC q{D3D11_QUERY_EVENT,0};
        return ctx&&SUCCEEDED(d->CreateQuery(&q,&fence))&&init&&close_&&render_&&commit_&&refresh_&&(engine=init(d));
    }
    template<class Alive> ID3D11Texture2D *render(unsigned e,AVFrame *b,AVFrame *el,int64_t us,Alive alive){
        if(!engine||epoch!=e||!alive())return nullptr;
        unsigned stats[5]{};
        auto t=render_(engine,b,el,us,stats);
        if(!t||!alive())return nullptr;
        ctx->End(fence.Get());
        ctx->Flush();
        auto end=GetTickCount64()+2000;
        HRESULT hr;BOOL ready=FALSE;
        while((hr=ctx->GetData(fence.Get(),&ready,sizeof(ready),0))==S_FALSE){
            if(!alive()||GetTickCount64()>=end){fprintf(stderr,"CB1 fence timed out\n");return nullptr;}
            Sleep(1);
        }
        if(hr!=S_OK||!ready||!alive()){fprintf(stderr,"CB1 fence hr=%lx ready=%d\n",hr,ready);return nullptr;}
        for(unsigned i=0;i<2;i++){direct[i]=stats[i];copies[i]=stats[2+i];}
        packets=stats[4];
        return t;
    }
    bool refresh(){return engine&&refresh_(engine)==1;}
    bool commit(unsigned e,int64_t us){return engine&&e==epoch&&commit_(engine,us)==1;}
};
