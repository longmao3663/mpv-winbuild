#include "pq_output.h"
#include "pq_diagnostic.h"
#include <assert.h>
#include <stdint.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#define HANDLE(t,n) ((t)(uintptr_t)(n))
int main(void) {
    const VkSurfaceCapabilitiesKHR caps={
        .minImageCount=2,.maxImageCount=3,.currentExtent={UINT32_MAX,UINT32_MAX},
        .minImageExtent={1,1},.maxImageExtent={7680,4320},.maxImageArrayLayers=1,
        .supportedTransforms=VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR,
        .supportedCompositeAlpha=VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR,
        .supportedUsageFlags=VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT
    };
    const VkSurfaceFormatKHR pairs[]={
        {VK_FORMAT_R8G8B8A8_UNORM,VK_COLOR_SPACE_HDR10_ST2084_EXT},
        {VK_FORMAT_A2R10G10B10_UNORM_PACK32,VK_COLOR_SPACE_SRGB_NONLINEAR_KHR},
        {VK_FORMAT_A2B10G10R10_UNORM_PACK32,VK_COLOR_SPACE_HDR10_HLG_EXT},
        {VK_FORMAT_UNDEFINED,VK_COLOR_SPACE_HDR10_ST2084_EXT},
        {VK_FORMAT_R16G16B16A16_SFLOAT,VK_COLOR_SPACE_HDR10_ST2084_EXT},
        {VK_FORMAT_A2R10G10B10_UNORM_PACK32,VK_COLOR_SPACE_HDR10_ST2084_EXT},
        {VK_FORMAT_A2B10G10R10_UNORM_PACK32,VK_COLOR_SPACE_HDR10_ST2084_EXT},
    };
    enum {COUNT=sizeof(pairs)/sizeof(*pairs)};
    const PqwRequirements yes={true,true,true};
    const VkExtent2D dst={384,216};
    for (unsigned i=0;i<16;++i) {
        PqwSurface surface;
        PqwRequirements r={i&1,i&2,i&4};
        const PqwStatus why=pqw_select_surface(&surface,r,(i&8)!=0,dst,&caps,COUNT,pairs);
        assert((why==PQW_OK)==(i==15) && surface.pairs_count==COUNT);
        assert((surface.pair.format!=0)==(i==15));
    }
    PqwSurface surface;
    assert(pqw_select_surface(&surface,yes,true,dst,&caps,COUNT-2,pairs)==PQW_NO_EXACT_COLOR_PAIR);
    assert(pqw_select_surface(&surface,yes,true,dst,&caps,COUNT-1,pairs)==PQW_OK);
    assert(surface.pair.format==VK_FORMAT_A2R10G10B10_UNORM_PACK32);
    assert(pqw_select_surface(&surface,yes,true,dst,&caps,COUNT,pairs)==PQW_OK);
    assert(surface.pair.format==VK_FORMAT_A2B10G10R10_UNORM_PACK32);
    VkSwapchainCreateInfoKHR ci;
    assert(pqw_swapchain_info(&ci,&surface,HANDLE(VkSurfaceKHR,1)));
    assert(ci.imageUsage==VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT && ci.imageColorSpace==VK_COLOR_SPACE_HDR10_ST2084_EXT &&
           ci.imageFormat==surface.pair.format && ci.imageExtent.width==384 && ci.imageExtent.height==216 &&
           ci.compositeAlpha==VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR && ci.presentMode==VK_PRESENT_MODE_FIFO_KHR);
    VkSurfaceCapabilitiesKHR invalid=caps;
    invalid.currentExtent=(VkExtent2D){1920,1080};
    assert(pqw_select_surface(&surface,yes,true,dst,&invalid,COUNT,pairs)==PQW_BAD_SURFACE_EXTENT);
    invalid=caps; invalid.supportedUsageFlags=VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    assert(pqw_select_surface(&surface,yes,true,dst,&invalid,COUNT,pairs)==PQW_BAD_SURFACE_CAPS);
    /* Android's documented WSI support can be INHERIT-only. It must still
     * require the exact packed 10-bit/PQ pair and report the chosen alpha. */
    invalid=caps; invalid.supportedCompositeAlpha=VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR;
    assert(pqw_select_surface(&surface,yes,true,dst,&invalid,COUNT,pairs)==PQW_OK);
    assert(pqw_swapchain_info(&ci,&surface,HANDLE(VkSurfaceKHR,1)));
    assert(ci.compositeAlpha==VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR && ci.imageFormat==pairs[6].format &&
           ci.imageColorSpace==VK_COLOR_SPACE_HDR10_ST2084_EXT);
    assert(pqw_select_surface(&surface,yes,true,dst,&invalid,COUNT-2,pairs)==PQW_NO_EXACT_COLOR_PAIR);
    invalid.supportedCompositeAlpha=VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR;
    assert(pqw_select_surface(&surface,yes,true,dst,&invalid,COUNT,pairs)==PQW_BAD_SURFACE_CAPS);
    invalid=caps; invalid.supportedTransforms=VK_SURFACE_TRANSFORM_ROTATE_90_BIT_KHR;
    assert(pqw_select_surface(&surface,yes,true,dst,&invalid,COUNT,pairs)==PQW_BAD_SURFACE_CAPS);
    assert(pqw_select_surface(&surface,yes,true,dst,&caps,COUNT,pairs)==PQW_OK);

    const PqwSource correct={9,HANDLE(VkImageView,1),VK_FORMAT_R16G16B16A16_SFLOAT,
        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,{1920,1080},PQW_G8_400NIT_PROFILE_V1,
        PQW_DISPLAY_LINEAR_BT2020_D65,400};
    PqwSource bad=correct;
    assert(pqw_validate_source(&correct,dst)==PQW_OK);
    bad.format=VK_FORMAT_R16G16B16A16_UNORM;
    assert(pqw_validate_source(&bad,dst)==PQW_BAD_SOURCE_FORMAT);
    bad=correct; bad.layout=VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    assert(pqw_validate_source(&bad,dst)==PQW_BAD_SOURCE_FORMAT);
    bad=correct; bad.domain=0;
    assert(pqw_validate_source(&bad,dst)==PQW_BAD_REFERENCE_PROFILE);
    bad=correct; bad.reference_nits=100;
    assert(pqw_validate_source(&bad,dst)==PQW_BAD_REFERENCE_PROFILE);
    bad.reference_nits=4000;
    assert(pqw_validate_source(&bad,dst)==PQW_BAD_REFERENCE_PROFILE);
    bad.reference_nits=NAN;
    assert(pqw_validate_source(&bad,dst)==PQW_BAD_REFERENCE_PROFILE);
    assert(pqw_validate_source(&correct,(VkExtent2D){384,217})==PQW_BAD_SURFACE_EXTENT);

    const int32_t pq=PQW_DATASPACE_BT2020_PQ;
    PqwEvidence e;
    assert(pqw_evidence_init(&e,9,&surface,0)==PQW_BAD_LAYER_DATASPACE && e.closed);
    assert(pqw_before_present(&e,9,1,pq)==PQW_INVALID_FRAME_ORDER && !e.present_attempts);
    assert(pqw_evidence_init(&e,10,&surface,pq)==PQW_OK);
    assert(pqw_before_present(&e,9,1,pq)==PQW_INVALID_FRAME_ORDER);
    assert(pqw_before_present(&e,10,2,pq)==PQW_INVALID_FRAME_ORDER);
    assert(pqw_before_present(&e,10,1,pq)==PQW_OK);
    assert(pqw_before_present(&e,10,1,pq)==PQW_INVALID_FRAME_ORDER);
    assert(pqw_after_present(&e,10,2,VK_SUCCESS,pq)==PQW_INVALID_FRAME_ORDER);
    assert(pqw_after_present(&e,10,1,VK_SUCCESS,pq)==PQW_OK);
    assert(e.present_attempts==1 && e.qualified_submissions==1);
    assert(pqw_before_present(&e,10,2,pq)==PQW_OK);
    assert(pqw_after_present(&e,10,2,VK_SUBOPTIMAL_KHR,pq)==PQW_VULKAN_FAILURE);
    assert(e.closed && e.present_attempts==2 && e.qualified_submissions==1);
    assert(pqw_evidence_init(&e,11,&surface,pq)==PQW_OK);
    assert(pqw_before_present(&e,11,1,pq)==PQW_OK);
    assert(pqw_after_present(&e,11,1,VK_SUCCESS,0)==PQW_BAD_LAYER_DATASPACE);
    assert(e.closed && e.present_attempts==1 && !e.qualified_submissions);
    assert(pqw_evidence_init(&e,12,&surface,pq)==PQW_OK);
    assert(pqw_before_present(&e,12,1,-22)==PQW_BAD_LAYER_DATASPACE);
    assert(e.closed && !e.present_attempts && !e.qualified_submissions);
    PqwDiagnostic trace;
    pqd_start(&trace,22);
    assert(trace.epoch==22 && trace.word[Q_SCHEMA]==1 && trace.word[Q_CLEANUP]==-1);
    assert(trace.word[Q_STATUS]==-1 && trace.word[Q_VK]==INT32_MIN);
    invalid=caps; invalid.supportedCompositeAlpha=VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR;
    assert(pqw_select_surface(&surface,yes,true,dst,&invalid,COUNT-2,pairs)==PQW_NO_EXACT_COLOR_PAIR);
    pqd_surface(&trace,&surface,PQW_NO_EXACT_COLOR_PAIR);
    assert(trace.word[Q_STAGE]==D_SURFACE_PAIRS && trace.word[Q_EXACT_PAIRS]==0 &&
           trace.word[Q_ALPHA_MASK]==8 && trace.word[Q_ALPHA_CHOSEN]==-1);
    assert(pqw_select_surface(&surface,yes,true,dst,&invalid,COUNT,pairs)==PQW_OK);
    pqd_surface(&trace,&surface,PQW_OK);
    assert(trace.word[Q_EXACT_PAIRS]==2 && trace.word[Q_ALPHA_CHOSEN]==8);
    pqd_at(&trace,D_DATASPACE_CREATE);
    trace.word[Q_DS_CREATE]=0;
    trace.word[Q_STATUS]=PQW_BAD_LAYER_DATASPACE;
    trace.word[Q_CLEANUP]=D_CLEANUP_CONFIRMED;
    assert(trace.word[Q_STAGE]==D_DATASPACE_CREATE && trace.word[Q_DS_CREATE]==0 &&
           trace.word[Q_ALPHA_MASK]==8 && trace.word[Q_STATUS]==PQW_BAD_LAYER_DATASPACE);
    printf("WSI contract PASS: 16 gate combinations, strict extents/caps, 8 SDR/source guards, live/dead/dataspace epoch records\n");
    return 0;
}
