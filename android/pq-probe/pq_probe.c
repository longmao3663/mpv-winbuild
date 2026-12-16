/* Standalone WSI diagnostic. No decoder, HDR210, display setting changes or network. */
#ifdef __ANDROID__
#define VK_USE_PLATFORM_ANDROID_KHR
#include <android/native_window_jni.h>
#include <android/data_space.h>
#endif
#include "pq_pattern.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    VkBuffer handle;
    VkDeviceMemory memory;
    uint32_t *map;
} Buffer;
typedef struct {
    VkInstance instance;
    VkPhysicalDevice gpu;
    VkDevice dev;
    uint32_t family;
    VkQueue queue;
    VkCommandPool pool;
    VkFence fence;
    VkImage image;
    VkFormat format;
    VkExtent2D extent;
    Buffer upload;
    VkHdrMetadataEXT hdr;
    char report[16384];
    const char *failure;
#ifdef __ANDROID__
    ANativeWindow *window;
    VkSurfaceKHR surface;
    VkSwapchainKHR swap;
    VkSurfaceCapabilitiesKHR caps;
    VkSemaphore acquired;
    bool colorspace;
    bool metadata;
    uint32_t index;
#else
    VkDeviceMemory image_memory, rgba_memory;
    VkImage rgba;
    Buffer readback;
#endif
} Probe;

static void note(Probe *p, const char *fmt, ...) {
    size_t n = strlen(p->report);
    va_list args;
    va_start(args,fmt);
    vsnprintf(p->report+n, sizeof(p->report)-n, fmt,args);
    va_end(args);
}
#define NEED(cond,reason) do { if (!(cond)) { p->failure=(reason); return false; } } while (0)
#define CHECK(expr) do { VkResult result_ = (expr); if (result_ != VK_SUCCESS) { \
    note(p,"VkResult=%d at line %d\n",result_,__LINE__); \
    p->failure="VULKAN_CALL_FAILED"; return false; } } while (0)

static void destroy_buffer(Probe *p, Buffer *b) {
    if (b->map) vkUnmapMemory(p->dev,b->memory);
    if (b->handle) vkDestroyBuffer(p->dev,b->handle,NULL);
    if (b->memory) vkFreeMemory(p->dev,b->memory,NULL);
}
static void dispose(Probe *p) {
    if (p->dev) {
        vkDeviceWaitIdle(p->dev);
        if (p->pool) vkDestroyCommandPool(p->dev,p->pool,NULL);
        if (p->fence) vkDestroyFence(p->dev,p->fence,NULL);
        destroy_buffer(p,&p->upload);
#ifdef __ANDROID__
        if (p->acquired) vkDestroySemaphore(p->dev,p->acquired,NULL);
        if (p->swap) vkDestroySwapchainKHR(p->dev,p->swap,NULL);
#else
        destroy_buffer(p,&p->readback);
        if (p->rgba) vkDestroyImage(p->dev,p->rgba,NULL);
        if (p->rgba_memory) vkFreeMemory(p->dev,p->rgba_memory,NULL);
        if (p->image) vkDestroyImage(p->dev,p->image,NULL);
        if (p->image_memory) vkFreeMemory(p->dev,p->image_memory,NULL);
#endif
        vkDestroyDevice(p->dev,NULL);
    }
#ifdef __ANDROID__
    if (p->surface) vkDestroySurfaceKHR(p->instance,p->surface,NULL);
    if (p->window) ANativeWindow_release(p->window);
#endif
    if (p->instance) vkDestroyInstance(p->instance,NULL);
}

