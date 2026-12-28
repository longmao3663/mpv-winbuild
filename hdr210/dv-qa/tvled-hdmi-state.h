#pragma once
// Pure data. No NVAPI/Win32 headers: replay/tests can import exactly the live schema.
#include <optional>
#include <cstdint>
#include <string>
#include <tuple>
namespace tvled_v8 {
template<class T> struct Reading {
    std::optional<int> status; // null: not attempted, nonzero: failed.
    std::optional<T> value;   // never populated from a failed GET.
    bool known() const noexcept { return status && *status==0 && value.has_value(); }
};
struct LinkIdentity {
    unsigned adapter_hi{},adapter_lo{},source_id{},target_id{},nv_id{};
    bool hdmi{};
    std::string gdi,path; // actual target path is private; not emitted to diagnostics.
    bool operator==(const LinkIdentity &o) const {return adapter_hi==o.adapter_hi && adapter_lo==o.adapter_lo &&
        source_id==o.source_id && target_id==o.target_id && nv_id==o.nv_id && hdmi==o.hdmi && gdi==o.gdi && path==o.path;}
};
struct OsTiming {unsigned width{},height{},total_width{},total_height{},refresh_num{},refresh_den{},desktop_width{},desktop_height{},
    path_num{},path_den{},rotation{},scaling{},scanline{},hfreq_num{},hfreq_den{},desktop_pixel_format{},path_technology{};
    int desktop_x{},desktop_y{}; std::uint64_t pclk_hz{};
    auto fields() const {return std::tie(width,height,total_width,total_height,refresh_num,refresh_den,desktop_width,desktop_height,
        path_num,path_den,rotation,scaling,scanline,hfreq_num,hfreq_den,desktop_pixel_format,path_technology,desktop_x,desktop_y,pclk_hz);}
    bool operator==(const OsTiming& other) const {return fields()==other.fields();}
};
struct LinkTiming {unsigned width{},height{},total_width{},total_height{},hborder{},vborder{},hfront{},vfront{},hsync{},vsync{},hpol{},vpol{},
    interlaced{},pclk_10khz{},rr_millihz{},status_bits{},flags{},logical_rr{},aspect{},repetition{};std::string name;};
struct WindowsLink {bool hdr_user{},wcg_user{},hdr_supported{},wcg_supported{},limited_by_policy{}; unsigned active_mode{},encoding{},bpc{};};
struct HdrRead {unsigned mode{},format{},range{},bpc{};};
struct ColorRead {unsigned format{},range{},colorimetry{},bpc{},policy{},depth{};};
struct VrrRead {bool enabled{},in_mode{},possible{},requested{},indicator{};};
struct AviRead {unsigned vic{},space{},colorimetry{},extended_colorimetry{},rgb_range{},ycc_range{},pixel_repeat{},it_content{},content_type{};};
struct HdmiLinkState {
    std::uint64_t begin_ms{},end_ms{}; bool stable_target{};
    Reading<LinkIdentity> identity; Reading<OsTiming> os_timing; Reading<WindowsLink> windows;
    Reading<HdrRead> hdr; Reading<unsigned> output; Reading<ColorRead> color;
    Reading<LinkTiming> timing; Reading<VrrRead> vrr; Reading<AviRead> avi;
};
} // namespace tvled_v8