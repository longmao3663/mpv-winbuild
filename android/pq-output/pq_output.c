#include "pq_output.h"
#include <string.h>
#include <math.h>
#ifdef __ANDROID__
#include <android/native_window.h>
#include <android/data_space.h>
_Static_assert((int)ADATASPACE_BT2020_PQ==PQW_DATASPACE_BT2020_PQ,"Android PQ dataspace");
int32_t pqw_android_dataspace(ANativeWindow *window) {
    return window ? ANativeWindow_getBuffersDataSpace(window) : -1;
}
#endif

const char *pqw_status_name(PqwStatus s) {
    static const char *const names[]={"OK","BAD_ARGUMENT","NO_COLORSPACE_EXTENSION",
        "NO_SWAPCHAIN_EXTENSION","NO_DISPLAY_HDR10","NO_PRESENT_QUEUE","NO_EXACT_COLOR_PAIR",
        "BAD_SURFACE_CAPS","BAD_SURFACE_EXTENT","BAD_LAYER_DATASPACE","BAD_SOURCE_FORMAT",
        "BAD_REFERENCE_PROFILE","INVALID_FRAME_ORDER","VULKAN_FAILURE"};
    return (unsigned)s<sizeof names/sizeof names[0] ? names[s] : "UNKNOWN";
}
static bool extent_equal(VkExtent2D a,VkExtent2D b) { return a.width==b.width && a.height==b.height; }
static bool extent_valid(VkExtent2D a) {
    return a.width>0 && a.height>0 && a.width<=8192 && a.height<=8192;
}
bool pqw_is_hdr10_pair(VkSurfaceFormatKHR pair) {
    return pair.colorSpace==VK_COLOR_SPACE_HDR10_ST2084_EXT &&
        (pair.format==VK_FORMAT_A2B10G10R10_UNORM_PACK32 ||
         pair.format==VK_FORMAT_A2R10G10B10_UNORM_PACK32);
}
static PqwStatus gate(PqwRequirements r,bool present) {
    if (!r.colorspace_extension_enabled) return PQW_NO_COLORSPACE_EXTENSION;
    if (!r.swapchain_extension_enabled) return PQW_NO_SWAPCHAIN_EXTENSION;
    if (!r.display_hdr10) return PQW_NO_DISPLAY_HDR10;
    if (!present) return PQW_NO_PRESENT_QUEUE;
    return PQW_OK;
}
PqwStatus pqw_select_surface(PqwSurface *out,PqwRequirements r,bool present,
                              VkExtent2D expected,const VkSurfaceCapabilitiesKHR *caps,
                              uint32_t count,const VkSurfaceFormatKHR *pairs) {
    if (!out) return PQW_BAD_ARGUMENT;
    memset(out,0,sizeof *out);
    if (!caps || (count && !pairs) || count>PQW_MAX_SURFACE_PAIRS) return PQW_BAD_ARGUMENT;
    out->caps=*caps;
    out->formats_known=out->caps_known=true;
    out->pairs_count=count;
    if (count) memcpy(out->pairs,pairs,count*sizeof *pairs);
    const PqwStatus why=gate(r,present);
    if (why!=PQW_OK) return why;
    VkSurfaceFormatKHR match={0};
    for (uint32_t i=0;i<count;++i)
        if (pqw_is_hdr10_pair(pairs[i]) && (!pqw_is_hdr10_pair(match) ||
             pairs[i].format==VK_FORMAT_A2B10G10R10_UNORM_PACK32)) match=pairs[i];
    if (!pqw_is_hdr10_pair(match)) return PQW_NO_EXACT_COLOR_PAIR;
    /* Android's Vulkan WSI may advertise only INHERIT: composition is
     * WindowManager-owned. Both paths encode all fragment alpha as 1.0. */
    const VkCompositeAlphaFlagBitsKHR alpha=
        (caps->supportedCompositeAlpha&VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR)
        ? VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR : VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR;
    if (!(caps->supportedUsageFlags&VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT) ||
        !(caps->supportedTransforms&VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR) ||
        !(caps->supportedCompositeAlpha&alpha) ||
        caps->maxImageArrayLayers<1 || !caps->minImageCount || caps->minImageCount==UINT32_MAX ||
        (caps->maxImageCount && caps->maxImageCount<caps->minImageCount)) return PQW_BAD_SURFACE_CAPS;
    const VkExtent2D size=caps->currentExtent.width==UINT32_MAX ? expected : caps->currentExtent;
    if (!extent_valid(expected) || !extent_equal(expected,size) ||
        size.width<caps->minImageExtent.width || size.width>caps->maxImageExtent.width ||
        size.height<caps->minImageExtent.height || size.height>caps->maxImageExtent.height)
        return PQW_BAD_SURFACE_EXTENT;
    out->extent=size;
    out->pair=match;
    out->alpha=alpha;
    return PQW_OK;
}
PqwStatus pqw_query_surface(PqwSurface *out,PqwRequirements r,VkPhysicalDevice gpu,
                             uint32_t family,VkSurfaceKHR surface,VkExtent2D expected) {
    if (!out) return PQW_BAD_ARGUMENT;
    memset(out,0,sizeof *out);
    if (!gpu || !surface) return PQW_BAD_ARGUMENT;
    if (!r.colorspace_extension_enabled) return PQW_NO_COLORSPACE_EXTENSION;
    uint32_t qn=0;
    vkGetPhysicalDeviceQueueFamilyProperties(gpu,&qn,NULL);
    if (family>=qn || qn>256) return PQW_NO_PRESENT_QUEUE;
    VkQueueFamilyProperties q[256];
    vkGetPhysicalDeviceQueueFamilyProperties(gpu,&qn,q);
    if (family>=qn || !q[family].queueCount || !(q[family].queueFlags&VK_QUEUE_GRAPHICS_BIT))
        return PQW_NO_PRESENT_QUEUE;
    VkBool32 present=VK_FALSE;
    out->query_result=vkGetPhysicalDeviceSurfaceSupportKHR(gpu,family,surface,&present);
    if (out->query_result!=VK_SUCCESS) return PQW_VULKAN_FAILURE;
    if (!present) return PQW_NO_PRESENT_QUEUE;
    uint32_t count=0;
    out->query_result=vkGetPhysicalDeviceSurfaceFormatsKHR(gpu,surface,&count,NULL);
    if (out->query_result!=VK_SUCCESS) return PQW_VULKAN_FAILURE;
    if (!count) { out->formats_known=true; return PQW_NO_EXACT_COLOR_PAIR; }
    if (count>PQW_MAX_SURFACE_PAIRS) return PQW_NO_EXACT_COLOR_PAIR;
    VkSurfaceFormatKHR pairs[PQW_MAX_SURFACE_PAIRS];
    out->query_result=vkGetPhysicalDeviceSurfaceFormatsKHR(gpu,surface,&count,pairs);
    if (out->query_result!=VK_SUCCESS) return PQW_VULKAN_FAILURE;
    out->pairs_count=count;
    out->formats_known=true;
    memcpy(out->pairs,pairs,count*sizeof *pairs);
    VkSurfaceCapabilitiesKHR caps;
    out->query_result=vkGetPhysicalDeviceSurfaceCapabilitiesKHR(gpu,surface,&caps);
    if (out->query_result!=VK_SUCCESS) return PQW_VULKAN_FAILURE;
    return pqw_select_surface(out,r,present!=VK_FALSE,expected,&caps,count,pairs);
}
bool pqw_swapchain_info(VkSwapchainCreateInfoKHR *out,const PqwSurface *s,VkSurfaceKHR surface) {
    if (!out || !s || !surface || !pqw_is_hdr10_pair(s->pair) || !extent_valid(s->extent)) return false;
    if ((s->alpha!=VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR && s->alpha!=VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR)
        || !(s->caps.supportedCompositeAlpha&s->alpha)) return false;
    uint32_t n=s->caps.minImageCount+1;
    if (s->caps.maxImageCount && n>s->caps.maxImageCount) n=s->caps.maxImageCount;
    *out=(VkSwapchainCreateInfoKHR){.sType=VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR,.surface=surface,
        .minImageCount=n,.imageFormat=s->pair.format,.imageColorSpace=s->pair.colorSpace,
        .imageExtent=s->extent,.imageArrayLayers=1,.imageUsage=VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT,
        .imageSharingMode=VK_SHARING_MODE_EXCLUSIVE,.preTransform=VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR,
        .compositeAlpha=s->alpha,.presentMode=VK_PRESENT_MODE_FIFO_KHR,.clipped=VK_TRUE};
    return true;
}
PqwStatus pqw_validate_source(const PqwSource *s,VkExtent2D out) {
    if (!s || !s->epoch || !s->view) return PQW_BAD_ARGUMENT;
    if (s->format!=VK_FORMAT_R16G16B16A16_SFLOAT || s->layout!=VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL)
        return PQW_BAD_SOURCE_FORMAT;
    if (s->domain!=PQW_DISPLAY_LINEAR_BT2020_D65 || s->profile!=PQW_G8_400NIT_PROFILE_V1 ||
        !isfinite(s->reference_nits) || s->reference_nits!=400.0f) return PQW_BAD_REFERENCE_PROFILE;
    if (!extent_valid(s->extent) || !extent_valid(out) ||
        s->extent.width*out.height!=s->extent.height*out.width) return PQW_BAD_SURFACE_EXTENT;
    return PQW_OK;
}