#ifdef __ANDROID__
/* Report missing prerequisites separately; don't infer PQ from the device name. */
static bool extensions(Probe *p, VkPhysicalDevice gpu, const char *const *names, bool *found, size_t len) {
    uint32_t n = 0;
    CHECK(gpu ? vkEnumerateDeviceExtensionProperties(gpu,NULL,&n,NULL) :
                vkEnumerateInstanceExtensionProperties(NULL,&n,NULL));
    NEED(n < 4096, "EXCESS_EXTENSION_COUNT");
    if (!n) return true;
    VkExtensionProperties *props = calloc(n,sizeof(*props));
    NEED(props, "OUT_OF_MEMORY");
    VkResult r = gpu ? vkEnumerateDeviceExtensionProperties(gpu,NULL,&n,props) :
                       vkEnumerateInstanceExtensionProperties(NULL,&n,props);
    if (r == VK_SUCCESS)
        for (size_t j=0;j<len;++j)
            for (uint32_t i=0;i<n;++i)
                if (strcmp(props[i].extensionName,names[j])==0) found[j]=true;
    free(props);
    CHECK(r);
    return true;
}
#endif

static bool init_instance(Probe *p) {
    VkApplicationInfo app = {.sType=VK_STRUCTURE_TYPE_APPLICATION_INFO,
        .pApplicationName="PQ Step Lab", .apiVersion=VK_API_VERSION_1_0};
    VkInstanceCreateInfo ci = {.sType=VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,.pApplicationInfo=&app};
#ifdef __ANDROID__
    const char *ext[] = {VK_KHR_SURFACE_EXTENSION_NAME,VK_KHR_ANDROID_SURFACE_EXTENSION_NAME,
                         VK_EXT_SWAPCHAIN_COLOR_SPACE_EXTENSION_NAME};
    bool has[3] = {false};
    if (!extensions(p,VK_NULL_HANDLE,ext,has,3)) return false;
    p->colorspace=has[2];
    note(p,"surface=%d Android=%d colorspace=%d\n",has[0],has[1],has[2]);
    NEED(has[0] && has[1],"NO_ANDROID_SURFACE");
    ci.enabledExtensionCount = has[2] ? 3 : 2;
    ci.ppEnabledExtensionNames = ext;
#endif
    CHECK(vkCreateInstance(&ci,NULL,&p->instance));
#ifdef __ANDROID__
    VkAndroidSurfaceCreateInfoKHR sci = {.sType=VK_STRUCTURE_TYPE_ANDROID_SURFACE_CREATE_INFO_KHR,
        .window=p->window};
    CHECK(vkCreateAndroidSurfaceKHR(p->instance,&sci,NULL,&p->surface));
#endif
    return true;
}

