/* Exercise the actual swapchain setup and present branches, with fake platform calls.
 * This is NOT an Android device test or a Vulkan presentation test. */
#define __ANDROID__ 1
#include "../pq_probe.c"
#include <assert.h>

static ANativeWindow window;
static int acquired, set_count, queued;
static bool have_entrypoint, change_ds;
static VkResult create_result, present_result;
static VkFormat expected_fmt;
#define HANDLE(type,n) ((type)(uintptr_t)(n))
static Probe fresh(void) {
    acquired=set_count=queued=0;
    have_entrypoint=true;
    change_ds=false;
    create_result=present_result=VK_SUCCESS;
    expected_fmt=VK_FORMAT_A2B10G10R10_UNORM_PACK32;
    window.dataspace=ADATASPACE_BT2020_PQ;
    return (Probe){.window=&window,.format=expected_fmt,.metadata=true,
        .caps={.minImageCount=2,.maxImageCount=3,.currentExtent={UINT32_MAX,UINT32_MAX},
            .minImageExtent={32,32},.maxImageExtent={4096,4096},
            .supportedTransforms=VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR,
            .currentTransform=VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR,
            .supportedCompositeAlpha=VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR},
        .hdr={.sType=VK_STRUCTURE_TYPE_HDR_METADATA_EXT,.maxLuminance=1000}};
}

VkResult vkCreateSwapchainKHR(VkDevice dev,const VkSwapchainCreateInfoKHR *ci,
                             const VkAllocationCallbacks *alloc,VkSwapchainKHR *swap) {
    (void)dev; (void)alloc;
    assert(ci->imageFormat==expected_fmt && ci->imageColorSpace==VK_COLOR_SPACE_HDR10_ST2084_EXT);
    assert(ci->minImageCount==3 && ci->imageExtent.width==321 && ci->imageExtent.height==187);
    assert(ci->compositeAlpha==VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR);
    assert(ci->imageUsage==VK_IMAGE_USAGE_TRANSFER_DST_BIT && ci->presentMode==VK_PRESENT_MODE_FIFO_KHR);
    if (create_result==VK_SUCCESS) *swap=HANDLE(VkSwapchainKHR,1);
    return create_result;
}
VkResult vkGetSwapchainImagesKHR(VkDevice d,VkSwapchainKHR s,uint32_t *n,VkImage *im) {
    (void)d; (void)s;
    assert(*n>=3); *n=3; im[1]=HANDLE(VkImage,9); return VK_SUCCESS;
}
VkResult vkCreateSemaphore(VkDevice d,const VkSemaphoreCreateInfo *ci,const VkAllocationCallbacks *a,VkSemaphore *sem) {
    (void)d; (void)ci; (void)a;
    *sem=HANDLE(VkSemaphore,2); return VK_SUCCESS;
}
VkResult vkAcquireNextImageKHR(VkDevice d,VkSwapchainKHR s,uint64_t timeout,VkSemaphore sem,VkFence f,uint32_t *index) {
    (void)d;(void)s;(void)sem;(void)f;
    assert(timeout != UINT64_MAX);
    ++acquired; *index=1; return VK_SUCCESS;
}
static void VKAPI_CALL set_metadata(VkDevice d,uint32_t n,const VkSwapchainKHR *chain,const VkHdrMetadataEXT *md) {
    (void)d;
    assert(n==1 && chain[0]==HANDLE(VkSwapchainKHR,1) && md[0].sType==VK_STRUCTURE_TYPE_HDR_METADATA_EXT);
    assert(md[0].maxLuminance==1000 && !queued);
    ++set_count;
}
PFN_vkVoidFunction vkGetDeviceProcAddr(VkDevice d,const char *name) {
    (void)d;
    assert(!strcmp(name,"vkSetHdrMetadataEXT"));
    return have_entrypoint ? (PFN_vkVoidFunction)set_metadata : NULL;
}
VkResult vkQueuePresentKHR(VkQueue q,const VkPresentInfoKHR *pi) {
    (void)q;
    assert(acquired==1 && pi->swapchainCount==1 && *pi->pImageIndices==1);
    ++queued;
    if (change_ds) window.dataspace=0;
    return present_result;
}
int main(void) {
    Probe p=fresh();
    assert(make_surface_target(&p) && present(&p) && set_count==1 && queued==1);
    p=fresh(); p.metadata=false; expected_fmt=p.format=VK_FORMAT_A2R10G10B10_UNORM_PACK32;
    assert(make_surface_target(&p) && present(&p) && !set_count && queued==1);
    p=fresh(); window.dataspace=0;
    assert(!make_surface_target(&p) && !acquired && !queued && !set_count);
    p=fresh(); create_result=VK_ERROR_INITIALIZATION_FAILED;
    assert(!make_surface_target(&p) && !queued && !acquired);
    p=fresh(); p.caps.supportedTransforms=VK_SURFACE_TRANSFORM_ROTATE_90_BIT_KHR;
    assert(!make_surface_target(&p) && !queued && !acquired);
    p=fresh(); p.caps.currentExtent.width=0;
    assert(!make_surface_target(&p) && !queued);
    p=fresh(); assert(make_surface_target(&p)); window.dataspace=-22;
    assert(!present(&p) && !queued && !set_count);
    p=fresh(); assert(make_surface_target(&p)); have_entrypoint=false;
    assert(!present(&p) && !queued && !set_count);
    p=fresh(); assert(make_surface_target(&p)); change_ds=true;
    assert(!present(&p) && queued==1 && !strcmp(p.failure,"DATASPACE_CHANGED_AFTER_PRESENT"));
    p=fresh(); assert(make_surface_target(&p)); present_result=VK_ERROR_OUT_OF_DATE_KHR;
    assert(!present(&p) && queued==1);
    p=fresh(); assert(make_surface_target(&p)); present_result=VK_SUBOPTIMAL_KHR;
    assert(!present(&p) && queued==1);
    puts("WSI control mocks PASS: 11 cases; not an Android window measurement");
    return 0;
}
VkResult vkCreateAndroidSurfaceKHR(VkInstance i, const VkAndroidSurfaceCreateInfoKHR *ci,
                                   const VkAllocationCallbacks *a, VkSurfaceKHR *s) {
    (void)i; (void)ci; (void)a; (void)s;
    return VK_ERROR_EXTENSION_NOT_PRESENT;
}
