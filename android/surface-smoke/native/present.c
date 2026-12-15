#define VK_USE_PLATFORM_ANDROID_KHR 1
#include <android/log.h>
#include <android/native_window_jni.h>
#include <jni.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <vulkan/vulkan.h>
#include "shaders.inc"

enum { W=128, H=128, BYTES=W*H*8 };
#define LOG(...) __android_log_print(ANDROID_LOG_INFO,"HDR210Surface",__VA_ARGS__)
#define ERR(...) __android_log_print(ANDROID_LOG_ERROR,"HDR210Surface",__VA_ARGS__)
#define CHECK(expr) do { VkResult result=(expr); if (result!=VK_SUCCESS) { ERR("%s: VkResult %d",#expr,result); goto fail; } } while (0)
#define NEED(cond, ...) do { if (!(cond)) { ERR(__VA_ARGS__); goto fail; } } while (0)

typedef struct {
    ANativeWindow *window;
    VkInstance instance;
    VkSurfaceKHR surface;
    VkPhysicalDevice physical;
    VkDevice device;
    VkQueue queue;
    uint32_t family;
    VkSwapchainKHR swap;
    VkSurfaceFormatKHR format;
    VkImage *swapimages;
    uint32_t swapcount;
    VkBuffer staging;
    VkDeviceMemory staging_memory;
    VkImage texture;
    VkDeviceMemory texture_memory;
    VkImageView texture_view;
    VkSampler sampler;
    VkDescriptorSetLayout desc_layout;
    VkDescriptorPool desc_pool;
    VkDescriptorSet desc;
    VkPipelineLayout layout;
    VkRenderPass pass;
    VkShaderModule vert, frag;
    VkPipeline pipeline;
    VkCommandPool commands;
    VkCommandBuffer cmd;
    VkSemaphore acquired, ready;
    VkFence done;
    bool srgb, drew;
} Presenter;

static uint32_t mem_type(Presenter *p, uint32_t mask, VkMemoryPropertyFlags flags) {
    VkPhysicalDeviceMemoryProperties m;
    vkGetPhysicalDeviceMemoryProperties(p->physical,&m);
    for (uint32_t i=0;i<m.memoryTypeCount;++i)
        if ((mask&(1u<<i)) && (m.memoryTypes[i].propertyFlags&flags)==flags) return i;
    return UINT32_MAX;
}
static void destroy(Presenter *p) {
    if (!p) return;
    if (p->device) {
        vkDeviceWaitIdle(p->device);
        #define DROP(name, member) if (p->member) vkDestroy##name(p->device,p->member,NULL)
        DROP(Fence,done); DROP(Semaphore,ready); DROP(Semaphore,acquired);
        DROP(CommandPool,commands); DROP(Pipeline,pipeline); DROP(ShaderModule,frag);
        DROP(ShaderModule,vert); DROP(RenderPass,pass); DROP(PipelineLayout,layout);
        DROP(DescriptorPool,desc_pool); DROP(DescriptorSetLayout,desc_layout);
        DROP(Sampler,sampler); DROP(ImageView,texture_view); DROP(Image,texture);
        DROP(Buffer,staging); DROP(SwapchainKHR,swap);
        #undef DROP
        if (p->texture_memory) vkFreeMemory(p->device,p->texture_memory,NULL);
        if (p->staging_memory) vkFreeMemory(p->device,p->staging_memory,NULL);
        vkDestroyDevice(p->device,NULL);
    }
    free(p->swapimages);
    if (p->surface) vkDestroySurfaceKHR(p->instance,p->surface,NULL);
    if (p->instance) vkDestroyInstance(p->instance,NULL);
    if (p->window) ANativeWindow_release(p->window);
    free(p);
}

