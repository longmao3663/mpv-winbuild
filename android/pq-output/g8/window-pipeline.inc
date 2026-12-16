/* Keep G8's acquire/retire fences and release ownership. Only replace the
 * SDR surface selection and final audio-free window pass on this lab branch. */
static VkSwapchainCreateInfoKHR window_format(bool display_hdr10)
{
    PqwSurface surface;
    const PqwRequirements req={.display_hdr10=display_hdr10,.colorspace_extension_enabled=true,
                                .swapchain_extension_enabled=true};
    const PqwStatus rc=pqw_query_surface(&surface,req,phy,window_family,window_surface,
                                         (VkExtent2D){WINDOW_W,WINDOW_H});
    pqd_surface(&pq_trace,&surface,rc);
    for (uint32_t i=0;i<surface.pairs_count;++i)
        WLOG("PQ_WSI_PAIR epoch=%lld fmt=%d colorspace=%d exact=%d",(long long)wa.epoch,
            surface.pairs[i].format,surface.pairs[i].colorSpace,pqw_is_hdr10_pair(surface.pairs[i]));
    if (rc!=PQW_OK) error(77,"PQ_WSI_UNSUPPORTED stage=surface reason=%s vk=%d",pqw_status_name(rc),surface.query_result);
    VkSwapchainCreateInfoKHR ci;
    if (!pqw_swapchain_info(&ci,&surface,window_surface)) error(1,"could not prepare PQ swapchain");
    wa.pqsurface=surface;
    wa.format=surface.pair;
    return ci;
}

static void window_pipeline(const char *assets)
{
    g8_pqd(D_WINDOW_PIPELINE);
    const PqwSource input=g8_pq_source((uint64_t)wa.epoch);
    g8_pq_shaders(assets,&wa.pqvert,&wa.pqfrag);
    const PqwStatus rc=pqw_encoder_init(&wa.pqencoder,dev,&input,wa.format,wa.pqsurface.extent,
        VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,g8_spv(wa.pqvert),g8_spv(wa.pqfrag));
    pq_trace.word[Q_STATUS]=rc;
    if (rc==PQW_VULKAN_FAILURE) pq_trace.word[Q_VK]=wa.pqencoder.last_result;
    if (rc!=PQW_OK) error(1,"PQ encoder: %s vk=%d",pqw_status_name(rc),wa.pqencoder.last_result);
    free(wa.pqvert.p); wa.pqvert=(struct Bytes){0};
    free(wa.pqfrag.p); wa.pqfrag=(struct Bytes){0};
}
