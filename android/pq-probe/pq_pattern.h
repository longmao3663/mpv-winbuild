#ifndef PQ_PATTERN_H
#define PQ_PATTERN_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <math.h>
#include <vulkan/vulkan.h>

/* Synthetic neutral and channel-ID patches. RGB full-range code words, NOT P010 studio range.
 * ST 2084 is absolute: the denominator stays 10,000 even for a 1,000-nit chart. */
enum { PATCHES = 9 };
static const double chart_nits[PATCHES] = {0, .1, 1, 10, 100, 203, 400, 600, 1000};
static const uint16_t chart_golden[PATCHES] = {0, 64, 153, 307, 520, 594, 668, 712, 769};
static inline int pq10(double nits) {
    if (!isfinite(nits) || nits < 0 || nits > 10000) return -1;
    const double p = pow(nits / 10000, 2610.0 / 16384);
    const double e = pow((3424.0/4096 + (2413.0/128)*p) / (1 + (2392.0/128)*p), 2523.0/32);
    return (int)floor(e * 1023 + .5);
}
static inline double pq_nits(unsigned code) {
    if (code > 1023) return NAN;
    const double p = pow((double)code / 1023, 32.0/2523);
    return pow(fmax(p - 3424.0/4096, 0) / (2413.0/128 - (2392.0/128)*p), 16384.0/2610)*10000;
}
/* Independent channel check: 100 / 10 / 1 nit components, cyclically permuted. */
static const unsigned rgb_codes[3][3]={{520,307,153},{153,520,307},{307,153,520}};
static inline uint32_t rgb_word(VkFormat fmt, unsigned r, unsigned g, unsigned b) {
    if (fmt==VK_FORMAT_A2B10G10R10_UNORM_PACK32)
        return UINT32_C(0xc0000000) | r | g<<10 | b<<20;
    return UINT32_C(0xc0000000) | b | g<<10 | r<<20;
}
static inline uint32_t gray_word(unsigned c) {
    return UINT32_C(0xc0000000) | c | c << 10 | c << 20;
}
static inline bool pq_format(VkSurfaceFormatKHR f) {
    return f.colorSpace == VK_COLOR_SPACE_HDR10_ST2084_EXT &&
        (f.format == VK_FORMAT_A2B10G10R10_UNORM_PACK32 || f.format == VK_FORMAT_A2R10G10B10_UNORM_PACK32);
}
static inline VkCompositeAlphaFlagBitsKHR pq_composite_alpha(VkCompositeAlphaFlagsKHR mask) {
    if (mask&VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR) return VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    if (mask&VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR) return VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR;
    return 0;
}
static inline const char *pq_gate(bool ext, bool display, bool pair, bool queue, bool usage,
                                  bool metadata_requested, bool metadata_supported) {
    if (!ext) return "NO_SWAPCHAIN_COLORSPACE";
    if (!display) return "NO_DISPLAY_HDR10";
    if (!pair) return "NO_PACKED_10BIT_PQ_PAIR";
    if (!queue) return "NO_PRESENT_QUEUE";
    if (!usage) return "NO_TRANSFER_DST_OR_COMPOSITE_ALPHA";
    if (metadata_requested && !metadata_supported) return "NO_HDR_METADATA";
    return NULL;
}
static inline bool valid_size(uint32_t w, uint32_t h) {
    /* A single bounded CPU upload, not a video benchmark. */
    return w >= 32 && h >= 32 && w <= 8192 && h <= 8192 &&
        (uint64_t)w * h <= 16u * 1024 * 1024;
}
static inline bool fill_chart(uint32_t *dst, uint32_t w, uint32_t h, VkFormat fmt, VkHdrMetadataEXT *md) {
    if (!dst || !md || !valid_size(w, h)) return false;
    if (fmt != VK_FORMAT_A2B10G10R10_UNORM_PACK32 && fmt != VK_FORMAT_A2R10G10B10_UNORM_PACK32) return false;
    const unsigned pw = w/8, ph = h/8;
    for (unsigned i = 0; i < w*h; ++i) dst[i] = gray_word(0);
    double sum = 0, peak = 0;
    for (unsigned i = 0; i < PATCHES; ++i) {
        const int c = pq10(chart_nits[i]);
        if (c != chart_golden[i]) return false;  /* device libm sanity */
        const unsigned x0 = w*(1+i%3)/4 - pw/2, y0 = h*(1+i/3)/4 - ph/2;
        for (unsigned y = y0; y < y0+ph; ++y)
            for (unsigned x = x0; x < x0+pw; ++x) dst[y*w+x] = gray_word((unsigned)c);
        const double nits = pq_nits((unsigned)c);
        peak = fmax(peak, nits);
        sum += nits * pw * ph;
    }
    const unsigned cw=w/16, ch=h/16;
    for (unsigned i=0;i<3;++i) {
        const unsigned *rgb=rgb_codes[i];
        const uint32_t word=rgb_word(fmt,rgb[0],rgb[1],rgb[2]);
        const unsigned x0=w*(1+i)/4-cw/2, y0=h*7/8;
        for (unsigned y=y0;y<y0+ch;++y)
            for (unsigned x=x0;x<x0+cw;++x) dst[y*w+x]=word;
        sum += pq_nits(520) * cw * ch;  /* MaxRGB per pixel, not Rec.709 Y */
    }
    /* Synthetic reference mastering target. Compute CLL/FALL from this encoded
     * single frame, not from a movie, Display.getHdrCapabilities or panel claims. */
    *md = (VkHdrMetadataEXT){
        .sType = VK_STRUCTURE_TYPE_HDR_METADATA_EXT,
        .displayPrimaryRed = {.708f,.292f}, .displayPrimaryGreen = {.170f,.797f},
        .displayPrimaryBlue = {.131f,.046f}, .whitePoint = {.3127f,.3290f},
        .maxLuminance = 1000, .minLuminance = 0,
        .maxContentLightLevel = (float)peak, .maxFrameAverageLightLevel = (float)(sum/(w*h))
    };
    return true;
}
#endif