static bool find_format(Presenter *p,bool force_unorm) {
    uint32_t n=0;
    if (vkGetPhysicalDeviceSurfaceFormatsKHR(p->physical,p->surface,&n,NULL)!=VK_SUCCESS ||
        !n || n>256) return false;
    VkSurfaceFormatKHR f[256];
    if (vkGetPhysicalDeviceSurfaceFormatsKHR(p->physical,p->surface,&n,f)!=VK_SUCCESS) return false;
    const VkFormat choices[]={VK_FORMAT_R8G8B8A8_SRGB,VK_FORMAT_B8G8R8A8_SRGB,
        VK_FORMAT_R8G8B8A8_UNORM,VK_FORMAT_B8G8R8A8_UNORM};
    for (unsigned j=force_unorm?2:0;j<sizeof choices/sizeof *choices;++j)
        for (uint32_t i=0;i<n;++i)
            if (f[i].colorSpace==VK_COLOR_SPACE_SRGB_NONLINEAR_KHR && f[i].format==choices[j]) {
                p->format=f[i]; p->srgb=j<2; return true;
            }
    return false;
}

static Presenter *create(JNIEnv *env, jobject surface,bool force_unorm) {
    Presenter *p=calloc(1,sizeof *p);
    if (!p) return NULL;
    p->window=ANativeWindow_fromSurface(env,surface);
    NEED(p->window,"not a native Surface");
    const char *inst_exts[]={VK_KHR_SURFACE_EXTENSION_NAME,VK_KHR_ANDROID_SURFACE_EXTENSION_NAME};
    const VkApplicationInfo ai={.sType=VK_STRUCTURE_TYPE_APPLICATION_INFO,.pApplicationName="PrivateSurfaceProbe",
        .apiVersion=VK_API_VERSION_1_1};
    const VkInstanceCreateInfo ii={.sType=VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,.pApplicationInfo=&ai,
        .enabledExtensionCount=2,.ppEnabledExtensionNames=inst_exts};
    CHECK(vkCreateInstance(&ii,NULL,&p->instance));
    const VkAndroidSurfaceCreateInfoKHR si={.sType=VK_STRUCTURE_TYPE_ANDROID_SURFACE_CREATE_INFO_KHR,.window=p->window};
    CHECK(vkCreateAndroidSurfaceKHR(p->instance,&si,NULL,&p->surface));
    uint32_t n=0;
    CHECK(vkEnumeratePhysicalDevices(p->instance,&n,NULL));
    NEED(n>0&&n<=32,"invalid physical device count %u",n);
    VkPhysicalDevice devs[32];
    CHECK(vkEnumeratePhysicalDevices(p->instance,&n,devs));
    for (uint32_t i=0;i<n&&!p->physical;++i) {
        uint32_t qn=0;
        vkGetPhysicalDeviceQueueFamilyProperties(devs[i],&qn,NULL);
        if (!qn||qn>64) continue;
        VkQueueFamilyProperties q[64];
        vkGetPhysicalDeviceQueueFamilyProperties(devs[i],&qn,q);
        for (uint32_t j=0;j<qn;++j) {
            VkBool32 supports=VK_FALSE;
            if ((q[j].queueFlags&VK_QUEUE_GRAPHICS_BIT) &&
                vkGetPhysicalDeviceSurfaceSupportKHR(devs[i],j,p->surface,&supports)==VK_SUCCESS &&
                supports) { p->physical=devs[i]; p->family=j; break; }
        }
    }
    NEED(p->physical,"no graphics/present queue");
    NEED(find_format(p,force_unorm),"no supported RGBA/BGRA8 pair with SRGB_NONLINEAR");
    VkPhysicalDeviceProperties props;
    vkGetPhysicalDeviceProperties(p->physical,&props);
    VkFormatProperties fp;
    vkGetPhysicalDeviceFormatProperties(p->physical,VK_FORMAT_R16G16B16A16_UNORM,&fp);
    const VkFormatFeatureFlags need=VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT|VK_FORMAT_FEATURE_TRANSFER_DST_BIT;
    NEED((fp.optimalTilingFeatures&need)==need,"RGBA16 UNORM cannot be sampled/uploaded");
    const float priority=1;
    const VkDeviceQueueCreateInfo qi={.sType=VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
        .queueFamilyIndex=p->family,.queueCount=1,.pQueuePriorities=&priority};
    const char *dev_ext=VK_KHR_SWAPCHAIN_EXTENSION_NAME;
    const VkDeviceCreateInfo di={.sType=VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,.queueCreateInfoCount=1,
        .pQueueCreateInfos=&qi,.enabledExtensionCount=1,.ppEnabledExtensionNames=&dev_ext};
    CHECK(vkCreateDevice(p->physical,&di,NULL,&p->device));
    vkGetDeviceQueue(p->device,p->family,0,&p->queue);
    VkSurfaceCapabilitiesKHR caps;
    CHECK(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(p->physical,p->surface,&caps));
    VkExtent2D extent=caps.currentExtent;
    if (extent.width==UINT32_MAX) extent=(VkExtent2D){W,H};
    NEED(extent.width==W && extent.height==H &&
         caps.minImageExtent.width<=W && caps.minImageExtent.height<=H &&
         caps.maxImageExtent.width>=W && caps.maxImageExtent.height>=H,
         "Surface extent must be 128x128; got %ux%u",extent.width,extent.height);
    NEED(caps.supportedUsageFlags&VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT,"no swapchain color attachment");
    NEED(caps.supportedTransforms&VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR,"no identity Surface orientation");
    const VkCompositeAlphaFlagBitsKHR opaque=(caps.supportedCompositeAlpha&VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR)
        ? VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR : VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR;
    NEED(caps.supportedCompositeAlpha&opaque,"no supported opaque or inherited alpha");
    uint32_t num=caps.minImageCount+1;
    if (caps.maxImageCount && num>caps.maxImageCount) num=caps.maxImageCount;
    const VkSwapchainCreateInfoKHR sci={.sType=VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR,
        .surface=p->surface,.minImageCount=num,.imageFormat=p->format.format,.imageColorSpace=p->format.colorSpace,
        .imageExtent=extent,.imageArrayLayers=1,.imageUsage=VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT,
        .imageSharingMode=VK_SHARING_MODE_EXCLUSIVE,.preTransform=VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR,
        .compositeAlpha=opaque,.presentMode=VK_PRESENT_MODE_FIFO_KHR,.clipped=VK_TRUE};
    CHECK(vkCreateSwapchainKHR(p->device,&sci,NULL,&p->swap));
    CHECK(vkGetSwapchainImagesKHR(p->device,p->swap,&p->swapcount,NULL));
    p->swapimages=calloc(p->swapcount,sizeof *p->swapimages);
    NEED(p->swapimages,"swap image allocation");
    CHECK(vkGetSwapchainImagesKHR(p->device,p->swap,&p->swapcount,p->swapimages));
    const VkBufferCreateInfo bc={.sType=VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
        .size=BYTES,.usage=VK_BUFFER_USAGE_TRANSFER_SRC_BIT,.sharingMode=VK_SHARING_MODE_EXCLUSIVE};
    CHECK(vkCreateBuffer(p->device,&bc,NULL,&p->staging));
    VkMemoryRequirements mr;
    vkGetBufferMemoryRequirements(p->device,p->staging,&mr);
    VkMemoryAllocateInfo ma={.sType=VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,.allocationSize=mr.size,
        .memoryTypeIndex=mem_type(p,mr.memoryTypeBits,VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)};
    NEED(ma.memoryTypeIndex!=UINT32_MAX,"no coherent staging memory");
    CHECK(vkAllocateMemory(p->device,&ma,NULL,&p->staging_memory));
    CHECK(vkBindBufferMemory(p->device,p->staging,p->staging_memory,0));
    const VkImageCreateInfo ic={.sType=VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,.imageType=VK_IMAGE_TYPE_2D,
        .format=VK_FORMAT_R16G16B16A16_UNORM,.extent={W,H,1},.mipLevels=1,.arrayLayers=1,
        .samples=VK_SAMPLE_COUNT_1_BIT,.tiling=VK_IMAGE_TILING_OPTIMAL,
        .usage=VK_IMAGE_USAGE_TRANSFER_DST_BIT|VK_IMAGE_USAGE_SAMPLED_BIT,.sharingMode=VK_SHARING_MODE_EXCLUSIVE};
    CHECK(vkCreateImage(p->device,&ic,NULL,&p->texture));
    vkGetImageMemoryRequirements(p->device,p->texture,&mr);
    ma.allocationSize=mr.size; ma.memoryTypeIndex=mem_type(p,mr.memoryTypeBits,VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    NEED(ma.memoryTypeIndex!=UINT32_MAX,"no device-local texture memory");
    CHECK(vkAllocateMemory(p->device,&ma,NULL,&p->texture_memory));
    CHECK(vkBindImageMemory(p->device,p->texture,p->texture_memory,0));
    const VkImageViewCreateInfo vc={.sType=VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,.image=p->texture,
        .viewType=VK_IMAGE_VIEW_TYPE_2D,.format=VK_FORMAT_R16G16B16A16_UNORM,
        .subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1}};
    CHECK(vkCreateImageView(p->device,&vc,NULL,&p->texture_view));
    const VkSamplerCreateInfo sc={.sType=VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,.magFilter=VK_FILTER_NEAREST,
        .minFilter=VK_FILTER_NEAREST,.mipmapMode=VK_SAMPLER_MIPMAP_MODE_NEAREST,
        .addressModeU=VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,.addressModeV=VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
        .addressModeW=VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE};
    CHECK(vkCreateSampler(p->device,&sc,NULL,&p->sampler));
    const VkDescriptorSetLayoutBinding binding={.binding=0,.descriptorType=VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
        .descriptorCount=1,.stageFlags=VK_SHADER_STAGE_FRAGMENT_BIT};
    const VkDescriptorSetLayoutCreateInfo dc={.sType=VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
        .bindingCount=1,.pBindings=&binding};
    CHECK(vkCreateDescriptorSetLayout(p->device,&dc,NULL,&p->desc_layout));
    const VkDescriptorPoolSize psz={VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1};
    const VkDescriptorPoolCreateInfo pc={.sType=VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
        .maxSets=1,.poolSizeCount=1,.pPoolSizes=&psz};
    CHECK(vkCreateDescriptorPool(p->device,&pc,NULL,&p->desc_pool));
    const VkDescriptorSetAllocateInfo da={.sType=VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
        .descriptorPool=p->desc_pool,.descriptorSetCount=1,.pSetLayouts=&p->desc_layout};
    CHECK(vkAllocateDescriptorSets(p->device,&da,&p->desc));
    const VkDescriptorImageInfo tx={.sampler=p->sampler,.imageView=p->texture_view,
        .imageLayout=VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    const VkWriteDescriptorSet dw={.sType=VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,.dstSet=p->desc,
       .dstBinding=0,.descriptorCount=1,.descriptorType=VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,.pImageInfo=&tx};
    vkUpdateDescriptorSets(p->device,1,&dw,0,NULL);
    const VkPushConstantRange range={.stageFlags=VK_SHADER_STAGE_FRAGMENT_BIT,.offset=0,.size=8};
    const VkPipelineLayoutCreateInfo pl={.sType=VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .setLayoutCount=1,.pSetLayouts=&p->desc_layout,.pushConstantRangeCount=1,.pPushConstantRanges=&range};
    CHECK(vkCreatePipelineLayout(p->device,&pl,NULL,&p->layout));
    const VkAttachmentDescription att={.format=p->format.format,.samples=VK_SAMPLE_COUNT_1_BIT,
        .loadOp=VK_ATTACHMENT_LOAD_OP_DONT_CARE,.storeOp=VK_ATTACHMENT_STORE_OP_STORE,
        .stencilLoadOp=VK_ATTACHMENT_LOAD_OP_DONT_CARE,.stencilStoreOp=VK_ATTACHMENT_STORE_OP_DONT_CARE,
        .initialLayout=VK_IMAGE_LAYOUT_UNDEFINED,.finalLayout=VK_IMAGE_LAYOUT_PRESENT_SRC_KHR};
    const VkAttachmentReference ref={0,VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    const VkSubpassDescription sub={.pipelineBindPoint=VK_PIPELINE_BIND_POINT_GRAPHICS,.colorAttachmentCount=1,
        .pColorAttachments=&ref};
    const VkSubpassDependency dep={.srcSubpass=VK_SUBPASS_EXTERNAL,.dstSubpass=0,
        .srcStageMask=VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
        .dstStageMask=VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,.dstAccessMask=VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT};
    const VkRenderPassCreateInfo rp={.sType=VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO,
        .attachmentCount=1,.pAttachments=&att,.subpassCount=1,.pSubpasses=&sub,.dependencyCount=1,.pDependencies=&dep};
    CHECK(vkCreateRenderPass(p->device,&rp,NULL,&p->pass));
    VkShaderModuleCreateInfo mc={.sType=VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,.codeSize=sizeof vertex_code,.pCode=vertex_code};
    CHECK(vkCreateShaderModule(p->device,&mc,NULL,&p->vert));
    mc.codeSize=sizeof fragment_code; mc.pCode=fragment_code;
    CHECK(vkCreateShaderModule(p->device,&mc,NULL,&p->frag));
    const VkPipelineShaderStageCreateInfo shaders[]={
        {.sType=VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,.stage=VK_SHADER_STAGE_VERTEX_BIT,
            .module=p->vert,.pName="main"},
        {.sType=VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,.stage=VK_SHADER_STAGE_FRAGMENT_BIT,
            .module=p->frag,.pName="main"},
    };
    const VkPipelineVertexInputStateCreateInfo vi={.sType=VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    const VkPipelineInputAssemblyStateCreateInfo ia={.sType=VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
        .topology=VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST};
    const VkViewport viewport={0,0,W,H,0,1};
    const VkRect2D rect={{0,0},{W,H}};
    const VkPipelineViewportStateCreateInfo vp={.sType=VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
        .viewportCount=1,.pViewports=&viewport,.scissorCount=1,.pScissors=&rect};
    const VkPipelineRasterizationStateCreateInfo rs={.sType=VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
        .polygonMode=VK_POLYGON_MODE_FILL,.cullMode=VK_CULL_MODE_NONE,.lineWidth=1};
    const VkPipelineMultisampleStateCreateInfo ms={.sType=VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
        .rasterizationSamples=VK_SAMPLE_COUNT_1_BIT};
    const VkPipelineColorBlendAttachmentState blendatt={.colorWriteMask=15};
    const VkPipelineColorBlendStateCreateInfo cb={.sType=VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
        .attachmentCount=1,.pAttachments=&blendatt};
    const VkGraphicsPipelineCreateInfo gp={.sType=VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
        .stageCount=2,.pStages=shaders,.pVertexInputState=&vi,.pInputAssemblyState=&ia,.pViewportState=&vp,
        .pRasterizationState=&rs,.pMultisampleState=&ms,.pColorBlendState=&cb,.layout=p->layout,.renderPass=p->pass};
    CHECK(vkCreateGraphicsPipelines(p->device,VK_NULL_HANDLE,1,&gp,NULL,&p->pipeline));
    const VkCommandPoolCreateInfo cp={.sType=VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,.queueFamilyIndex=p->family,
        .flags=VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT};
    CHECK(vkCreateCommandPool(p->device,&cp,NULL,&p->commands));
    const VkCommandBufferAllocateInfo ca={.sType=VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,.commandPool=p->commands,
        .level=VK_COMMAND_BUFFER_LEVEL_PRIMARY,.commandBufferCount=1};
    CHECK(vkAllocateCommandBuffers(p->device,&ca,&p->cmd));
    const VkSemaphoreCreateInfo sem={.sType=VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    CHECK(vkCreateSemaphore(p->device,&sem,NULL,&p->acquired));
    CHECK(vkCreateSemaphore(p->device,&sem,NULL,&p->ready));
    const VkFenceCreateInfo fc={.sType=VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    CHECK(vkCreateFence(p->device,&fc,NULL,&p->done));
    LOG("VK_KHR_android_surface + VK_KHR_swapchain device=%s format=%d colorspace=%d (SRGB_NONLINEAR) attachment_srgb=%d extent=%ux%u images=%u",
        props.deviceName,p->format.format,p->format.colorSpace,p->srgb,extent.width,extent.height,p->swapcount);
    return p;
fail:
    destroy(p);
    return NULL;
}

static bool draw(Presenter *p,JNIEnv *env,jbyteArray pixels,bool bypass) {
    VkImageView target=VK_NULL_HANDLE;
    VkFramebuffer fb=VK_NULL_HANDLE;
    bool ok=false;
    NEED(p && (*env)->GetArrayLength(env,pixels)==BYTES,"invalid 128x128 RGBA16 buffer");
    uint32_t ix=0;
    VkResult acquired=vkAcquireNextImageKHR(p->device,p->swap,UINT64_C(3000000000),p->acquired,VK_NULL_HANDLE,&ix);
    NEED((acquired==VK_SUCCESS||acquired==VK_SUBOPTIMAL_KHR)&&ix<p->swapcount,"acquire failed %d",acquired);
    void *mapped=NULL;
    CHECK(vkMapMemory(p->device,p->staging_memory,0,BYTES,0,&mapped));
    (*env)->GetByteArrayRegion(env,pixels,0,BYTES,mapped);
    vkUnmapMemory(p->device,p->staging_memory);
    NEED(!(*env)->ExceptionCheck(env),"input buffer transfer threw");
    const VkImageViewCreateInfo vc={.sType=VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,.image=p->swapimages[ix],
        .viewType=VK_IMAGE_VIEW_TYPE_2D,.format=p->format.format,.subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1}};
    CHECK(vkCreateImageView(p->device,&vc,NULL,&target));
    const VkFramebufferCreateInfo fi={.sType=VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO,.renderPass=p->pass,
        .attachmentCount=1,.pAttachments=&target,.width=W,.height=H,.layers=1};
    CHECK(vkCreateFramebuffer(p->device,&fi,NULL,&fb));
    CHECK(vkResetFences(p->device,1,&p->done));
    CHECK(vkResetCommandBuffer(p->cmd,0));
    const VkCommandBufferBeginInfo begin={.sType=VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
        .flags=VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
    CHECK(vkBeginCommandBuffer(p->cmd,&begin));
    VkImageMemoryBarrier barrier={.sType=VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .oldLayout=p->drew?VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL:VK_IMAGE_LAYOUT_UNDEFINED,
        .newLayout=VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
        .srcAccessMask=p->drew?VK_ACCESS_SHADER_READ_BIT:0,.dstAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT,
        .srcQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED,.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED,
        .image=p->texture,.subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1}};
    vkCmdPipelineBarrier(p->cmd,p->drew?VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT:VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
        VK_PIPELINE_STAGE_TRANSFER_BIT,0,0,NULL,0,NULL,1,&barrier);
    const VkBufferImageCopy cp={.imageSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1},.imageExtent={W,H,1}};
    vkCmdCopyBufferToImage(p->cmd,p->staging,p->texture,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,1,&cp);
    barrier.oldLayout=VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL; barrier.newLayout=VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    barrier.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT; barrier.dstAccessMask=VK_ACCESS_SHADER_READ_BIT;
    vkCmdPipelineBarrier(p->cmd,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
        0,0,NULL,0,NULL,1,&barrier);
    const VkRenderPassBeginInfo rb={.sType=VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,.renderPass=p->pass,
        .framebuffer=fb,.renderArea={{0,0},{W,H}}};
    vkCmdBeginRenderPass(p->cmd,&rb,VK_SUBPASS_CONTENTS_INLINE);
    vkCmdBindPipeline(p->cmd,VK_PIPELINE_BIND_POINT_GRAPHICS,p->pipeline);
    vkCmdBindDescriptorSets(p->cmd,VK_PIPELINE_BIND_POINT_GRAPHICS,p->layout,0,1,&p->desc,0,NULL);
    const uint32_t push[2]={p->srgb,bypass};
    vkCmdPushConstants(p->cmd,p->layout,VK_SHADER_STAGE_FRAGMENT_BIT,0,sizeof push,push);
    vkCmdDraw(p->cmd,3,1,0,0);
    vkCmdEndRenderPass(p->cmd);
    CHECK(vkEndCommandBuffer(p->cmd));
    const VkPipelineStageFlags wait=VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    const VkSubmitInfo sub={.sType=VK_STRUCTURE_TYPE_SUBMIT_INFO,.waitSemaphoreCount=1,
        .pWaitSemaphores=&p->acquired,.pWaitDstStageMask=&wait,.commandBufferCount=1,.pCommandBuffers=&p->cmd,
        .signalSemaphoreCount=1,.pSignalSemaphores=&p->ready};
    CHECK(vkQueueSubmit(p->queue,1,&sub,p->done));
    const VkPresentInfoKHR pr={.sType=VK_STRUCTURE_TYPE_PRESENT_INFO_KHR,.waitSemaphoreCount=1,
        .pWaitSemaphores=&p->ready,.swapchainCount=1,.pSwapchains=&p->swap,.pImageIndices=&ix};
    VkResult presented=vkQueuePresentKHR(p->queue,&pr);
    NEED(presented==VK_SUCCESS||presented==VK_SUBOPTIMAL_KHR,"present failed %d",presented);
    CHECK(vkWaitForFences(p->device,1,&p->done,VK_TRUE,UINT64_C(3000000000)));
    CHECK(vkQueueWaitIdle(p->queue));
    p->drew=true;
    ok=true;
    LOG("vkQueuePresentKHR frame fixture=%s image=%u",bypass?"intentional-bad-tag":"gamma2.4->sRGB",ix);
fail:
    if (p && !ok) vkDeviceWaitIdle(p->device);
    if (fb) vkDestroyFramebuffer(p->device,fb,NULL);
    if (target) vkDestroyImageView(p->device,target,NULL);
    return ok;
}

JNIEXPORT jlong JNICALL Java_dev_hdr210_surface_ProbeActivity_nativeCreate(JNIEnv *env,jclass cls,jobject win,jboolean force_unorm) {
    (void)cls;
    return (jlong)(intptr_t)create(env,win,force_unorm!=JNI_FALSE);
}
JNIEXPORT jboolean JNICALL Java_dev_hdr210_surface_ProbeActivity_nativeDraw(JNIEnv *env,jclass cls,jlong ptr,
        jbyteArray pixels,jboolean bad) {
    (void)cls;
    return draw((Presenter *)(intptr_t)ptr,env,pixels,bad!=JNI_FALSE)?JNI_TRUE:JNI_FALSE;
}
JNIEXPORT void JNICALL Java_dev_hdr210_surface_ProbeActivity_nativeDestroy(JNIEnv *env,jclass cls,jlong ptr) {
    (void)env; (void)cls;
    destroy((Presenter *)(intptr_t)ptr);
}
