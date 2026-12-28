// V8 Phase 1. This executable accepts one read-only option; it has no driver worker,
// swapchain, fullscreen, SET command, registry writer, restoration or PLAY endpoint.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <nvapi.h>
#include <iostream>
#include <iomanip>
#include <string>
#include <cstring>
#include <vector>
#include "tvled-hdmi-state.h"
#include "tvled-link-observer.inc"
namespace {
using namespace obs;
auto& o=std::cout;
void str(const std::string& v) {
    o.put('"');static constexpr char hex[]="0123456789abcdef";
    for(unsigned char b:v){if(b=='"'||b=='\\'){o.put('\\');o.put(char(b));}
      else if(b<32||b>126){o<<"\\u00"<<hex[b>>4]<<hex[b&15];}else o.put(char(b));}o.put('"');
}
template<class T>void nullable(const std::optional<T>& v){if(v)o<<*v;else o<<"null";}
struct Obj {
    bool first=true;Obj(){o.put('{');}~Obj(){o.put('}');}
    void key(const char*k){if(!first)o.put(',');first=false;str(k);o.put(':');}
    template<class T>void f(const char*k,T x){key(k);o<<x;}
    void s(const char*k,const std::string& x){key(k);str(x);}
    void n(const char*k,const std::optional<int>& x){key(k);nullable(x);}
};
void calls(const Calls &a){Obj j;j.n("sizes",a.sizes);j.n("paths",a.paths);j.n("source_name",a.source_name);j.n("target_name",a.target_name);j.n("display_id",a.display_id);j.f("active_paths",a.active_paths);}
template<class T,class F>void emit(Obj& top,const char* name,const Reading<T>& v,F fn){
    top.key(name);Obj j;j.n("status",v.status);j.key("value");if(v.known())fn(*v.value);else o<<"null";
}
void dump(const Result&r){const auto&s=r.link; Obj j;
    j.s("schema","yu.tvled.link-observation.v8/1");j.s("purpose","GET-only diagnostic; not HDMI packet or panel proof");
    j.f("begin_ms",s.begin_ms);j.f("end_ms",s.end_ms);j.f("stable_target",s.stable_target);j.f("nv_init",r.init);
    j.n("nv_unload",r.unload);j.s("identity_error",r.reason);j.key("first_target_calls");calls(r.first);j.key("last_target_calls");calls(r.last);
    emit(j,"identity",s.identity,[](auto&v){Obj x;x.f("adapter_hi",v.adapter_hi);x.f("adapter_lo",v.adapter_lo);x.f("source_id",v.source_id);
        x.f("target_id",v.target_id);x.f("nv_id",v.nv_id);x.f("hdmi",v.hdmi);x.s("gdi",v.gdi);
        x.f("path_present",!v.path.empty());}); // Full PnP instance path never serialized.
    emit(j,"os_timing",s.os_timing,[](auto&v){Obj x;
        x.f("width",v.width);x.f("height",v.height);x.f("total_width",v.total_width);
        x.f("total_height",v.total_height);x.f("refresh_num",v.refresh_num);x.f("refresh_den",v.refresh_den);
        x.f("desktop_width",v.desktop_width);x.f("desktop_height",v.desktop_height);x.f("path_num",v.path_num);
        x.f("path_den",v.path_den);x.f("rotation",v.rotation);x.f("scaling",v.scaling);
        x.f("scanline",v.scanline);x.f("hfreq_num",v.hfreq_num);x.f("hfreq_den",v.hfreq_den);
        x.f("desktop_pixel_format",v.desktop_pixel_format);x.f("path_technology",v.path_technology);x.f("desktop_x",v.desktop_x);
        x.f("desktop_y",v.desktop_y);x.f("pclk_hz",v.pclk_hz);
    });
    emit(j,"windows",s.windows,[](auto&v){Obj x;
        x.f("hdr_user",v.hdr_user);x.f("wcg_user",v.wcg_user);x.f("hdr_supported",v.hdr_supported);
        x.f("wcg_supported",v.wcg_supported);x.f("limited_by_policy",v.limited_by_policy);x.f("active_mode",v.active_mode);
        x.f("encoding",v.encoding);x.f("bpc",v.bpc);
    });
    emit(j,"color",s.color,[](auto&v){Obj x;
        x.f("format",v.format);x.f("range",v.range);x.f("colorimetry",v.colorimetry);
        x.f("bpc",v.bpc);x.f("policy",v.policy);x.f("depth",v.depth);
    });
    emit(j,"hdr",s.hdr,[](auto&v){Obj x;
        x.f("mode",v.mode);x.f("format",v.format);x.f("range",v.range);
        x.f("bpc",v.bpc);
    });
    emit(j,"timing",s.timing,[](auto&v){Obj x;
        x.f("width",v.width);x.f("height",v.height);x.f("total_width",v.total_width);
        x.f("total_height",v.total_height);x.f("hborder",v.hborder);x.f("vborder",v.vborder);
        x.f("hfront",v.hfront);x.f("vfront",v.vfront);x.f("hsync",v.hsync);
        x.f("vsync",v.vsync);x.f("hpol",v.hpol);x.f("vpol",v.vpol);
        x.f("interlaced",v.interlaced);x.f("pclk_10khz",v.pclk_10khz);x.f("rr_millihz",v.rr_millihz);
        x.f("status_bits",v.status_bits);x.f("flags",v.flags);x.f("logical_rr",v.logical_rr);
        x.f("aspect",v.aspect);x.f("repetition",v.repetition);
        x.s("name",v.name);
    });
    emit(j,"vrr",s.vrr,[](auto&v){Obj x;
        x.f("enabled",v.enabled);x.f("in_mode",v.in_mode);x.f("possible",v.possible);
        x.f("requested",v.requested);x.f("indicator",v.indicator);
    });
    emit(j,"avi",s.avi,[](auto&v){Obj x;
        x.f("vic",v.vic);x.f("space",v.space);x.f("colorimetry",v.colorimetry);
        x.f("extended_colorimetry",v.extended_colorimetry);x.f("rgb_range",v.rgb_range);x.f("ycc_range",v.ycc_range);
        x.f("pixel_repeat",v.pixel_repeat);x.f("it_content",v.it_content);x.f("content_type",v.content_type);
    });
    emit(j,"output",s.output,[](unsigned v){o<<v;});j.key("physical_dv");o<<"null";j.key("physical_picture");o<<"null";
}
}
int main(int argc,char**argv){
    if(argc!=2||std::strcmp(argv[1],"--observe")!=0){
        std::cerr<<"Usage: tvled-link-observer-v8 --observe (one read-only sample)\n";
        return argc==2 && std::strcmp(argv[1],"--help")==0 ? 0:64;
    }
    const auto r=obs::capture();std::cout<<std::boolalpha;dump(r);std::cout<<'\n';return r.link.stable_target?0:2;
}