static bool pick_device(Probe *p, bool hdr_display, bool need_meta) {
    VkPhysicalDevice gpus[16];
    uint32_t count=16;
    CHECK(vkEnumeratePhysicalDevices(p->instance,&count,gpus));
    NEED(count, "NO_VULKAN_DEVICE");
#ifdef __ANDROID__
    const char *ext[] = {VK_KHR_SWAPCHAIN_EXTENSION_NAME,VK_EXT_HDR_METADATA_EXTENSION_NAME};
    const char *reason="NO_SWAPCHAIN";
#else
    (void)hdr_display; (void)need_meta;
    const char *reason="NO_GRAPHICS_QUEUE";
#endif
    for (uint32_t g=0;g<count;++g) {
        const VkPhysicalDevice gpu=gpus[g];
        VkPhysicalDeviceProperties props;
        vkGetPhysicalDeviceProperties(gpu,&props);
        note(p,"GPU %u: vendor=%04x device=%04x\n",g,props.vendorID,props.deviceID);
        VkQueueFamilyProperties qp[64];
        uint32_t nq=64, family=UINT32_MAX;
        vkGetPhysicalDeviceQueueFamilyProperties(gpu,&nq,qp);
        for (uint32_t i=0;i<nq;++i) {
            if (!qp[i].queueCount || !(qp[i].queueFlags & VK_QUEUE_GRAPHICS_BIT)) continue;
#ifdef __ANDROID__
            VkBool32 present=VK_FALSE;
            CHECK(vkGetPhysicalDeviceSurfaceSupportKHR(gpu,i,p->surface,&present));
            if (!present) continue;
#endif
            family=i;
            break;
        }
#ifdef __ANDROID__
        bool has[2]={false};
        if (!extensions(p,gpu,ext,has,2)) return false;
        note(p,"swapchain=%d metadata_supported=%d present_graphics=%d\n",has[0],has[1],family!=UINT32_MAX);
        /* Surface format queries require presentation support on this physical device. */
        if (family==UINT32_MAX) { reason="NO_PRESENT_QUEUE"; continue; }
        VkSurfaceFormatKHR pairs[256];
        uint32_t np=256;
        CHECK(vkGetPhysicalDeviceSurfaceFormatsKHR(gpu,p->surface,&np,pairs));
        VkFormat fmt=VK_FORMAT_UNDEFINED;
        for (uint32_t i=0;i<np;++i) {
            note(p,"  %d / %d%s\n",pairs[i].format,pairs[i].colorSpace,pq_format(pairs[i])?" PQ10":"");
            if (pq_format(pairs[i]) && (fmt==VK_FORMAT_UNDEFINED ||
                pairs[i].format==VK_FORMAT_A2B10G10R10_UNORM_PACK32)) fmt=pairs[i].format;
        }
        VkSurfaceCapabilitiesKHR caps;
        CHECK(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(gpu,p->surface,&caps));
        const bool usage=(caps.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_DST_BIT) &&
                         pq_composite_alpha(caps.supportedCompositeAlpha);
        note(p,"usage=0x%x alpha=0x%x\n",caps.supportedUsageFlags,caps.supportedCompositeAlpha);
        const char *why=pq_gate(p->colorspace,hdr_display,fmt!=VK_FORMAT_UNDEFINED,
                                family!=UINT32_MAX,usage,need_meta,has[1]);
        if (!has[0] || why) { reason = has[0] ? why : "NO_SWAPCHAIN"; continue; }
        if (p->gpu) continue; /* still enumerate every adapter's actual pairs */
        p->format=fmt;
        p->caps=caps;
        p->metadata=need_meta;
#else
        if (family==UINT32_MAX || p->gpu) continue;
        note(p,"offscreen=%s\n",props.deviceName);
#endif
        p->gpu=gpu;
        p->family=family;
    }
    NEED(p->gpu,reason);
    const float priority=1.0f;
    VkDeviceQueueCreateInfo qci={.sType=VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
        .queueFamilyIndex=p->family,.queueCount=1,.pQueuePriorities=&priority};
    VkDeviceCreateInfo devci={.sType=VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,.queueCreateInfoCount=1,
        .pQueueCreateInfos=&qci};
#ifdef __ANDROID__
    devci.enabledExtensionCount=need_meta?2:1;
    devci.ppEnabledExtensionNames=ext;
#endif
    CHECK(vkCreateDevice(p->gpu,&devci,NULL,&p->dev));
    vkGetDeviceQueue(p->dev,p->family,0,&p->queue);
    return true;
}

static bool allocate(Probe *p, VkMemoryRequirements req, VkMemoryPropertyFlags flags, VkDeviceMemory *mem) {
    VkPhysicalDeviceMemoryProperties props;
    vkGetPhysicalDeviceMemoryProperties(p->gpu,&props);
    for (uint32_t i=0;i<props.memoryTypeCount;++i) {
        if ((req.memoryTypeBits & (1u<<i)) && (props.memoryTypes[i].propertyFlags & flags)==flags) {
            VkMemoryAllocateInfo ai={.sType=VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
                .allocationSize=req.size,.memoryTypeIndex=i};
            CHECK(vkAllocateMemory(p->dev,&ai,NULL,mem));
            return true;
        }
    }
    NEED(false,"NO_SUITABLE_MEMORY");
}
static bool make_buffer(Probe *p, Buffer *b, VkBufferUsageFlags usage) {
    VkBufferCreateInfo ci={.sType=VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
        .size=(VkDeviceSize)p->extent.width*p->extent.height*4,.usage=usage,
        .sharingMode=VK_SHARING_MODE_EXCLUSIVE};
#ifndef __ANDROID__
    if (b==&p->readback) ci.size*=4;
#endif
    CHECK(vkCreateBuffer(p->dev,&ci,NULL,&b->handle));
    VkMemoryRequirements req;
    vkGetBufferMemoryRequirements(p->dev,b->handle,&req);
    if (!allocate(p,req,VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                  &b->memory)) return false;
    CHECK(vkBindBufferMemory(p->dev,b->handle,b->memory,0));
    void *addr=NULL;
    CHECK(vkMapMemory(p->dev,b->memory,0,VK_WHOLE_SIZE,0,&addr));
    b->map=addr;
    return true;
}

