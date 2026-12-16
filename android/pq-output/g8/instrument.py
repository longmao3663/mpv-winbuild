"""Stage markers for the exact G8 HDR projection (never generated into SDR)."""
def instrument(edit,render,window,bridge):
    edit(render,
        ('#include "../android-window/hooks.h"','#include "../android-window/hooks.h"\n#include "../android-pq-output/diagnostic.inc"'),
        ('#define CHECK(call) do { VkResult rc__ = (call); if (rc__ != VK_SUCCESS) \\\n    error(1, "%s returned VkResult %d", #call, rc__); } while (0)',
         '''#ifdef HDR210_ANDROID_WINDOW
#define PQD_VK(rc) (pq_trace.word[Q_VK]=(rc))
#else
#define PQD_VK(rc) ((void)(rc))
#endif
#define CHECK(call) do { VkResult rc__=(call); if (rc__!=VK_SUCCESS) { PQD_VK(rc__); \\
    error(1, "%s returned VkResult %d",#call,rc__); } } while (0)'''),
        ('    ic.ppEnabledExtensionNames = iext;\n#endif\n    VkResult rc',
         '''    ic.ppEnabledExtensionNames = iext;
    g8_pqd(D_INSTANCE_EXTENSIONS);
    CHECK(pqd_extensions(VK_NULL_HANDLE,iext,ic.enabledExtensionCount,&pq_trace.word[Q_INST_EXT]));
    if (pq_trace.word[Q_INST_EXT]!=((INT64_C(1)<<ic.enabledExtensionCount)-1))
        error(77,"required Vulkan instance extension not advertised");
    g8_pqd(D_INSTANCE_CREATE);
#endif
    VkResult rc'''),
        ('    if (rc == VK_ERROR_INCOMPATIBLE_DRIVER)', '    if (rc!=VK_SUCCESS) PQD_VK(rc);\n    if (rc == VK_ERROR_INCOMPATIBLE_DRIVER)'),
        ('    const VkAndroidSurfaceCreateInfoKHR sci=', '    g8_pqd(D_ANDROID_SURFACE);\n    const VkAndroidSurfaceCreateInfoKHR sci='),
        ('    CHECK(vkCreateAndroidSurfaceKHR(ins,&sci,NULL,&window_surface));',
         '    CHECK(vkCreateAndroidSurfaceKHR(ins,&sci,NULL,&window_surface));\n    g8_pqd(D_PHYSICAL_DEVICE);'),
        ('    /* Single-device MVP:', '    g8_pqd(D_QUEUE_FAMILY);\n    /* Single-device MVP:'),
        ('#ifdef HDR210_LINKED_COLD\n    if (props.limits.maxComputeWorkGroupInvocations',
         '#ifdef HDR210_LINKED_COLD\n#ifdef HDR210_ANDROID_WINDOW\n    g8_pqd(D_TV2_LIMITS);\n#endif\n    if (props.limits.maxComputeWorkGroupInvocations'),
        ('    VkPhysicalDeviceSwapchainMaintenance1FeaturesEXT maint=',
         '''    g8_pqd(D_DEVICE_EXTENSIONS);
    CHECK(pqd_extensions(phy,dext,sizeof dext/sizeof dext[0],&pq_trace.word[Q_DEV_EXT]));
    if (pq_trace.word[Q_DEV_EXT]!=3) error(77,"required swapchain or maintenance1 device extension not advertised");
    g8_pqd(D_MAINTENANCE_FEATURE);
    VkPhysicalDeviceSwapchainMaintenance1FeaturesEXT maint='''),
        ('    if (!maint.swapchainMaintenance1)', '    pq_trace.word[Q_MAINT]=maint.swapchainMaintenance1!=0;\n    if (!maint.swapchainMaintenance1)'),
        ('    VkResult drc=vkCreateDevice(phy,&dc,NULL,&dev);',
         '    g8_pqd(D_DEVICE_CREATE);\n    VkResult drc=vkCreateDevice(phy,&dc,NULL,&dev);\n    if (drc!=VK_SUCCESS) PQD_VK(drc);'),
        ('    /* Preview makes no GPU or WSI timing claim. */',
         '    /* Preview makes no GPU or WSI timing claim. */\n#ifdef HDR210_ANDROID_WINDOW\n    g8_pqd(D_GRAPH_INIT);\n#endif'),
        ('    i->fmt = fmt; i->w = w; i->h = h;',
         '''#ifdef HDR210_ANDROID_WINDOW
    g8_pqd(D_GRAPH_IMAGE);
    pq_trace.word[Q_GRAPH_FMT]=fmt;
#endif
    i->fmt = fmt; i->w = w; i->h = h;'''),
        ('    VkFormatProperties properties;\n    vkGetPhysicalDeviceFormatProperties(phy, fmt, &properties);',
         '    VkFormatProperties properties;\n    vkGetPhysicalDeviceFormatProperties(phy, fmt, &properties);'),
        ('    if ((properties.optimalTilingFeatures & need) != need ||\n        vkGetPhysicalDeviceImageFormatProperties(phy, fmt, VK_IMAGE_TYPE_2D, VK_IMAGE_TILING_OPTIMAL,\n            usage, 0, &limits) != VK_SUCCESS || w > limits.maxExtent.width || h > limits.maxExtent.height)',
         '''    VkResult caps_rc=vkGetPhysicalDeviceImageFormatProperties(phy,fmt,VK_IMAGE_TYPE_2D,VK_IMAGE_TILING_OPTIMAL,usage,0,&limits);
    if (caps_rc!=VK_SUCCESS) PQD_VK(caps_rc);
    if ((properties.optimalTilingFeatures & need) != need ||
        caps_rc!=VK_SUCCESS || w > limits.maxExtent.width || h > limits.maxExtent.height)'''),
        ('static void setup_tv2(void)\n{', '''static void setup_tv2(void)
{
#ifdef HDR210_ANDROID_WINDOW
    g8_pqd(D_GRAPH_TV2);
    pq_trace.word[Q_GRAPH_FMT]=VK_FORMAT_R32_UINT;
#endif'''))
    edit(window,
        ('    CHECK(vkCreateSwapchainKHR(dev,&sci,NULL,&wa.swap));',
         '    g8_pqd(D_SWAPCHAIN_CREATE);\n    CHECK(vkCreateSwapchainKHR(dev,&sci,NULL,&wa.swap));\n    g8_pqd(D_DATASPACE_CREATE);'),
        ('    if (evidence!=PQW_OK) error(77,"PQ_WSI_UNSUPPORTED stage=create',
         '''    pq_trace.word[Q_DS_CREATE]=wa.pqproof.created_dataspace;
    pq_trace.word[Q_WINDOW_FMT]=ANativeWindow_getFormat(window_native);
    pq_trace.word[Q_STATUS]=evidence;
    if (evidence!=PQW_OK) error(77,"PQ_WSI_UNSUPPORTED stage=create'''),
        ('    wa.release_images=(PFN_vkReleaseSwapchainImagesEXT)', '    g8_pqd(D_SWAPCHAIN_IMAGES);\n    wa.release_images=(PFN_vkReleaseSwapchainImagesEXT)'),
        ('    WLOG("PQ_WSI_READY epoch=', '    g8_pqd(D_READY);\n    pq_trace.word[Q_ATTEMPTS]=pq_trace.word[Q_QUALIFIED]=0;\n    WLOG("PQ_WSI_READY epoch='),
        ('bits=10 peak=400 metadata=omitted swap_images=%u present_fences=1',
         'bits=10 peak=400 metadata=omitted alpha=%u swap_images=%u present_fences=1'),
        ('wa.pqproof.created_dataspace,wa.count);','wa.pqproof.created_dataspace,wa.pqsurface.alpha,wa.count);'),
        ('static void window_acquire(void)\n{', 'static void window_acquire(void)\n{\n    g8_pqd(D_ACQUIRE);'),
        ('    if (rc!=VK_SUCCESS && rc!=VK_SUBOPTIMAL_KHR) error(77,"PQ acquire failed %d",rc);',
         '    if (rc!=VK_SUCCESS) PQD_VK(rc);\n    if (rc!=VK_SUCCESS && rc!=VK_SUBOPTIMAL_KHR) error(77,"PQ acquire failed %d",rc);'),
        ('static void window_record(void)\n{','static void window_record(void)\n{\n    g8_pqd(D_RECORD);'),
        ('    if (rc!=PQW_OK) error(1,"PQ command rejected:', '    pq_trace.word[Q_STATUS]=rc;\n    if (rc!=PQW_OK) error(1,"PQ command rejected:'),
        ('static void window_present(uint32_t ordinal)\n{','static void window_present(uint32_t ordinal)\n{\n    g8_pqd(D_QUEUE_RENDER);'),
        ('    const PqwStatus before=pqw_before_present(', '    g8_pqd(D_DATASPACE_PRE);\n    const PqwStatus before=pqw_before_present('),
        ('    if (before!=PQW_OK) error(77,','    pq_trace.word[Q_DS_PRE]=wa.pqproof.pre_dataspace;\n    pq_trace.word[Q_STATUS]=before;\n    if (before!=PQW_OK) error(77,'),
        ('    const VkResult rc=vkQueuePresentKHR(queue,&present);','    g8_pqd(D_PRESENT);\n    const VkResult rc=vkQueuePresentKHR(queue,&present);\n    PQD_VK(rc);'),
        ('    if (after!=PQW_OK) error(77,"PQ queue:',
         '''    if (rc==VK_SUCCESS && after==PQW_BAD_LAYER_DATASPACE) g8_pqd(D_DATASPACE_POST);
    if (after==PQW_OK) g8_pqd(D_QUALIFIED);
    pq_trace.word[Q_STATUS]=after;
    pq_trace.word[Q_DS_POST]=wa.pqproof.post_dataspace;
    pq_trace.word[Q_ATTEMPTS]=wa.pqproof.present_attempts;
    pq_trace.word[Q_QUALIFIED]=wa.pqproof.qualified_submissions;
    if (after!=PQW_OK) error(77,"PQ queue:'''),
        ('    if (!display_hdr10) { pthread_mutex_unlock(&window_mutex); return -77; }',
         '''    g8_pqd(D_DISPLAY_GATE);
    if (!display_hdr10) {
        pq_trace.word[Q_STATUS]=PQW_NO_DISPLAY_HDR10;
        pthread_mutex_unlock(&window_mutex);
        return -77;
    }
    g8_pqd(D_START_GUARD);'''),
        ('        window_native=ANativeWindow_fromSurface(env,surf);',
         '        g8_pqd(D_NATIVE_WINDOW);\n        window_native=ANativeWindow_fromSurface(env,surf);'),
        ('        if (!window_native) error(1,"no native window from Surface");',
         '        if (!window_native) error(1,"no native window from Surface");\n        g8_pqd(D_GRAPH_INIT);'),
        ('    if (failure) (void)cleanup_window();',
         '    if (failure) pq_trace.word[Q_CLEANUP]=cleanup_window()?D_CLEANUP_CONFIRMED:D_CLEANUP_UNCERTAIN;'))
    edit(bridge,
        ('    const jint rc=start_window(e,surface,assets,NULL,3,epoch,display_hdr10);',
         '''    pqd_start(&pq_trace,(uint64_t)epoch);
    pq_trace.word[Q_CLEANUP]=D_CLEANUP_NOT_NEEDED;
    const jint rc=start_window(e,surface,assets,NULL,3,epoch,display_hdr10);
    if (!rc) pq_trace.word[Q_CLEANUP]=-1;'''),
        ('        if (!display_epoch_valid) error(77,"PQ requires a fresh display epoch");',
         '        g8_pqd(D_DISPLAY_EPOCH);\n        if (!display_epoch_valid) error(77,"PQ requires a fresh display epoch");'),
        ('        motion_analyze_staged(&wa.run,','        g8_pqd(D_ANALYZE);\n        motion_analyze_staged(&wa.run,'),
        ('        if (cleanup_window()) {',
         '''        const bool cleaned=cleanup_window();
        pq_trace.word[Q_CLEANUP]=cleaned?D_CLEANUP_CONFIRMED:D_CLEANUP_UNCERTAIN;
        if (cleaned) {'''),
        ('    return already_retired ? PREVIEW_OK : stop_window(epoch);',
         '''    const jint rc=already_retired ? PREVIEW_OK : stop_window(epoch);
    if (epoch>0 && pq_trace.epoch==(uint64_t)epoch)
        pq_trace.word[Q_CLEANUP]=rc==PREVIEW_OK?D_CLEANUP_CONFIRMED:D_CLEANUP_UNCERTAIN;
    return rc;'''))
    with bridge.open("a") as f:
        f.write('\n#include "../android-pq-output/diagnostics_export.inc"\n')
