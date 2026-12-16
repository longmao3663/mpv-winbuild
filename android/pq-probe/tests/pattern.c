#include "pq_pattern.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
int main(void) {
    assert(pq10(-1)==-1 && pq10(NAN)==-1 && pq10(INFINITY)==-1 && pq10(10001)==-1);
    assert(isnan(pq_nits(1024)) && pq10(10000)==1023 && pq10(0)==0);
    for (unsigned i=0; i<1024; ++i) {
        assert(pq10(pq_nits(i))==(int)i);
        if (i) assert(pq_nits(i) > pq_nits(i-1));
    }
    for (int i=0; i<=10000; ++i) printf("%d\n",pq10(i));
    for (int i=0; i<PATCHES; ++i) assert(pq10(chart_nits[i])==chart_golden[i]);
    assert(pq_format((VkSurfaceFormatKHR){VK_FORMAT_A2B10G10R10_UNORM_PACK32,VK_COLOR_SPACE_HDR10_ST2084_EXT}));
    assert(pq_format((VkSurfaceFormatKHR){VK_FORMAT_A2R10G10B10_UNORM_PACK32,VK_COLOR_SPACE_HDR10_ST2084_EXT}));
    assert(!pq_format((VkSurfaceFormatKHR){VK_FORMAT_R8G8B8A8_UNORM,VK_COLOR_SPACE_HDR10_ST2084_EXT}));
    assert(!pq_format((VkSurfaceFormatKHR){VK_FORMAT_A2B10G10R10_UNORM_PACK32,VK_COLOR_SPACE_SRGB_NONLINEAR_KHR}));
    assert(!pq_format((VkSurfaceFormatKHR){VK_FORMAT_A2B10G10R10_UNORM_PACK32,VK_COLOR_SPACE_HDR10_HLG_EXT}));
    assert(!pq_format((VkSurfaceFormatKHR){VK_FORMAT_UNDEFINED,VK_COLOR_SPACE_HDR10_ST2084_EXT}));
    for (unsigned i=0; i<128; ++i) {
        const bool allow = (i & 31)==31 && (!(i & 32) || (i & 64));
        assert(allow == (pq_gate(i&1,i&2,i&4,i&8,i&16,i&32,i&64)==NULL));
    }
    enum {W=151,H=83};
    uint32_t pixels[H][W];
    const VkFormat format=VK_FORMAT_A2B10G10R10_UNORM_PACK32;
    VkHdrMetadataEXT md;
    assert(!fill_chart(NULL, W,H,format,&md) && !fill_chart(&pixels[0][0],0,H,format,&md));
    assert(!valid_size(8192,8192) && !valid_size(0xffffffff,0xffffffff));
    assert(fill_chart(&pixels[0][0],W,H,format,&md));
    unsigned counts[1024]={0}, colors[3]={0};
    double sum = 0;
    for (unsigned y=0;y<H;++y) for (unsigned x=0;x<W;++x) {
        const uint32_t word=pixels[y][x], code=word&1023;
        assert((word>>30)==3);
        unsigned b=(word>>20)&1023,g=(word>>10)&1023;
        if (b!=code || g!=code) {
            unsigned which=0;
            while (which<3 && (rgb_codes[which][0]!=code || rgb_codes[which][1]!=g || rgb_codes[which][2]!=b)) ++which;
            assert(which<3);
            ++colors[which];
            sum+=pq_nits(520);
            continue;
        }
        ++counts[code]; sum += pq_nits(code);
    }
    assert(counts[0]==W*H-8*(W/8)*(H/8)-3*(W/16)*(H/16));
    for (unsigned i=0;i<3;++i) assert(colors[i]==(W/16)*(H/16));
    assert(!fill_chart(&pixels[0][0],W,H,VK_FORMAT_R8G8B8A8_UNORM,&md));
    for (int i=1;i<PATCHES;++i) {
        assert(counts[chart_golden[i]]==(W/8)*(H/8));
        assert((pixels[H*(1+i/3)/4][W*(1+i%3)/4]&1023)==chart_golden[i]);
    }
    assert(fabs(md.maxFrameAverageLightLevel-sum/(W*H))<0.0001);
    assert(fabs(md.maxContentLightLevel-pq_nits(769))<0.0001);
    fprintf(stderr,"CPU PASS: 1024 code round trips, chart packing, area, CLL/FALL, invalid sizes, 128 gates\n");
}
