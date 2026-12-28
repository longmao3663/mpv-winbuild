// SPDX-License-Identifier: GPL-2.0-or-later
// Test client for reusable Film; all real-owner admission and recovery are mocks.
#include "p1-joint-film.h"
#include "p1-mpls-origin.h"
#include <dxgi1_2.h>
namespace bd=tvled_p1_mpls;
struct Test final:p1film::Host{
    using Controller=tvled_p1::Session;
    bool revoke=false,valid=true,sought=false,pending=false,against_live=false,paused_seek=false,eof=false;
    unsigned n=0,step=0,seq=0,restores=0,epoch=0;int64_t last=-1;ULONGLONG wait=0;
    std::vector<std::string> log; int64_t seek_dst=78000000,stream_origin=0; const bd::Timeline* timeline=nullptr; std::unique_ptr<bd::Cursor> cursor; uint64_t cursor_epoch=0;
    p1film::Target target()const noexcept override{return against_live?p1film::Target::physical:p1film::Target::offscreen;}
    bool admitted()const noexcept override{return valid;}
    bool cancelled()const noexcept override{return revoke;}
    void receipt(std::string s)override{fputs(s.c_str(),stderr);log.push_back(s);if(s.find("SEEK_PENDING")!=std::string::npos)pending=true;}
    void post_restore(tvled_p1::End e)noexcept override{++restores;}
    void cmd(Controller&c,const char* verb,int64_t arg=0){
        auto line="C "+std::to_string(++seq)+" "+std::to_string(c.epoch())+" "+verb+" "+std::to_string(arg)+"\n";
        c.feed(line);
    }
    void pump(Controller& c)override{
        if(eof)return;
        if(n==24&&!step){cmd(c,"PAUSE");step=1;wait=GetTickCount64()+200;return;}
        if(step==1&&GetTickCount64()>=wait){cmd(c,"RESUME");step=2;return;}
        if(n==60&&step==2){
            if(paused_seek)cmd(c,"PAUSE");
            cmd(c,"SEEK",seek_dst);step=3;sought=true;wait=GetTickCount64()+500;return;
        }
        if(paused_seek&&step==3&&GetTickCount64()>=wait){cmd(c,"RESUME");step=4;return;}
        if(n==144&&step>=3){cmd(c,"STOP");step=5;}
    }
    bool publish(ID3D11Texture2D* t,unsigned e,int64_t rel)override{
        if(!t||e<epoch||e==epoch&&rel<=last||sought&&(e!=2||rel<seek_dst))return false;
        if(timeline){
            // 00800 is a single co-timed main title; no claim about multi-PlayItem AV handover.
            auto raw=bd::from_us(stream_origin+rel);
            if(e!=epoch)cursor_epoch=cursor->begin(e==1?0:bd::from_us(seek_dst));
            auto mapped=cursor->accept(0,cursor_epoch,raw);
            if(!mapped || std::llabs(bd::to_us(*mapped)-rel)>12)return false;
        }
        epoch=e;last=rel;++n;return true;
    }
};
int main(int argc,char**argv){
    if(argc<3||argc>4)return 64;
    bool by_playlist=std::string_view(argv[1])=="--joint-playlist-offscreen";
    bool owner_flags=std::string_view(argv[1])=="--joint-owner-flags-offscreen";
    if(!by_playlist && !owner_flags && std::string_view(argv[1])!="--joint-offscreen")return 64;
    if(by_playlist&&argc!=4)return 64;
    Test host;std::string scenario=by_playlist?"seek":argc>3?argv[3]:"seek";
    std::string movie=argv[2];std::optional<bd::Timeline> timeline;int64_t duration=11842570667LL;
    if(by_playlist){
        try{
            timeline=bd::Timeline::open(std::filesystem::u8path(movie),argv[3]);
            if(timeline->clips().size()!=1||timeline->chapters().size()<2)return 12;
            auto& clip=timeline->clips()[0];auto ch=timeline->chapter(1);
            host.stream_origin=bd::probe_bl_start_us(clip);
            // This delivery path supports full-clip/co-timed MPLS only. Reject trimmed titles.
            if(ch.item!=0||!clip.bl_pid||!clip.el_pid||std::llabs(bd::to_us(clip.in90)-host.stream_origin)>12)return 13;
            host.seek_dst=ch.video_relative_us(host.stream_origin);duration=bd::to_us(timeline->duration90());
            host.timeline=&*timeline;host.cursor=std::make_unique<bd::Cursor>(*timeline);
            auto u8=clip.path.u8string();movie.assign(reinterpret_cast<const char*>(u8.data()),u8.size());
            printf("disc-playlist=%s item=%s chapters=%zu seek_chapter_2_us=%lld title_duration_us=%lld\n",
                argv[3],clip.id.c_str(),timeline->chapters().size(),host.seek_dst,duration);
        }catch(const std::exception&e){fprintf(stderr,"disc: %s\n",e.what());return 14;}
    }
    host.paused_seek=scenario=="paused-seek";host.eof=scenario=="eof";
    host.against_live=scenario=="reject-live";
    if(scenario!="seek"&&!host.paused_seek&&!host.eof&&!host.against_live)return 64;
    Microsoft::WRL::ComPtr<ID3D11Device> dev;
    if(owner_flags){
        // Match frozen realOwner OpenDevice: NVIDIA adapter, UNKNOWN, FLAGS=0, level 11_0.
        // Reject ambiguous adapters; no window, swap chain, timing query or NV SET.
        Microsoft::WRL::ComPtr<IDXGIFactory1> factory;Microsoft::WRL::ComPtr<IDXGIAdapter1> target;
        UINT np=0,nm=0;LUID active{};unsigned matches=0;
        if(GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS,&np,&nm)!=ERROR_SUCCESS)return 15;
        std::vector<DISPLAYCONFIG_PATH_INFO> paths(np);std::vector<DISPLAYCONFIG_MODE_INFO> modes(nm);
        if(QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS,&np,paths.data(),&nm,modes.data(),nullptr)!=ERROR_SUCCESS)return 15;
        for(UINT i=0;i<np;i++){
            DISPLAYCONFIG_TARGET_DEVICE_NAME name{};
            const auto& ti=paths[i].targetInfo;
            name.header.type=DISPLAYCONFIG_DEVICE_INFO_GET_TARGET_NAME;name.header.size=sizeof(name);name.header.adapterId=ti.adapterId;name.header.id=ti.id;
            if(DisplayConfigGetDeviceInfo(&name.header)!=ERROR_SUCCESS)return 15;
            bool sony=std::wstring_view(name.monitorFriendlyDeviceName).find(L"SONY")!=std::wstring_view::npos;
            fprintf(stderr,"display-target=%u sony=%d output_technology=%d luid=%08x:%08x\n",ti.id,sony,int(ti.outputTechnology),
                (unsigned)ti.adapterId.HighPart,ti.adapterId.LowPart);
            if(sony&&ti.outputTechnology==DISPLAYCONFIG_OUTPUT_TECHNOLOGY_HDMI){++matches;active=ti.adapterId;}
        }
        if(matches!=1)return 15;
        DXGI_ADAPTER_DESC1 desc{};if(FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))))return 15;
        for(UINT i=0;;i++){Microsoft::WRL::ComPtr<IDXGIAdapter1>a;auto hr=factory->EnumAdapters1(i,&a);
            if(hr==DXGI_ERROR_NOT_FOUND)break;if(FAILED(hr))return 15;DXGI_ADAPTER_DESC1 d{};
            if(FAILED(a->GetDesc1(&d)))return 15;
            fprintf(stderr,"DXGI adapter%u vendor=%04x device=%04x flags=%x LUID=%08x:%08x\n",
                    i,d.VendorId,d.DeviceId,d.Flags,(unsigned)d.AdapterLuid.HighPart,d.AdapterLuid.LowPart);
            if(d.VendorId==0x10de&&!(d.Flags&DXGI_ADAPTER_FLAG_SOFTWARE)&&d.AdapterLuid.LowPart==active.LowPart&&d.AdapterLuid.HighPart==active.HighPart){
                if(target)return 15;target=a;desc=d;}}
        const D3D_FEATURE_LEVEL level=D3D_FEATURE_LEVEL_11_0;
        if(!target||FAILED(D3D11CreateDevice(target.Get(),D3D_DRIVER_TYPE_UNKNOWN,nullptr,0,&level,1,
                D3D11_SDK_VERSION,&dev,nullptr,nullptr)))return 16;
        Microsoft::WRL::ComPtr<IDXGIDevice1> dx;
        if(FAILED(dev.As(&dx))||FAILED(dx->SetMaximumFrameLatency(1)))return 16;
        printf("owner_device_flags=%u feature_level=%u vendor=%04x LUID=%08x:%08x offscreen_only=1\n",
            dev->GetCreationFlags(),dev->GetFeatureLevel(),desc.VendorId,(unsigned)desc.AdapterLuid.HighPart,desc.AdapterLuid.LowPart);
    }else if(FAILED(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_HARDWARE,nullptr,D3D11_CREATE_DEVICE_BGRA_SUPPORT|
        D3D11_CREATE_DEVICE_VIDEO_SUPPORT,nullptr,0,D3D11_SDK_VERSION,&dev,nullptr,nullptr)))return 2;
    p1film::au::Session audio;
    if(!audio.open(movie,p1film::au::Sink::Null,false)){fprintf(stderr,"audio init: %s\n",audio.error().c_str());return 3;}
    auto end=GetTickCount64()+10000;
    while(!audio.loaded()){audio.poll();if(GetTickCount64()>=end)return 4;Sleep(2);}
    auto tracks=audio.tracks();auto it=std::find_if(tracks.begin(),tracks.end(),[](const p1film::au::Track&t){return t.codec=="truehd";});
    if(it==tracks.end()||!audio.select_track(it->id))return 5;
    p1film::Film film(host,dev.Get(),audio,duration);
    bool ok=film.run(movie,host.eof?11838000000LL:0);
    auto s=film.totals();auto out=audio.output();audio.close();
    printf("{\"case\":\"%s\",\"evidence\":\"joint_offscreen\",\"ok\":%s,\"status\":\"%s\",\"sent\":%llu,\"carrier_pairs\":%llu,"
        "\"epochs\":%u,\"peak_abs_av_error_us\":%lld,\"track\":%lld,\"ao\":\"%s\",\"format\":\"%s\",\"gpu_bl\":%llu,\"gpu_el\":%llu,"
        "\"video_tail_frames\":%u,\"restore_requests\":%d,\"physical_hdmi\":false}\n",scenario.c_str(),ok?"true":"false",film.error().c_str(),
        s.sent,s.pairs,s.epochs,s.peak_error_us,out.track,out.ao.c_str(),out.format.c_str(),s.gpu_bl,s.gpu_el,s.tail_frames,host.restores);
    if(host.against_live)return !ok&&!s.sent&&!s.epochs&&!host.restores?0:7;
    if(!ok||s.sent!=host.n||s.gpu_bl<s.sent||s.gpu_el<s.sent||host.restores!=1)return 8;
    if(host.eof)return s.sent>0&&s.epochs==1?0:9;
    return s.sent==144&&s.epochs==2&&out.ao=="null"&&(!host.paused_seek||host.pending)?0:10;
}
