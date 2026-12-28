// SPDX-License-Identifier: GPL-2.0-or-later
// Independent QA executable. No swap chain, Kodi owner, HDMI guard or WASAPI.
// The title, pinned decoder, CB1 Master and mpv EDL are the shipping implementations.
#if !defined(YU_P1_CB1_MASTER) || defined(YU_P1_PINNED_RELEASE)
#error This audit is only built as a standalone offscreen target
#endif
#include "p1-media-source.h"
#include "p1-joint-film.h"
#include "p1-shadow-audio-pin.h"
#include <cmath>
#include <cwchar>

namespace ctrl=tvled_p1;
namespace au=tvled_p1_audio;
namespace bd=tvled_p1_mpls;
enum class Mode { complete, controls, stop };
struct Sink final : p1film::Host {
    Mode mode;
    au::Session& audio;
    const int64_t duration;
    const ULONGLONG start=GetTickCount64();
    unsigned step{},epoch{},prepares{},restores{},jumps{},longest_gap_us{};
    uint64_t frames{},count_at_pause{},paused_at{};
    int64_t last=-1,requested{};
    ctrl::End ended{ctrl::End::backend};
    bool null_audio=false;
    Sink(Mode m,au::Session& a,int64_t us):mode(m),audio(a),duration(us){}
    p1film::Target target() const noexcept override{return p1film::Target::offscreen;}
    bool admitted() const noexcept override{return true;}
    bool cancelled() const noexcept override {
        return GetTickCount64()-start>uint64_t(mode==Mode::complete?duration/1000+180000:120000);
    }
    bool prepare_first(ID3D11Texture2D*,unsigned,int64_t) override{return ++prepares==1;}
    void receipt(std::string line) override {printf("%s",line.c_str());}
    void post_restore(ctrl::End why) noexcept override {++restores;ended=why;}
    void pump(ctrl::Session& s) override {
        if(mode==Mode::complete)return;
        const auto now=GetTickCount64();
        if(step==0&&frames==48){
            s.feed("C 1 1 PAUSE 0\n");count_at_pause=frames;paused_at=now;step=1;
        } else if(step==1&&now-paused_at>=2000){
            printf("pause_ms=%llu frames_while_paused=%llu\n",now-paused_at,frames-count_at_pause);
            if(mode==Mode::stop){s.feed("C 2 1 STOP 0\n");step=7;return;}
            s.feed("C 2 1 RESUME 0\n");step=2;
        } else if(step==2&&frames==96){
            requested=duration/2;
            s.feed("C 3 1 PAUSE 0\nC 4 1 SEEK "+std::to_string(requested)+"\n");
            paused_at=now;step=3;
        } else if(step==3&&now-paused_at>=500){
            s.feed("C 5 2 RESUME 0\n");step=4;
        } else if(step==4&&frames==144){
            requested=last-10000000;
            s.feed("C 6 2 SEEK "+std::to_string(requested)+"\n");step=5;
        } else if(step==5&&frames==192){
            requested=duration-6000000;
            s.feed("C 7 3 SEEK "+std::to_string(requested)+"\n");step=6;
        }
    }
    bool publish(ID3D11Texture2D* t,unsigned e,int64_t at) override {
        if(!t||step==1||step==3||step==7||at<0||at>=duration)return false;
        D3D11_TEXTURE2D_DESC desc{};t->GetDesc(&desc);
        if(desc.Width!=3840||desc.Height!=2160||desc.Format!=DXGI_FORMAT_B8G8R8A8_UNORM)return false;
        if(e==epoch){
            if(at<=last)return false;
            longest_gap_us=(std::max)(longest_gap_us,unsigned(at-last));
            if(std::abs(at-last-41708)>25){
                ++jumps;
                if(jumps<=12)printf("cadence_change frame=%llu from_us=%lld to_us=%lld\n",frames,last,at);
            }
        }else{
            if(e!=epoch+1||at<requested||at-requested>42000){
                printf("unexpected epoch=%u requested=%lld at=%lld\n",e,requested,at);return false;
            }
            epoch=e;
            printf("first epoch=%u requested_us=%lld presented_us=%lld\n",e,requested,at);
        }
        last=at;++frames;
        if(frames==12||frames%720==0){
            const auto o=audio.output();
            if(o.ao=="null"&&o.track>0)null_audio=true;
            PROCESS_MEMORY_COUNTERS_EX mem{};mem.cb=sizeof mem;
            GetProcessMemoryInfo(GetCurrentProcess(),reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&mem),sizeof mem);
            printf("progress frames=%llu at_us=%lld wall_ms=%llu ao=%s track=%lld channels=%s rate=%lld private_mib=%llu\n",
                frames,last,GetTickCount64()-start,o.ao.c_str(),o.track,o.channels.c_str(),o.rate,mem.PrivateUsage>>20);
        }
        return true;
    }
};

