// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "p1-joint-film.h"
#include "p1-mpls-origin.h"
#include "p1-control-pipe.h"
#include "candidate-pin.h"
#include "p1-shadow-audio-pin.h"
#include <dxgi1_2.h>
#include <atomic>
namespace p1shadow {
namespace bd=tvled_p1_mpls;
// Physical candidate does NOT call this. Do not inject this null sink as a
// physical grant/receiver receipt. The supplied callback gates offscreen work.
inline Microsoft::WRL::ComPtr<ID3D11Device> owner_device(){
 Microsoft::WRL::ComPtr<ID3D11Device> d; UINT np=0,nm=0;
 if(GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS,&np,&nm)!=ERROR_SUCCESS)return {};
 std::vector<DISPLAYCONFIG_PATH_INFO> paths(np);std::vector<DISPLAYCONFIG_MODE_INFO> modes(nm);
 if(QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS,&np,paths.data(),&nm,modes.data(),nullptr)!=ERROR_SUCCESS)return {};
 LUID id{};unsigned matches=0;
 for(UINT i=0;i<np;++i){const auto& t=paths[i].targetInfo;DISPLAYCONFIG_TARGET_DEVICE_NAME n{};
 n.header={DISPLAYCONFIG_DEVICE_INFO_GET_TARGET_NAME,sizeof(n),t.adapterId,t.id};
 if(DisplayConfigGetDeviceInfo(&n.header)!=ERROR_SUCCESS)return {};
 if(t.outputTechnology==DISPLAYCONFIG_OUTPUT_TECHNOLOGY_HDMI&&std::wstring_view(n.monitorFriendlyDeviceName).find(L"SONY")!=std::wstring_view::npos){id=t.adapterId;++matches;}}
 if(matches!=1)return {};
 Microsoft::WRL::ComPtr<IDXGIFactory1> f;Microsoft::WRL::ComPtr<IDXGIAdapter1> target;
 if(FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&f))))return {};
 for(UINT i=0;;++i){Microsoft::WRL::ComPtr<IDXGIAdapter1>a;auto hr=f->EnumAdapters1(i,&a);
 if(hr==DXGI_ERROR_NOT_FOUND)break;if(FAILED(hr))return {};DXGI_ADAPTER_DESC1 info{};
 if(FAILED(a->GetDesc1(&info)))return {};
 if(info.AdapterLuid.HighPart==id.HighPart&&info.AdapterLuid.LowPart==id.LowPart){
 if(target||info.VendorId!=0x10de||(info.Flags&DXGI_ADAPTER_FLAG_SOFTWARE))return {};target=a;}}
 const D3D_FEATURE_LEVEL lv=D3D_FEATURE_LEVEL_11_0;
 if(!target||FAILED(D3D11CreateDevice(target.Get(),D3D_DRIVER_TYPE_UNKNOWN,nullptr,0,&lv,1,D3D11_SDK_VERSION,&d,nullptr,nullptr)))return {};
 Microsoft::WRL::ComPtr<IDXGIDevice1> dx;if(FAILED(d.As(&dx))||FAILED(dx->SetMaximumFrameLatency(1)))return {};
 return d;
}
class Shadow final:public p1film::Host {
 HANDLE pipe_;std::function<bool()> grant_;int64_t origin_;const bd::Timeline& title_;
 uint64_t ncursor_{};bd::Cursor cursor_;unsigned epoch_{};
public:
  std::function<bool(ID3D11Texture2D*)> first;std::function<bool()> submit_allowed;
 bool prepare_first(ID3D11Texture2D* t,unsigned,int64_t)override{return t&&(!first||first(t));}
 std::function<void(uint64_t,unsigned)> on_frame;uint64_t frames{};int stops{};int64_t last{-1};
 Shadow(HANDLE ctl,std::function<bool()> g,int64_t o,const bd::Timeline&t):pipe_(ctl),grant_(std::move(g)),origin_(o),title_(t),cursor_(t){}
 p1film::Target target()const noexcept override{return p1film::Target::offscreen;}
 bool admitted()const noexcept override{try{return grant_();}catch(...){return false;}}
 bool cancelled()const noexcept override{return !admitted();}
 void receipt(std::string s)override{fputs(s.c_str(),stdout);fflush(stdout);}
 void pump(tvled_p1::Session& c)override{if(cancelled())c.end(tvled_p1::End::timeout);else tvled_p1::poll_pipe(c,pipe_);}
 void post_restore(tvled_p1::End)noexcept override{++stops;} // NO HARDWARE STATE WAS ENTERED
 bool publish(ID3D11Texture2D*t,unsigned e,int64_t pts)override{
  if(!t||!admitted()||(submit_allowed&&!submit_allowed())||!e||e<epoch_||pts<0||(e==epoch_&&pts<=last))return false;
  if(e!=epoch_)ncursor_=cursor_.begin(bd::from_us(pts));auto r=cursor_.accept(0,ncursor_,bd::from_us(origin_+pts));
  if(!r||std::llabs(bd::to_us(*r)-pts)>13)return false;
  epoch_=e;last=pts;++frames;if(on_frame)on_frame(frames,e);if(frames==1||frames%24==0){printf("P1_SHADOW_FRAME %llu %u %lld\n",frames,e,pts);fflush(stdout);}return true;
 }
};
inline bool load_audio_disc(){
 // Guard::verify(true) already locked and hashed all SDK DLLs and selected
 // a fixed process-local directory. Per-module real path is independently checked.
 for(const wchar_t* n:{L"libbluray-4.dll"}){
 std::wstring path=std::wstring(candidate_pin::runtime_path)+L"\\"+n;
 HMODULE m=LoadLibraryExW(path.c_str(),nullptr,LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR|LOAD_LIBRARY_SEARCH_SYSTEM32|LOAD_LIBRARY_SEARCH_USER_DIRS);
 wchar_t actual[32768];DWORD k=m?GetModuleFileNameW(m,actual,32768):0;
 if(!k||k>=32768||_wcsicmp(actual,path.c_str()))return false;}
 return true;
}
inline int play(HANDLE pipe,std::function<bool()> can, p1film::Totals* totals=nullptr,std::function<void(uint64_t,unsigned)> observed_frame={},std::function<bool(ID3D11Texture2D*)> first={},std::function<bool()> submit_allowed={}) {
 if(!pipe||GetFileType(pipe)!=FILE_TYPE_PIPE||!can)return 64;
 candidate_pin::Guard sdk;UniqueAudioRuntime pinned_audio;
 if(!can()||!sdk.verify(true)||!load_audio_disc()||!pinned_audio.load())return 65;
 try {
 auto t=bd::Timeline::open(L"E:\\","00800");
 if(t.clips().size()!=1||t.chapters().size()<2)return 66;
 const auto& c=t.clips()[0];
 if(_wcsicmp(c.path.c_str(),candidate_pin::film_path)!=0)return 66;
 int64_t origin=bd::probe_bl_start_us(c);if(!c.bl_pid||!c.el_pid||std::llabs(bd::to_us(c.in90)-origin)>12)return 66;
 auto dev=owner_device();if(!dev)return 67;
 p1film::au::Session a;auto file=c.path.u8string();std::string path((char*)file.data(),file.size());if(!a.open(path,p1film::au::Sink::Null,false))return 68;
 auto budget=GetTickCount64()+10000;while(!a.loaded()){if(!can()||GetTickCount64()>=budget||a.poll()==p1film::au::Phase::Failed)return 68;Sleep(2);}
 auto tracks=a.tracks();auto it=std::find_if(tracks.begin(),tracks.end(),[](const p1film::au::Track&v){return v.codec=="truehd";});
 if(it==tracks.end()||!a.select_track(it->id))return 69;
 Shadow output(pipe,can,origin,t);output.on_frame=std::move(observed_frame);output.first=std::move(first);output.submit_allowed=std::move(submit_allowed);p1film::Film film(output,dev.Get(),a,bd::to_us(t.duration90()));
 const bool ok=film.run(path);auto count=film.totals();if(totals)*totals=count;auto ao=a.output();a.close();
 printf("P1_SHADOW_RESULT ok=%d frames=%llu epochs=%u av_peak_us=%lld ao=%s stops=%d real_present=0 physical_hdmi=0\n",ok,count.sent,count.epochs,count.peak_error_us,ao.ao.c_str(),output.stops);fflush(stdout);
 return ok&&output.stops==1&&count.sent==output.frames&&ao.ao=="null"?0:71;
 }catch(const std::exception& e){fprintf(stderr,"shadow: %s\n",e.what());return 72;}
}
}