#ifdef __ANDROID__
static bool make_surface_target(Probe *p) {
    const VkSurfaceCapabilitiesKHR *caps=&p->caps;
    p->extent=caps->currentExtent;
    if (p->extent.width==UINT32_MAX) {
        p->extent.width=(uint32_t)ANativeWindow_getWidth(p->window);
        p->extent.height=(uint32_t)ANativeWindow_getHeight(p->window);
    }
    const uint32_t w=p->extent.width,h=p->extent.height;
    /* We draw in logical screen order and do not rotate chart pixels ourselves. */
    NEED(caps->supportedTransforms & VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR, "NO_IDENTITY_TRANSFORM");
    NEED(valid_size(w,h) && w>=caps->minImageExtent.width && w<=caps->maxImageExtent.width &&
         h>=caps->minImageExtent.height && h<=caps->maxImageExtent.height,"BAD_SURFACE_EXTENT");
    uint32_t count=caps->minImageCount+1;
    if (caps->maxImageCount && count>caps->maxImageCount) count=caps->maxImageCount;
    const VkCompositeAlphaFlagBitsKHR alpha=pq_composite_alpha(caps->supportedCompositeAlpha);
    NEED(alpha,"NO_COMPOSITE_ALPHA");
    VkSwapchainCreateInfoKHR ci={.sType=VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR,
        .surface=p->surface,.minImageCount=count,.imageFormat=p->format,
        .imageColorSpace=VK_COLOR_SPACE_HDR10_ST2084_EXT,.imageExtent=p->extent,
        .imageArrayLayers=1,.imageUsage=VK_IMAGE_USAGE_TRANSFER_DST_BIT,
        .imageSharingMode=VK_SHARING_MODE_EXCLUSIVE,.preTransform=VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR,
        .compositeAlpha=alpha,.presentMode=VK_PRESENT_MODE_FIFO_KHR,
        .clipped=VK_TRUE};
    CHECK(vkCreateSwapchainKHR(p->dev,&ci,NULL,&p->swap));
    /* WSI must establish the right producer dataspace. Do not force a tag after the fact. */
    const int32_t ds=ANativeWindow_getBuffersDataSpace(p->window);
    note(p,"target=%ux%u fmt=%d PQ ds=%d expected=%d\n",w,h,p->format,ds,ADATASPACE_BT2020_PQ);
    NEED(ds==ADATASPACE_BT2020_PQ,"PQ_DATASPACE_NOT_CONFIRMED");
    VkImage images[32];
    count=32;
    CHECK(vkGetSwapchainImagesKHR(p->dev,p->swap,&count,images));
    VkSemaphoreCreateInfo si={.sType=VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    CHECK(vkCreateSemaphore(p->dev,&si,NULL,&p->acquired));
    CHECK(vkAcquireNextImageKHR(p->dev,p->swap,1000000000ULL,p->acquired,VK_NULL_HANDLE,&p->index));
    NEED(p->index<count,"BAD_IMAGE_INDEX");
    p->image=images[p->index];
    return true;
}
#else
static bool make_image(Probe *p, VkImage *image, VkDeviceMemory *memory, VkFormat format) {
    VkImageCreateInfo ci={.sType=VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
        .imageType=VK_IMAGE_TYPE_2D,.format=format,.extent={p->extent.width,p->extent.height,1},
        .mipLevels=1,.arrayLayers=1,.samples=VK_SAMPLE_COUNT_1_BIT,.tiling=VK_IMAGE_TILING_OPTIMAL,
        .usage=VK_IMAGE_USAGE_TRANSFER_SRC_BIT|VK_IMAGE_USAGE_TRANSFER_DST_BIT,
        .sharingMode=VK_SHARING_MODE_EXCLUSIVE,.initialLayout=VK_IMAGE_LAYOUT_UNDEFINED};
    CHECK(vkCreateImage(p->dev,&ci,NULL,image));
    VkMemoryRequirements req;
    vkGetImageMemoryRequirements(p->dev,*image,&req);
    if (!allocate(p,req,VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,memory)) return false;
    CHECK(vkBindImageMemory(p->dev,*image,*memory,0));
    return true;
}
#endif

static void transition(VkCommandBuffer cmd, VkImage image, VkImageLayout from, VkImageLayout to) {
    VkImageMemoryBarrier b={.sType=VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .srcAccessMask=from==VK_IMAGE_LAYOUT_UNDEFINED ? 0 : VK_ACCESS_TRANSFER_WRITE_BIT,
        .dstAccessMask=to==VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL ? VK_ACCESS_TRANSFER_WRITE_BIT :
            to==VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL ? VK_ACCESS_TRANSFER_READ_BIT : 0,
        .oldLayout=from,.newLayout=to,.srcQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED,.image=image,
        .subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1}};
    vkCmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_TRANSFER_BIT,
        to==VK_IMAGE_LAYOUT_PRESENT_SRC_KHR ? VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT : VK_PIPELINE_STAGE_TRANSFER_BIT,
        0,0,NULL,0,NULL,1,&b);
}