PqwStatus pqw_evidence_init(PqwEvidence *e,uint64_t epoch,const PqwSurface *s,int32_t ds) {
    if (!e || !epoch || !s || !pqw_is_hdr10_pair(s->pair) || !extent_valid(s->extent)) return PQW_BAD_ARGUMENT;
    *e=(PqwEvidence){.epoch=epoch,.pair=s->pair,.extent=s->extent,.created_dataspace=ds,
        .closed=ds!=PQW_DATASPACE_BT2020_PQ,.started=true};
    return e->closed ? PQW_BAD_LAYER_DATASPACE : PQW_OK;
}
PqwStatus pqw_before_present(PqwEvidence *e,uint64_t epoch,uint32_t ordinal,int32_t ds) {
    if (!e || !e->started || e->closed || e->epoch!=epoch || e->pending_ordinal ||
        !ordinal || ordinal!=e->last_ordinal+1) return PQW_INVALID_FRAME_ORDER;
    e->pre_dataspace=ds;
    if (ds!=PQW_DATASPACE_BT2020_PQ) { e->closed=true; return PQW_BAD_LAYER_DATASPACE; }
    e->pending_ordinal=ordinal;
    return PQW_OK;
}
PqwStatus pqw_after_present(PqwEvidence *e,uint64_t epoch,uint32_t ordinal,VkResult result,int32_t ds) {
    if (!e || !e->started || e->closed || epoch!=e->epoch || !ordinal || ordinal!=e->pending_ordinal)
        return PQW_INVALID_FRAME_ORDER;
    e->pending_ordinal=0;
    e->last_ordinal=ordinal;
    e->post_dataspace=ds;
    e->raw_result=result;
    /* An attempted call is not success; success is not display feedback. */
    ++e->present_attempts;
    if (result!=VK_SUCCESS) { e->closed=true; return PQW_VULKAN_FAILURE; }
    if (ds!=PQW_DATASPACE_BT2020_PQ) { e->closed=true; return PQW_BAD_LAYER_DATASPACE; }
    ++e->qualified_submissions;
    return PQW_OK;
}

