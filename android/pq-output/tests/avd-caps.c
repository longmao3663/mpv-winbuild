/* Ask a real Android Vulkan loader about a public offscreen BufferQueue.
 * Offscreen swapchain creation only; no acquire, queue, render, or display. */
#define VK_USE_PLATFORM_ANDROID_KHR
#include <vulkan/vulkan.h>
#include <android/native_window_jni.h>
#include <stdio.h>
#include <string.h>
#include "pq_output.h"

JNIEXPORT jstring JNICALL Java_dev_hdr210_preview_AvdPqWindow_query(JNIEnv *e,jclass c,jobject input)
{
    (void)c;
    ANativeWindow *w=ANativeWindow_fromSurface(e,input);
    if (!w) return (*e)->NewStringUTF(e,"ERROR ANativeWindow_fromSurface");
    VkInstance ins=VK_NULL_HANDLE;
    VkSurfaceKHR surface=VK_NULL_HANDLE;
    VkDevice dev=VK_NULL_HANDLE;
    VkSwapchainKHR swap=VK_NULL_HANDLE;
    VkResult result;
    const char *step="extensions";
    char report[600];
    uint32_t n=256;
    VkExtensionProperties props[256];
    bool ext=false;
    result=vkEnumerateInstanceExtensionProperties(NULL,&n,props);
    if (result!=VK_SUCCESS) goto done;
    for (uint32_t i=0;i<n;++i)
        if (!strcmp(props[i].extensionName,VK_EXT_SWAPCHAIN_COLOR_SPACE_EXTENSION_NAME)) ext=true;
    const char *exts[]={VK_KHR_SURFACE_EXTENSION_NAME,VK_KHR_ANDROID_SURFACE_EXTENSION_NAME,
        VK_EXT_SWAPCHAIN_COLOR_SPACE_EXTENSION_NAME};
    const VkApplicationInfo ai={.sType=VK_STRUCTURE_TYPE_APPLICATION_INFO,.pApplicationName="Unsigned PQ caps",
        .apiVersion=VK_API_VERSION_1_0};
    const VkInstanceCreateInfo ci={.sType=VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,.pApplicationInfo=&ai,
        .enabledExtensionCount=ext?3u:2u,.ppEnabledExtensionNames=exts};
    step="instance";
    result=vkCreateInstance(&ci,NULL,&ins);
    if (result!=VK_SUCCESS) goto done;
    const VkAndroidSurfaceCreateInfoKHR sci={.sType=VK_STRUCTURE_TYPE_ANDROID_SURFACE_CREATE_INFO_KHR,.window=w};
    step="surface";
    result=vkCreateAndroidSurfaceKHR(ins,&sci,NULL,&surface);
    if (result!=VK_SUCCESS) goto done;
    VkPhysicalDevice physical[16];
    n=16;
    step="physical";
    result=vkEnumeratePhysicalDevices(ins,&n,physical);
    if (result!=VK_SUCCESS || !n) goto done;
    VkSurfaceCapabilitiesKHR caps;
    step="surface_caps";
    result=vkGetPhysicalDeviceSurfaceCapabilitiesKHR(physical[0],surface,&caps);
    if (result!=VK_SUCCESS) goto done;
    uint32_t formats=256, exact=0;
    VkSurfaceFormatKHR pairs[256];
    step="surface_formats";
    result=vkGetPhysicalDeviceSurfaceFormatsKHR(physical[0],surface,&formats,pairs);
    if (result!=VK_SUCCESS) goto done;
    for (uint32_t i=0;i<formats;++i) exact+=pqw_is_hdr10_pair(pairs[i]);
    const int used=snprintf(report,sizeof report,"ANDROID_WSI_CAPS alpha_mask=%u usage_mask=%u extent=%ux%u "
        "colorspace_extension=%d pairs=%u exact_rgb10_pq=%u dataspace_blank=%d",
        caps.supportedCompositeAlpha,caps.supportedUsageFlags,caps.currentExtent.width,caps.currentExtent.height,
        ext,formats,exact,pqw_android_dataspace(w));
    if (!ext || !exact || used<0 || (size_t)used>=sizeof report) goto dispose;
    char *tail=report+used;
    size_t remain=sizeof(report)-(size_t)used;
    VkQueueFamilyProperties q[64];
    uint32_t qn=64,f=0;
    vkGetPhysicalDeviceQueueFamilyProperties(physical[0],&qn,q);
    for (;f<qn;++f) {
        VkBool32 present=VK_FALSE;
        if (q[f].queueCount && (q[f].queueFlags&VK_QUEUE_GRAPHICS_BIT) &&
            vkGetPhysicalDeviceSurfaceSupportKHR(physical[0],f,surface,&present)==VK_SUCCESS && present)
            break;
    }
    if (f==qn) { snprintf(tail,remain," offscreen_create=NO_QUEUE"); goto dispose; }
    // This branch only exercises an offscreen BufferQueue. It never asserts a
    // physical display is HDR-capable and does not bypass the app display gate.
    PqwSurface plan;
    const PqwStatus s=pqw_query_surface(&plan,(PqwRequirements){true,true,true},
                                       physical[0],f,surface,(VkExtent2D){384,216});
    VkSwapchainCreateInfoKHR sc;
    if (s!=PQW_OK || !pqw_swapchain_info(&sc,&plan,surface)) {
        snprintf(tail,remain," offscreen_create=%s",pqw_status_name(s)); goto dispose;
    }
    const char *swap_ext=VK_KHR_SWAPCHAIN_EXTENSION_NAME;
    const float priority=1.0f;
    const VkDeviceQueueCreateInfo qi={.sType=VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,.queueFamilyIndex=f,
        .queueCount=1,.pQueuePriorities=&priority};
    const VkDeviceCreateInfo dc={.sType=VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,.queueCreateInfoCount=1,
        .pQueueCreateInfos=&qi,.enabledExtensionCount=1,.ppEnabledExtensionNames=&swap_ext};
    result=vkCreateDevice(physical[0],&dc,NULL,&dev);
    if (result!=VK_SUCCESS) {
        snprintf(tail,remain," offscreen_create=DEVICE vk=%d",result); goto dispose;
    }
    result=vkCreateSwapchainKHR(dev,&sc,NULL,&swap);
    if (result!=VK_SUCCESS) {
        snprintf(tail,remain," offscreen_create=SWAPCHAIN vk=%d",result); goto dispose;
    }
    PqwEvidence evidence;
    const int ds=pqw_android_dataspace(w);
    const PqwStatus valid=pqw_evidence_init(&evidence,1,&plan,ds);
    snprintf(tail,remain," offscreen_create=%s selected_fmt=%d selected_space=%d selected_alpha=%u "
        "dataspace_created=%d native_fmt=%d no_present=1",pqw_status_name(valid),sc.imageFormat,
        sc.imageColorSpace,sc.compositeAlpha,ds,ANativeWindow_getFormat(w));
    goto dispose;
done:
    snprintf(report,sizeof report,"ERROR %s vk=%d",step,result);
dispose:
    if (swap) vkDestroySwapchainKHR(dev,swap,NULL);
    if (dev) vkDestroyDevice(dev,NULL);
    if (surface) vkDestroySurfaceKHR(ins,surface,NULL);
    if (ins) vkDestroyInstance(ins,NULL);
    ANativeWindow_release(w);
    return (*e)->NewStringUTF(e,report);
}