static bool submit(Probe *p) {
    const uint32_t w=p->extent.width,h=p->extent.height;
    NEED(valid_size(w,h),"SIZE_LIMIT");
    if (!make_buffer(p,&p->upload,VK_BUFFER_USAGE_TRANSFER_SRC_BIT)) return false;
    NEED(fill_chart(p->upload.map,w,h,p->format,&p->hdr),"CHART_GOLDEN_MISMATCH");
    note(p,"chart MaxRGB CLL/FALL=%.3f/%.3f nit\n",p->hdr.maxContentLightLevel,p->hdr.maxFrameAverageLightLevel);
#ifndef __ANDROID__
    VkFormatProperties input,output;
    vkGetPhysicalDeviceFormatProperties(p->gpu,p->format,&input);
    vkGetPhysicalDeviceFormatProperties(p->gpu,VK_FORMAT_R32G32B32A32_SFLOAT,&output);
    NEED((input.optimalTilingFeatures&VK_FORMAT_FEATURE_BLIT_SRC_BIT) &&
         (output.optimalTilingFeatures&VK_FORMAT_FEATURE_BLIT_DST_BIT),"NO_OFFSCREEN_BLIT");
    if (!make_image(p,&p->image,&p->image_memory,p->format) ||
        !make_image(p,&p->rgba,&p->rgba_memory,VK_FORMAT_R32G32B32A32_SFLOAT) ||
        !make_buffer(p,&p->readback,VK_BUFFER_USAGE_TRANSFER_DST_BIT)) return false;
#endif
    VkCommandPoolCreateInfo ci={.sType=VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
        .queueFamilyIndex=p->family};
    CHECK(vkCreateCommandPool(p->dev,&ci,NULL,&p->pool));
    VkCommandBuffer cmd;
    VkCommandBufferAllocateInfo ai={.sType=VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
        .commandPool=p->pool,.level=VK_COMMAND_BUFFER_LEVEL_PRIMARY,.commandBufferCount=1};
    CHECK(vkAllocateCommandBuffers(p->dev,&ai,&cmd));
    VkCommandBufferBeginInfo bi={.sType=VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
        .flags=VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
    CHECK(vkBeginCommandBuffer(cmd,&bi));
    VkBufferImageCopy region={.imageSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1},.imageExtent={w,h,1}};
    transition(cmd,p->image,VK_IMAGE_LAYOUT_UNDEFINED,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    vkCmdCopyBufferToImage(cmd,p->upload.handle,p->image,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,1,&region);
#ifdef __ANDROID__
    transition(cmd,p->image,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,VK_IMAGE_LAYOUT_PRESENT_SRC_KHR);
#else
    /* Decode to a dissimilar GPU format before readback: a raw copy cannot catch R/B swaps. */
    transition(cmd,p->image,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    transition(cmd,p->rgba,VK_IMAGE_LAYOUT_UNDEFINED,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    VkImageBlit blit={.srcSubresource=region.imageSubresource,.dstSubresource=region.imageSubresource,
        .srcOffsets={{0,0,0},{(int32_t)w,(int32_t)h,1}},
        .dstOffsets={{0,0,0},{(int32_t)w,(int32_t)h,1}}};
    vkCmdBlitImage(cmd,p->image,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,p->rgba,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                   1,&blit,VK_FILTER_NEAREST);
    transition(cmd,p->rgba,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    vkCmdCopyImageToBuffer(cmd,p->rgba,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,p->readback.handle,1,&region);
    VkMemoryBarrier sync={.sType=VK_STRUCTURE_TYPE_MEMORY_BARRIER,
        .srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT,.dstAccessMask=VK_ACCESS_HOST_READ_BIT};
    vkCmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_HOST_BIT,0,1,&sync,0,NULL,0,NULL);
#endif
    CHECK(vkEndCommandBuffer(cmd));
    VkFenceCreateInfo fi={.sType=VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    CHECK(vkCreateFence(p->dev,&fi,NULL,&p->fence));
    VkSubmitInfo si={.sType=VK_STRUCTURE_TYPE_SUBMIT_INFO,.commandBufferCount=1,.pCommandBuffers=&cmd};
#ifdef __ANDROID__
    const VkPipelineStageFlags wait_stage=VK_PIPELINE_STAGE_TRANSFER_BIT;
    si.waitSemaphoreCount=1;
    si.pWaitSemaphores=&p->acquired;
    si.pWaitDstStageMask=&wait_stage;
#endif
    CHECK(vkQueueSubmit(p->queue,1,&si,p->fence));
    CHECK(vkWaitForFences(p->dev,1,&p->fence,VK_TRUE,2000000000ULL));
    return true;
}

#ifdef __ANDROID__
static bool present(Probe *p) {
    NEED(ANativeWindow_getBuffersDataSpace(p->window)==ADATASPACE_BT2020_PQ,
         "DATASPACE_CHANGED_BEFORE_PRESENT");
    if (p->metadata) {
        PFN_vkSetHdrMetadataEXT set=(PFN_vkSetHdrMetadataEXT)vkGetDeviceProcAddr(p->dev,"vkSetHdrMetadataEXT");
        NEED(set,"MISSING_METADATA_ENTRYPOINT");
        set(p->dev,1,&p->swap,&p->hdr);
        note(p,"vkSetHdrMetadataEXT called (delivery unverified)\n");
    } else note(p,"metadata not sent\n");
    VkPresentInfoKHR pi={.sType=VK_STRUCTURE_TYPE_PRESENT_INFO_KHR,
        .swapchainCount=1,.pSwapchains=&p->swap,.pImageIndices=&p->index};
    CHECK(vkQueuePresentKHR(p->queue,&pi));
    const int32_t ds=ANativeWindow_getBuffersDataSpace(p->window);
    note(p,"vkQueuePresentKHR=SUCCESS; dataspace after=%d\n",ds);
    NEED(ds==ADATASPACE_BT2020_PQ,"DATASPACE_CHANGED_AFTER_PRESENT");
    return true;
}

JNIEXPORT jlong JNICALL Java_dev_hdr210_pqprobe_ProbeActivity_createProbe(JNIEnv *env,jclass cls) {
    (void)env; (void)cls;
    return (jlong)(uintptr_t)calloc(1,sizeof(Probe));
}
JNIEXPORT jstring JNICALL Java_dev_hdr210_pqprobe_ProbeActivity_showProbe(
        JNIEnv *env,jclass cls,jlong handle,jobject surface,jboolean display,jboolean meta) {
    (void)cls;
    Probe *p=(Probe *)(uintptr_t)handle;
    if (!p || p->window || !surface) return (*env)->NewStringUTF(env,"STOP INVALID_SESSION");
    p->window=ANativeWindow_fromSurface(env,surface);
    const bool ok=p->window && init_instance(p) && pick_device(p,display,meta) &&
        make_surface_target(p) && submit(p) && present(p);
    char result[sizeof(p->report)+128];
    snprintf(result,sizeof(result),"%s%s\n%s",ok ? "PQ_PRESENT_SUBMITTED" : "STOP ",
        ok ? "" : (p->failure ? p->failure : "INVALID_SURFACE"),p->report);
    return (*env)->NewStringUTF(env,result);
}
JNIEXPORT void JNICALL Java_dev_hdr210_pqprobe_ProbeActivity_freeProbe(JNIEnv *env,jclass cls,jlong handle) {
    (void)env; (void)cls;
    Probe *p=(Probe *)(uintptr_t)handle;
    if (p) { dispose(p); free(p); }
}
#else
static bool verify(Probe *p) {
    const unsigned w=p->extent.width,h=p->extent.height;
    const float *rgba=(const float *)p->readback.map;
    unsigned rgb_pixels=0, rb_mismatch=0;
    for (unsigned y=0;y<h;++y) for (unsigned x=0;x<w;++x) {
        unsigned expected[3]={0};
        for (unsigned i=0;i<9;++i) {
            const unsigned x0=w*(1+i%3)/4-(w/8)/2,y0=h*(1+i/3)/4-(h/8)/2;
            if (x>=x0 && x<x0+w/8 && y>=y0 && y<y0+h/8) {
                for (unsigned j=0;j<3;++j) expected[j]=chart_golden[i];
            }
        }
        for (unsigned i=0;i<3;++i) {
            const unsigned x0=w*(1+i)/4-(w/16)/2;
            if (x>=x0 && x<x0+w/16 && y>=h*7/8 && y<h*7/8+h/16) {
                for (unsigned j=0;j<3;++j) expected[j]=rgb_codes[i][j];
                ++rgb_pixels;
            }
        }
        const float *pixel=rgba+4*(y*w+x);
        for (unsigned c=0;c<3;++c) {
            NEED(isfinite(pixel[c]) && fabs((double)pixel[c]*1023-expected[c])<0.01,
                 "GPU_CHANNEL_CODE_MISMATCH");
        }
        NEED(pixel[3]==1.0f,"GPU_ALPHA_MISMATCH");
        if (fabs((double)pixel[0]*1023-expected[2])>0.5) ++rb_mismatch;
    }
    NEED(rgb_pixels && rb_mismatch==rgb_pixels,"SWAP_NEGATIVE_NOT_SENSITIVE");
    note(p,"PASS format=%d %ux%u RGBA32F verified=%u pixels, R/B-swap negative=%u pixels\n",
         p->format,w,h,w*h,rb_mismatch);
    return true;
}
int main(void) {
    const VkFormat formats[]={VK_FORMAT_A2B10G10R10_UNORM_PACK32,VK_FORMAT_A2R10G10B10_UNORM_PACK32};
    for (unsigned i=0;i<2;++i) {
        Probe state={.format=formats[i],.extent={321,187}};
        bool ok=init_instance(&state) && pick_device(&state,false,false) && submit(&state) && verify(&state);
        dispose(&state);
        fputs(state.report,stdout);
        if (!ok) { fprintf(stderr,"ERROR: %s\n",state.failure); return 1; }
    }
    return 0;
}
#endif