static bool valid_spv(PqwSpirv s) {
    return s.words && s.bytes>=20 && s.bytes<=(2u<<20) && !(s.bytes&3) && s.words[0]==0x07230203;
}
typedef struct { float nits; uint32_t w,h; } Push;
_Static_assert(sizeof(Push)==12 && offsetof(Push,w)==4 && offsetof(Push,h)==8,"PQ shader push layout");
void pqw_encoder_destroy(PqwEncoder *p) {
    if (!p || !p->dev) return;
    if (p->pipeline) vkDestroyPipeline(p->dev,p->pipeline,NULL);
    if (p->render_pass) vkDestroyRenderPass(p->dev,p->render_pass,NULL);
    if (p->layout) vkDestroyPipelineLayout(p->dev,p->layout,NULL);
    if (p->set_pool) vkDestroyDescriptorPool(p->dev,p->set_pool,NULL);
    if (p->set_layout) vkDestroyDescriptorSetLayout(p->dev,p->set_layout,NULL);
    memset(p,0,sizeof *p);
}
PqwStatus pqw_encoder_init(PqwEncoder *e,VkDevice d,const PqwSource *src,VkSurfaceFormatKHR target,
                            VkExtent2D size,VkImageLayout final,PqwSpirv vertex,PqwSpirv fragment) {
    if (!e || e->dev || !d || !valid_spv(vertex) || !valid_spv(fragment) ||
        (final!=VK_IMAGE_LAYOUT_PRESENT_SRC_KHR && final!=VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL))
        return PQW_BAD_ARGUMENT;
    if (!pqw_is_hdr10_pair(target)) return PQW_NO_EXACT_COLOR_PAIR;
    const PqwStatus why=pqw_validate_source(src,size);
    if (why!=PQW_OK) return why;
    *e=(PqwEncoder){.dev=d,.extent=size,.source=*src};
    VkShaderModule vs=VK_NULL_HANDLE,fs=VK_NULL_HANDLE;
    VkResult result;
#define TRY(call) do { result=(call); if (result!=VK_SUCCESS) goto done; } while (0)
    const VkDescriptorSetLayoutBinding bind={0,VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,1,VK_SHADER_STAGE_FRAGMENT_BIT,NULL};
    VkDescriptorSetLayoutCreateInfo sli={.sType=VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
        .bindingCount=1,.pBindings=&bind};
    TRY(vkCreateDescriptorSetLayout(d,&sli,NULL,&e->set_layout));
    const VkDescriptorPoolSize pool_size={VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,1};
    const VkDescriptorPoolCreateInfo dpi={.sType=VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
        .maxSets=1,.poolSizeCount=1,.pPoolSizes=&pool_size};
    TRY(vkCreateDescriptorPool(d,&dpi,NULL,&e->set_pool));
    const VkDescriptorSetAllocateInfo sai={.sType=VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
        .descriptorPool=e->set_pool,.descriptorSetCount=1,.pSetLayouts=&e->set_layout};
    TRY(vkAllocateDescriptorSets(d,&sai,&e->sampled));
    const VkDescriptorImageInfo image={.imageView=src->view,.imageLayout=src->layout};
    const VkWriteDescriptorSet write={.sType=VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
        .dstSet=e->sampled,.descriptorCount=1,.descriptorType=VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,.pImageInfo=&image};
    vkUpdateDescriptorSets(d,1,&write,0,NULL);
    const VkPushConstantRange push={VK_SHADER_STAGE_FRAGMENT_BIT,0,sizeof(Push)};
    const VkPipelineLayoutCreateInfo li={.sType=VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .setLayoutCount=1,.pSetLayouts=&e->set_layout,.pushConstantRangeCount=1,.pPushConstantRanges=&push};
    TRY(vkCreatePipelineLayout(d,&li,NULL,&e->layout));
    const VkAttachmentDescription a={.format=target.format,.samples=VK_SAMPLE_COUNT_1_BIT,
        .loadOp=VK_ATTACHMENT_LOAD_OP_DONT_CARE,.storeOp=VK_ATTACHMENT_STORE_OP_STORE,
        .stencilLoadOp=VK_ATTACHMENT_LOAD_OP_DONT_CARE,.stencilStoreOp=VK_ATTACHMENT_STORE_OP_DONT_CARE,
        .initialLayout=VK_IMAGE_LAYOUT_UNDEFINED,.finalLayout=final};
    const VkAttachmentReference ref={0,VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    const VkSubpassDescription sub={.pipelineBindPoint=VK_PIPELINE_BIND_POINT_GRAPHICS,
        .colorAttachmentCount=1,.pColorAttachments=&ref};
    const VkSubpassDependency dep[]={
        {VK_SUBPASS_EXTERNAL,0,VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
         VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,0,VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
         VK_DEPENDENCY_BY_REGION_BIT},
        {0,VK_SUBPASS_EXTERNAL,VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
         VK_PIPELINE_STAGE_TRANSFER_BIT,VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,VK_ACCESS_TRANSFER_READ_BIT,0}
    };
    const VkRenderPassCreateInfo rp={.sType=VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO,
        .attachmentCount=1,.pAttachments=&a,.subpassCount=1,.pSubpasses=&sub,.pDependencies=dep,
        .dependencyCount=final==VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL ? 2u : 1u};
    TRY(vkCreateRenderPass(d,&rp,NULL,&e->render_pass));
    VkShaderModuleCreateInfo si={.sType=VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
        .codeSize=vertex.bytes,.pCode=vertex.words};
    TRY(vkCreateShaderModule(d,&si,NULL,&vs));
    si.codeSize=fragment.bytes;
    si.pCode=fragment.words;
    TRY(vkCreateShaderModule(d,&si,NULL,&fs));
    const VkPipelineShaderStageCreateInfo stages[]={
        {.sType=VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,.stage=VK_SHADER_STAGE_VERTEX_BIT,
         .module=vs,.pName="main"},
        {.sType=VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,.stage=VK_SHADER_STAGE_FRAGMENT_BIT,
         .module=fs,.pName="main"}
    };
    const VkPipelineVertexInputStateCreateInfo vi={.sType=VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    const VkPipelineInputAssemblyStateCreateInfo ia={.sType=VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
        .topology=VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST};
    const VkViewport vp={0,0,(float)size.width,(float)size.height,0,1};
    const VkRect2D rect={{0,0},size};
    const VkPipelineViewportStateCreateInfo view={.sType=VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
        .viewportCount=1,.pViewports=&vp,.scissorCount=1,.pScissors=&rect};
    const VkPipelineRasterizationStateCreateInfo raster={.sType=VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
        .polygonMode=VK_POLYGON_MODE_FILL,.cullMode=VK_CULL_MODE_NONE,.frontFace=VK_FRONT_FACE_COUNTER_CLOCKWISE,
        .lineWidth=1};
    const VkPipelineMultisampleStateCreateInfo ms={.sType=VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
        .rasterizationSamples=VK_SAMPLE_COUNT_1_BIT};
    const VkPipelineColorBlendAttachmentState channels={.colorWriteMask=15};
    const VkPipelineColorBlendStateCreateInfo blend={.sType=VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
        .attachmentCount=1,.pAttachments=&channels};
    const VkGraphicsPipelineCreateInfo pipe={.sType=VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
        .stageCount=2,.pStages=stages,.pVertexInputState=&vi,.pInputAssemblyState=&ia,.pViewportState=&view,
        .pRasterizationState=&raster,.pMultisampleState=&ms,.pColorBlendState=&blend,.layout=e->layout,
        .renderPass=e->render_pass,.basePipelineIndex=-1};
    TRY(vkCreateGraphicsPipelines(d,VK_NULL_HANDLE,1,&pipe,NULL,&e->pipeline));
done:
    if (vs) vkDestroyShaderModule(d,vs,NULL);
    if (fs) vkDestroyShaderModule(d,fs,NULL);
    if (result!=VK_SUCCESS) pqw_encoder_destroy(e);
    e->last_result=result;
    return result==VK_SUCCESS ? PQW_OK : PQW_VULKAN_FAILURE;
#undef TRY
}
PqwStatus pqw_encoder_framebuffer(PqwEncoder *e,VkImageView target,VkFramebuffer *result) {
    if (!e || !e->dev || !e->pipeline || !target || !result) return PQW_BAD_ARGUMENT;
    *result=VK_NULL_HANDLE;
    const VkFramebufferCreateInfo fi={.sType=VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO,
        .renderPass=e->render_pass,.attachmentCount=1,.pAttachments=&target,
        .width=e->extent.width,.height=e->extent.height,.layers=1};
    e->last_result=vkCreateFramebuffer(e->dev,&fi,NULL,result);
    return e->last_result==VK_SUCCESS ? PQW_OK : PQW_VULKAN_FAILURE;
}
PqwStatus pqw_encoder_record(const PqwEncoder *e,VkCommandBuffer cmd,VkFramebuffer fb,const PqwSource *src) {
    if (!e || !e->dev || !e->pipeline || !cmd || !fb) return PQW_BAD_ARGUMENT;
    const PqwStatus why=pqw_validate_source(src,e->extent);
    if (why!=PQW_OK) return why;
    const PqwSource *bound=&e->source;
    if (src->epoch!=bound->epoch || src->view!=bound->view || !extent_equal(src->extent,bound->extent) ||
        src->profile!=bound->profile || src->reference_nits!=bound->reference_nits)
        return PQW_INVALID_FRAME_ORDER;
    const VkRenderPassBeginInfo rp={.sType=VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,
        .renderPass=e->render_pass,.framebuffer=fb,.renderArea={{0,0},e->extent}};
    const Push p={src->reference_nits,e->extent.width,e->extent.height};
    vkCmdBeginRenderPass(cmd,&rp,VK_SUBPASS_CONTENTS_INLINE);
    vkCmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_GRAPHICS,e->pipeline);
    vkCmdBindDescriptorSets(cmd,VK_PIPELINE_BIND_POINT_GRAPHICS,e->layout,0,1,&e->sampled,0,NULL);
    vkCmdPushConstants(cmd,e->layout,VK_SHADER_STAGE_FRAGMENT_BIT,0,sizeof p,&p);
    vkCmdDraw(cmd,3,1,0,0);
    vkCmdEndRenderPass(cmd);
    return PQW_OK;
}