int wmain(int argc,wchar_t** argv) {
    setvbuf(stdout,nullptr,_IONBF,0);
    if(argc!=4)return 64;
    const std::wstring_view scenario=argv[3];
    if(scenario!=L"controls"&&scenario!=L"stop"&&scenario!=L"complete")return 64;
    const Mode mode=scenario==L"complete"?Mode::complete:scenario==L"controls"?Mode::controls:Mode::stop;
    auto media=p1app::make_media("bd",p1app::utf8(argv[1]),p1app::utf8(argv[2]));
    if(!media)return 64;
    candidate_pin::Guard sdk;UniqueAudioRuntime pins;
    if(!sdk.verify(true,false)||!pins.load())return 66;
    const auto path=std::wstring(candidate_pin::runtime_path)+L"\\libbluray-4.dll";
    if(!LoadLibraryExW(path.c_str(),nullptr,LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR|LOAD_LIBRARY_SEARCH_SYSTEM32|LOAD_LIBRARY_SEARCH_USER_DIRS))return 67;
    std::string why;auto src=p1media::open(*media,why);
    if(!src||!src->title||!src->ready()){
        printf("disc open failed: %s\n",why.c_str());return 68;
    }
    const auto& timeline=src->title->timeline;
    printf("mode=%s playlist=%s items=%zu chapters=%zu duration_us=%lld id=%s physical=false\n",
        p1app::utf8(scenario).c_str(),src->playlist.c_str(),timeline.clips().size(),timeline.chapters().size(),
        src->duration_us,p1app::hex(src->identity).c_str());
    for(const auto& c:timeline.clips()){
        printf("clip=%s start90=%lld in90=%lld out90=%lld bl=0x%x el=0x%x\n",
            c.id.c_str(),c.start90,c.in90,c.out90,c.bl_pid,c.el_pid);
    }
    if(mode==Mode::controls&&src->duration_us<30000000)return 69;
    Microsoft::WRL::ComPtr<ID3D11Device> dev;
    if(FAILED(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_HARDWARE,nullptr,D3D11_CREATE_DEVICE_VIDEO_SUPPORT,
        nullptr,0,D3D11_SDK_VERSION,&dev,nullptr,nullptr)))return 70;
    au::Session audio;
    if(!audio.open(src->audio_path(),au::Sink::Null,false)){printf("audio open %s\n",audio.error().c_str());return 71;}
    auto until=GetTickCount64()+30000;
    while(!audio.loaded()){
        if(audio.poll()==au::Phase::Failed||GetTickCount64()>=until){printf("audio load %s\n",audio.error().c_str());return 72;}
        Sleep(2);
    }
    Sink host(mode,audio,src->duration_us);
    p1film::Film film(host,dev.Get(),audio,src->duration_us,&*src->title);
    const bool ok=film.run(src->file);
    const auto& s=film.totals();
    const bool stop=mode==Mode::stop;
    const auto expected=std::llround(src->duration_us*24000./1001000000.);
    const bool pass=ok&&host.frames==s.sent&&host.prepares==1&&host.restores==1&&host.null_audio&&
        s.epochs==(mode==Mode::controls?4u:1u)&&host.ended==(stop?ctrl::End::user:ctrl::End::eof)&&
        (stop?host.step==7&&host.frames==48:src->duration_us-host.last<=42000)&&
        (mode!=Mode::controls||host.step==6)&&
        (mode!=Mode::complete||(std::llabs(int64_t(host.frames)-expected)<=int64_t(timeline.clips().size())&&
          host.jumps<timeline.clips().size()&&s.pairs==s.sent));
    printf("result=%s frames=%llu full_expected=%lld pairs=%llu last_us=%lld epochs=%u peak_us=%lld tail=%u "
           "cadence_changes=%u max_gap_us=%u prepare=%u restore_requests=%u end=%d wall_ms=%llu "
           "film_error='%s' audio_error='%s' physical=false\n",
        pass?"PASS":"FAIL",host.frames,expected,s.pairs,host.last,s.epochs,s.peak_error_us,s.tail_frames,
        host.jumps,host.longest_gap_us,host.prepares,host.restores,int(host.ended),GetTickCount64()-host.start,
        film.error().c_str(),audio.error().c_str());
    return pass?0:73;
}
