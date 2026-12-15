#define VK_USE_PLATFORM_ANDROID_KHR
#include <vulkan/vulkan.h>
#include <android/native_window_jni.h>
#include <dlfcn.h>
#include <jni.h>
#include <stdbool.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct { char *s; size_t n; bool failed; } Json;
enum { CAP = 256*1024 };
static void add(Json *j,const char *fmt,...) {
    if(j->failed) return;
    va_list ap; va_start(ap,fmt);
    int n=vsnprintf(j->s+j->n,CAP-j->n,fmt,ap);
    va_end(ap);
    if(n<0 || (size_t)n>=CAP-j->n) j->failed=true; else j->n+=(size_t)n;
}
static void str(Json *j,const char *p) {
    add(j,"\"");
    for(;*p;p++) {
        unsigned c=(unsigned char)*p;
        if(c=='"' || c=='\\') add(j,"\\%c",c);
        else if(c<32 || c>=127) add(j,"\\u%04x",c);
        else add(j,"%c",c);
    }
    add(j,"\"");
}
static bool has(const VkExtensionProperties *a,uint32_t n,const char *key) {
    for(uint32_t i=0;i<n;i++) if(!strcmp(a[i].extensionName,key)) return true;
    return false;
}
static const char *status(bool queried,bool supported) {
    return !queried?"unknown":supported?"advertised":"unsupported";
}
#define B(x) ((x)?"true":"false")
#define LOAD(x) PFN_vk##x x=(PFN_vk##x)g(in,"vk"#x)
#define ACTUAL "\"actual\":{\"device_created\":\"not_tested\",\"swapchain\":\"not_tested\",\"gpu_submit\":\"not_tested\",\"present\":\"not_tested\",\"ahb_import\":\"not_tested\"}"
typedef struct { const char *role; VkFormat fmt; VkImageType type; VkImageUsageFlags use; VkFormatFeatureFlags need; unsigned w,h; } Img;
#define S VK_IMAGE_USAGE_SAMPLED_BIT
#define D VK_IMAGE_USAGE_TRANSFER_DST_BIT
#define T VK_IMAGE_USAGE_TRANSFER_SRC_BIT
#define C VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT
#define FS VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT
#define FTD VK_FORMAT_FEATURE_TRANSFER_DST_BIT
#define FTS VK_FORMAT_FEATURE_TRANSFER_SRC_BIT
#define FC VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT
static const Img images[]={
    {"y_upload",VK_FORMAT_R16_UNORM,VK_IMAGE_TYPE_2D,S|D,FS|FTD,1920,640},
    {"uv_upload",VK_FORMAT_R16G16_UNORM,VK_IMAGE_TYPE_2D,S|D,FS|FTD,960,320},
    {"lut_linear",VK_FORMAT_R16_UNORM,VK_IMAGE_TYPE_2D,S|D,FS|FTD|VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT,1024,1},
    {"motion",VK_FORMAT_R16_UNORM,VK_IMAGE_TYPE_2D,C|S|T,FC|FS|FTS,64,36},
    {"rgb_linear",VK_FORMAT_R16G16B16A16_SFLOAT,VK_IMAGE_TYPE_2D,C|S|T,FC|FS|FTS,1920,640},
    {"rgb_output",VK_FORMAT_R16G16B16A16_UNORM,VK_IMAGE_TYPE_2D,C|S|T,FC|FS|FTS,1920,640},
    {"history",VK_FORMAT_R16G16B16A16_SFLOAT,VK_IMAGE_TYPE_2D,S|D,FS|FTD,64,36},
    {"rg_coefficients_0",VK_FORMAT_R32G32_SFLOAT,VK_IMAGE_TYPE_2D,S|D,FS|FTD,8,1024},
    {"rg_coefficients_1",VK_FORMAT_R32G32_SFLOAT,VK_IMAGE_TYPE_2D,S|D,FS|FTD,4,576},
    {"rg_coefficients_2",VK_FORMAT_R32G32_SFLOAT,VK_IMAGE_TYPE_2D,S|D,FS|FTD,64,64},
    {"rg_coefficients_3",VK_FORMAT_R32G32_SFLOAT,VK_IMAGE_TYPE_2D,S|D,FS|FTD,64,36},
    {"rgba_coefficients_x",VK_FORMAT_R32G32B32A32_SFLOAT,VK_IMAGE_TYPE_2D,S|D,FS|FTD,8,480},
    {"rgba_coefficients_y",VK_FORMAT_R32G32B32A32_SFLOAT,VK_IMAGE_TYPE_2D,S|D,FS|FTD,8,160},
    {"tv2_histogram",VK_FORMAT_R32_UINT,VK_IMAGE_TYPE_1D,VK_IMAGE_USAGE_STORAGE_BIT|T|D,
     VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT|VK_FORMAT_FEATURE_STORAGE_IMAGE_ATOMIC_BIT|FTS|FTD,293,1}
};
static void device(Json *j,PFN_vkGetInstanceProcAddr g,VkInstance in,VkPhysicalDevice d,VkSurfaceKHR surf,
                   uint32_t api,bool extSurf,bool khrSurf,bool caps2) {
    LOAD(GetPhysicalDeviceProperties); LOAD(GetPhysicalDeviceFeatures); LOAD(GetPhysicalDeviceFeatures2);
    LOAD(GetPhysicalDeviceProperties2); LOAD(EnumerateDeviceExtensionProperties);
    LOAD(GetPhysicalDeviceMemoryProperties); LOAD(GetPhysicalDeviceQueueFamilyProperties);
    LOAD(GetPhysicalDeviceSurfaceSupportKHR); LOAD(GetPhysicalDeviceSurfaceCapabilitiesKHR);
    LOAD(GetPhysicalDeviceSurfaceFormatsKHR); LOAD(GetPhysicalDeviceSurfacePresentModesKHR);
    LOAD(GetPhysicalDeviceFormatProperties); LOAD(GetPhysicalDeviceImageFormatProperties);
    LOAD(GetPhysicalDeviceImageFormatProperties2); LOAD(GetPhysicalDeviceExternalSemaphoreProperties);
    VkPhysicalDeviceProperties p={0}; VkPhysicalDeviceFeatures ft={0};
    GetPhysicalDeviceProperties(d,&p); GetPhysicalDeviceFeatures(d,&ft);
    VkExtensionProperties ex[512]; uint32_t en=512;
    VkResult er=EnumerateDeviceExtensionProperties(d,NULL,&en,ex);
    if(er!=VK_SUCCESS) en=0;
    bool em=has(ex,en,"VK_EXT_swapchain_maintenance1"), km=has(ex,en,"VK_KHR_swapchain_maintenance1");
    bool sw=has(ex,en,VK_KHR_SWAPCHAIN_EXTENSION_NAME);
    bool ah=has(ex,en,"VK_ANDROID_external_memory_android_hardware_buffer");
    VkPhysicalDeviceSwapchainMaintenance1FeaturesEXT m={.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SWAPCHAIN_MAINTENANCE_1_FEATURES_EXT};
    bool mq=(em||km)&&GetPhysicalDeviceFeatures2&&api>=VK_API_VERSION_1_1;
    if(mq) {
        VkPhysicalDeviceFeatures2 f={.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2,.pNext=&m};
        GetPhysicalDeviceFeatures2(d,&f);
    }
    add(j,"{\"name\":"); str(j,p.deviceName);
    add(j,",\"api\":%u,\"driver_version_raw\":%u,\"vendor_id\":%u,\"device_id\":%u,\"device_type\":%u,\"extensions_vk_result\":%d",
        p.apiVersion,p.driverVersion,p.vendorID,p.deviceID,p.deviceType,er);
    if(GetPhysicalDeviceProperties2&&api>=VK_API_VERSION_1_1&&
       (p.apiVersion>=VK_API_VERSION_1_2 || has(ex,en,"VK_KHR_driver_properties"))) {
        VkPhysicalDeviceDriverProperties dr={.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES};
        VkPhysicalDeviceProperties2 p2={.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2,.pNext=&dr};
        GetPhysicalDeviceProperties2(d,&p2);
        add(j,",\"driver_name\":"); str(j,dr.driverName);
    }
    const VkPhysicalDeviceLimits *l=&p.limits;
    bool p4=l->maxComputeWorkGroupInvocations>=512&&l->maxComputeWorkGroupSize[0]>=16&&
        l->maxComputeWorkGroupSize[1]>=32&&l->maxComputeWorkGroupSize[2]>=1&&
        l->maxComputeSharedMemorySize>=9376&&l->maxComputeWorkGroupCount[0]>=15&&
        l->maxComputeWorkGroupCount[1]>=5&&l->maxComputeWorkGroupCount[2]>=1;
    add(j,",\"p4_advertised\":%s,\"limits\":{\"invocations\":%u,\"size\":[%u,%u,%u],\"count\":[%u,%u,%u],\"shared_bytes\":%u},"
        "\"shader_float64\":%s,\"storage_image_extended_formats\":%s",
        B(p4),l->maxComputeWorkGroupInvocations,l->maxComputeWorkGroupSize[0],l->maxComputeWorkGroupSize[1],
        l->maxComputeWorkGroupSize[2],l->maxComputeWorkGroupCount[0],l->maxComputeWorkGroupCount[1],
        l->maxComputeWorkGroupCount[2],l->maxComputeSharedMemorySize,B(ft.shaderFloat64),B(ft.shaderStorageImageExtendedFormats));
    VkPhysicalDeviceMemoryProperties mem={0}; GetPhysicalDeviceMemoryProperties(d,&mem);
    bool hc=false; add(j,",\"heaps\":[");
    for(uint32_t i=0;i<mem.memoryHeapCount;i++) add(j,"%s{\"bytes\":%llu,\"flags\":%u}",i?",":"",
        (unsigned long long)mem.memoryHeaps[i].size,mem.memoryHeaps[i].flags);
    add(j,"],\"memory_types\":[");
    for(uint32_t i=0;i<mem.memoryTypeCount;i++) {
        VkMemoryPropertyFlags f=mem.memoryTypes[i].propertyFlags;
        hc|=(f&(VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT))==
             (VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        add(j,"%s{\"heap\":%u,\"flags\":%u}",i?",":"",mem.memoryTypes[i].heapIndex,f);
    }
    bool gc=false,gcp=false; uint32_t qn=0; GetPhysicalDeviceQueueFamilyProperties(d,&qn,NULL);
    VkQueueFamilyProperties q[128]; if(qn>128) qn=128;
    GetPhysicalDeviceQueueFamilyProperties(d,&qn,q);
    add(j,"],\"host_visible_coherent\":%s,\"queues\":[",B(hc));
    for(uint32_t i=0;i<qn;i++) {
        VkBool32 pr=0;
        bool qgc=q[i].queueCount&&(q[i].queueFlags&(VK_QUEUE_GRAPHICS_BIT|VK_QUEUE_COMPUTE_BIT))==
            (VK_QUEUE_GRAPHICS_BIT|VK_QUEUE_COMPUTE_BIT);
        gc|=qgc;
        add(j,"%s{\"flags\":%u,\"count\":%u",i?",":"",q[i].queueFlags,q[i].queueCount);
        if(surf&&GetPhysicalDeviceSurfaceSupportKHR) {
            VkResult r=GetPhysicalDeviceSurfaceSupportKHR(d,i,surf,&pr);
            gcp|=qgc&&r==VK_SUCCESS&&pr;
            add(j,",\"present_vk_result\":%d,\"present\":%s",r,B(r==VK_SUCCESS&&pr));
        }
        add(j,"}");
    }
    add(j,"],\"formats\":["); bool all=true;
    for(size_t i=0;i<sizeof images/sizeof images[0];i++) {
        const Img *a=&images[i]; VkFormatProperties f={0}; VkImageFormatProperties v={0};
        GetPhysicalDeviceFormatProperties(d,a->fmt,&f);
        VkResult r=GetPhysicalDeviceImageFormatProperties(d,a->fmt,a->type,VK_IMAGE_TILING_OPTIMAL,a->use,0,&v);
        bool ok=r==VK_SUCCESS&&(f.optimalTilingFeatures&a->need)==a->need&&
            v.maxExtent.width>=a->w&&v.maxExtent.height>=a->h&&(v.sampleCounts&VK_SAMPLE_COUNT_1_BIT);
        all&=ok;
        add(j,"%s{\"role\":\"%s\",\"format\":%d,\"image_type\":%d,\"usage\":%u,\"optimal_features\":%u,\"required_features\":%u,"
            "\"required_extent\":[%u,%u],\"vk_result\":%d,\"max_extent\":[%u,%u,%u],\"advertised\":%s}",
            i?",":"",a->role,a->fmt,a->type,a->use,f.optimalTilingFeatures,a->need,a->w,a->h,r,
            v.maxExtent.width,v.maxExtent.height,v.maxExtent.depth,B(ok));
    }
    bool off=api>=VK_API_VERSION_1_2&&p.apiVersion>=VK_API_VERSION_1_2&&p4&&hc&&gc&&all&&l->maxUniformBufferRange>=3584;
    add(j,"],\"max_uniform_buffer_range\":%u",l->maxUniformBufferRange);
    add(j,",\"offscreen_candidate\":\"%s\",\"wsi\":{\"EXT_surface_maintenance1\":%s,\"KHR_surface_maintenance1\":%s,"
        "\"EXT_swapchain_maintenance1\":%s,\"KHR_swapchain_maintenance1\":%s,\"swapchain\":%s,"
        "\"maintenance1_feature\":%s,\"same_graphics_compute_present_family\":%s",
        status(true,off),B(extSurf),B(khrSurf),B(em),B(km),B(sw),mq?B(m.swapchainMaintenance1):"null",B(gcp));
    bool sq=surf&&GetPhysicalDeviceSurfaceCapabilitiesKHR&&GetPhysicalDeviceSurfaceFormatsKHR&&GetPhysicalDeviceSurfacePresentModesKHR;
    bool wsi=false;
    if(sq) {
        VkSurfaceCapabilitiesKHR c={0};
        VkResult cr=GetPhysicalDeviceSurfaceCapabilitiesKHR(d,surf,&c);
        uint32_t fn=128; VkSurfaceFormatKHR f[128];
        VkResult fr=GetPhysicalDeviceSurfaceFormatsKHR(d,surf,&fn,f);
        uint32_t pn=32; VkPresentModeKHR modes[32];
        VkResult mr=GetPhysicalDeviceSurfacePresentModesKHR(d,surf,&pn,modes);
        bool pair=false,fifo=false;
        add(j,",\"capabilities_vk_result\":%d,\"formats_vk_result\":%d,\"present_modes_vk_result\":%d,"
            "\"current_extent\":[%u,%u],\"min_extent\":[%u,%u],\"max_extent\":[%u,%u],\"transforms\":%u,"
            "\"current_transform\":%u,\"usage\":%u,\"composite_alpha\":%u,\"formats\":[",
            cr,fr,mr,c.currentExtent.width,c.currentExtent.height,c.minImageExtent.width,c.minImageExtent.height,
            c.maxImageExtent.width,c.maxImageExtent.height,c.supportedTransforms,c.currentTransform,
            c.supportedUsageFlags,c.supportedCompositeAlpha);
        if(fr==VK_SUCCESS) for(uint32_t i=0;i<fn;i++) {
            VkFormat x=f[i].format;
            pair|=f[i].colorSpace==VK_COLOR_SPACE_SRGB_NONLINEAR_KHR&&
                (x==VK_FORMAT_R8G8B8A8_UNORM||x==VK_FORMAT_R8G8B8A8_SRGB||
                 x==VK_FORMAT_B8G8R8A8_UNORM||x==VK_FORMAT_B8G8R8A8_SRGB);
            add(j,"%s[%d,%d]",i?",":"",x,f[i].colorSpace);
        }
        add(j,"],\"present_modes\":[");
        if(mr==VK_SUCCESS) for(uint32_t i=0;i<pn;i++) {
            fifo|=modes[i]==VK_PRESENT_MODE_FIFO_KHR; add(j,"%s%d",i?",":"",modes[i]);
        }
        add(j,"],\"sdr_pair\":%s",B(pair));
        bool extent=c.minImageExtent.width<=384&&c.minImageExtent.height<=128&&
            c.maxImageExtent.width>=384&&c.maxImageExtent.height>=128&&
           (c.currentExtent.width==UINT32_MAX||(c.currentExtent.width==384&&c.currentExtent.height==128));
        wsi=cr==VK_SUCCESS&&extent&&pair&&fifo&&
            (c.supportedTransforms&VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR)&&
            (c.supportedUsageFlags&C)&&(c.supportedCompositeAlpha&
             (VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR|VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR));
    }
    add(j,"},\"sdr_wsi_candidate\":\"%s\",\"ahb\":{\"extension\":%s,\"foreign_queue\":%s,\"p010_formats\":[",
        status(sq&&er==VK_SUCCESS,off&&gcp&&wsi&&caps2&&extSurf&&sw&&em&&mq&&m.swapchainMaintenance1),
        B(ah),B(has(ex,en,"VK_EXT_queue_family_foreign")));
    const VkFormat p010[]={VK_FORMAT_G10X6_B10X6R10X6_2PLANE_420_UNORM_3PACK16,VK_FORMAT_R10X6_UNORM_PACK16,
        VK_FORMAT_R10X6G10X6_UNORM_2PACK16};
    for(unsigned i=0;i<3;i++) {
        VkFormatProperties f={0}; VkImageFormatProperties v={0};
        GetPhysicalDeviceFormatProperties(d,p010[i],&f);
        VkResult r=GetPhysicalDeviceImageFormatProperties(d,p010[i],VK_IMAGE_TYPE_2D,VK_IMAGE_TILING_OPTIMAL,S,0,&v);
        add(j,"%s{\"format\":%d,\"optimal_features\":%u,\"disjoint\":%s,\"sampled_vk_result\":%d}",
            i?",":"",p010[i],f.optimalTilingFeatures,B(f.optimalTilingFeatures&VK_FORMAT_FEATURE_DISJOINT_BIT),r);
    }
    add(j,"]"); bool aq=ah&&api>=VK_API_VERSION_1_1&&GetPhysicalDeviceImageFormatProperties2;
    bool imported=false;
    if(aq) {
        VkPhysicalDeviceExternalImageFormatInfo e={.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_IMAGE_FORMAT_INFO,
            .handleType=VK_EXTERNAL_MEMORY_HANDLE_TYPE_ANDROID_HARDWARE_BUFFER_BIT_ANDROID};
        VkPhysicalDeviceImageFormatInfo2 a={.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGE_FORMAT_INFO_2,.pNext=&e,
            .format=p010[0],.type=VK_IMAGE_TYPE_2D,.tiling=VK_IMAGE_TILING_OPTIMAL,.usage=S};
        VkExternalImageFormatProperties ep={.sType=VK_STRUCTURE_TYPE_EXTERNAL_IMAGE_FORMAT_PROPERTIES};
        VkImageFormatProperties2 b={.sType=VK_STRUCTURE_TYPE_IMAGE_FORMAT_PROPERTIES_2,.pNext=&ep};
        VkResult r=GetPhysicalDeviceImageFormatProperties2(d,&a,&b);
        imported=r==VK_SUCCESS&&(ep.externalMemoryProperties.externalMemoryFeatures&VK_EXTERNAL_MEMORY_FEATURE_IMPORTABLE_BIT);
        add(j,",\"p010_external_vk_result\":%d,\"p010_external_features\":%u",r,ep.externalMemoryProperties.externalMemoryFeatures);
    }
    if(api>=VK_API_VERSION_1_1&&GetPhysicalDeviceExternalSemaphoreProperties) {
        VkPhysicalDeviceExternalSemaphoreInfo a={.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_SEMAPHORE_INFO,
            .handleType=VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_SYNC_FD_BIT};
        VkExternalSemaphoreProperties b={.sType=VK_STRUCTURE_TYPE_EXTERNAL_SEMAPHORE_PROPERTIES};
        GetPhysicalDeviceExternalSemaphoreProperties(d,&a,&b);
        add(j,",\"sync_fd_binary_features\":%u",b.externalSemaphoreFeatures);
    }
    add(j,"},\"ahb_candidate\":\"%s\"," ACTUAL "}",status(er==VK_SUCCESS&&(!ah||aq),imported));
}
JNIEXPORT jstring JNICALL Java_dev_hdr210_tvreadiness_ReadinessActivity_nativeAbi(JNIEnv *e,jclass c) {
    (void)c;
#if defined(__aarch64__)
    const char *abi="arm64-v8a";
#elif defined(__arm__)
    const char *abi="armeabi-v7a";
#elif defined(__x86_64__)
    const char *abi="x86_64";
#else
    const char *abi="unknown";
#endif
    char b[64]; snprintf(b,sizeof b,"{\"abi\":\"%s\",\"pointer_bits\":%zu}",abi,8*sizeof(void*));
    return (*e)->NewStringUTF(e,b);
}
JNIEXPORT jstring JNICALL Java_dev_hdr210_tvreadiness_ReadinessActivity_nativeVulkan(JNIEnv *e,jclass c,jobject surface) {
    (void)c;
    const char fail[]="{\"status\":\"unknown\",\"loader_api\":null,\"devices\":[]," ACTUAL "}";
    void *lib=dlopen("libvulkan.so",RTLD_NOW|RTLD_LOCAL);
    if(!lib) return (*e)->NewStringUTF(e,"{\"status\":\"unsupported\",\"reason\":\"loader_missing\",\"loader_api\":null,\"devices\":[]," ACTUAL "}");
    PFN_vkGetInstanceProcAddr g=(PFN_vkGetInstanceProcAddr)dlsym(lib,"vkGetInstanceProcAddr");
    if(!g) { dlclose(lib); return (*e)->NewStringUTF(e,fail); }
    VkInstance in=VK_NULL_HANDLE;
    LOAD(EnumerateInstanceVersion); LOAD(EnumerateInstanceExtensionProperties); LOAD(CreateInstance);
    uint32_t loader=VK_API_VERSION_1_0;
    VkResult vr=EnumerateInstanceVersion?EnumerateInstanceVersion(&loader):VK_SUCCESS;
    VkExtensionProperties ex[512]; uint32_t n=512;
    VkResult xr=EnumerateInstanceExtensionProperties?EnumerateInstanceExtensionProperties(NULL,&n,ex):VK_ERROR_INITIALIZATION_FAILED;
    if(xr!=VK_SUCCESS) n=0;
    bool sk=has(ex,n,"VK_KHR_surface");
    bool as=has(ex,n,"VK_KHR_android_surface");
    bool cp=has(ex,n,"VK_KHR_get_surface_capabilities2");
    bool em=has(ex,n,"VK_EXT_surface_maintenance1"),km=has(ex,n,"VK_KHR_surface_maintenance1");
    const char *enable[5]; uint32_t count=0;
    if(sk) enable[count++]="VK_KHR_surface";
    if(sk&&as) enable[count++]="VK_KHR_android_surface";
    if(sk&&cp) enable[count++]="VK_KHR_get_surface_capabilities2";
    if(sk&&cp&&em) enable[count++]="VK_EXT_surface_maintenance1";
    if(sk&&cp&&km) enable[count++]="VK_KHR_surface_maintenance1";
    uint32_t api=loader<VK_API_VERSION_1_2?loader:VK_API_VERSION_1_2;
    VkApplicationInfo ai={.sType=VK_STRUCTURE_TYPE_APPLICATION_INFO,.pApplicationName="TV Readiness",.apiVersion=api};
    VkInstanceCreateInfo ci={.sType=VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,.pApplicationInfo=&ai,
        .enabledExtensionCount=count,.ppEnabledExtensionNames=enable};
    VkResult ir=CreateInstance?CreateInstance(&ci,NULL,&in):VK_ERROR_INITIALIZATION_FAILED;
    Json j={.s=malloc(CAP)};
    if(!j.s) {
        if(in) { LOAD(DestroyInstance); if(DestroyInstance) DestroyInstance(in,NULL); }
        dlclose(lib); return (*e)->NewStringUTF(e,fail);
    }
    VkSurfaceKHR surf=VK_NULL_HANDLE; ANativeWindow *w=NULL;
    uint32_t dn=0; VkPhysicalDevice ds[32];
    VkResult dr=VK_ERROR_INITIALIZATION_FAILED, sr=VK_ERROR_EXTENSION_NOT_PRESENT;
    if(ir==VK_SUCCESS) {
        LOAD(EnumeratePhysicalDevices);
        if(EnumeratePhysicalDevices) { dn=32; dr=EnumeratePhysicalDevices(in,&dn,ds); }
        if(sk&&as&&surface) {
            LOAD(CreateAndroidSurfaceKHR);
            w=ANativeWindow_fromSurface(e,surface);
            if(w&&CreateAndroidSurfaceKHR) {
                VkAndroidSurfaceCreateInfoKHR sc={.sType=VK_STRUCTURE_TYPE_ANDROID_SURFACE_CREATE_INFO_KHR,.window=w};
                sr=CreateAndroidSurfaceKHR(in,&sc,NULL,&surf);
            }
        }
    }
    add(&j,"{\"status\":\"%s\",\"loader_api\":%u,\"loader_version_vk_result\":%d,\"instance_api\":%u,"
        "\"instance_extensions_vk_result\":%d,\"instance_vk_result\":%d,\"physical_devices_vk_result\":%d,"
        "\"surface_vk_result\":%d,\"surface_extent\":[%d,%d],\"instance_extensions\":{"
        "\"KHR_surface\":%s,\"KHR_android_surface\":%s,\"KHR_get_surface_capabilities2\":%s,"
        "\"EXT_surface_maintenance1\":%s,\"KHR_surface_maintenance1\":%s},\"devices\":[",
        ir==VK_SUCCESS&&dr==VK_SUCCESS&&dn?"advertised":
            (ir==VK_ERROR_INCOMPATIBLE_DRIVER||(dr==VK_SUCCESS&&!dn)?"unsupported":"unknown"),
        loader,vr,api,xr,ir,dr,sr,w?ANativeWindow_getWidth(w):0,w?ANativeWindow_getHeight(w):0,
        B(sk),B(as),B(cp),B(em),B(km));
    if(dr==VK_SUCCESS) for(uint32_t i=0;i<dn;i++) {
        if(i) add(&j,",");
        device(&j,g,in,ds[i],surf,api,em,km,cp);
    }
    add(&j,"]," ACTUAL "}");
    if(surf) { LOAD(DestroySurfaceKHR); if(DestroySurfaceKHR) DestroySurfaceKHR(in,surf,NULL); }
    if(w) ANativeWindow_release(w);
    if(in) { LOAD(DestroyInstance); if(DestroyInstance) DestroyInstance(in,NULL); }
    dlclose(lib);
    jstring out=(*e)->NewStringUTF(e,j.failed?fail:j.s); free(j.s); return out;
}
