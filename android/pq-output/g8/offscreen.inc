/* Uses the same encoder, inputs, shaders and framebuffer creation as the
 * Android path; only the target is an offscreen image with transfer layout. */
#include "../android-pq-output/common.inc"
static struct G8PqProof {
    struct Image image[2];
    struct Buffer pixels[2];
    PqwEncoder encoder[2];
    VkFramebuffer fb[2];
    VkExtent2D size[2];
} pq_proof;

static void g8_pq_proof_open(const char *assets,bool small)
{
    const PqwSource src=g8_pq_source(1);
    struct Bytes vert,frag;
    g8_pq_shaders(assets,&vert,&frag);
    const VkFormat formats[]={VK_FORMAT_A2B10G10R10_UNORM_PACK32,VK_FORMAT_A2R10G10B10_UNORM_PACK32};
    for (unsigned i=0;i<2;++i) {
        const VkExtent2D size=small ? (VkExtent2D){SOURCE_W/5,SOURCE_H/5} : src.extent;
        pq_proof.size[i]=size;
        image(pq_proof.image+i,size.width,size.height,formats[i],true,false);
        const VkSurfaceFormatKHR encode={formats[i],VK_COLOR_SPACE_HDR10_ST2084_EXT};
        PqwStatus rc=pqw_encoder_init(pq_proof.encoder+i,dev,&src,encode,size,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                     g8_spv(vert),g8_spv(frag));
        if (rc!=PQW_OK) error(1,"headless PQ encoder: %s vk=%d",pqw_status_name(rc),pq_proof.encoder[i].last_result);
        rc=pqw_encoder_framebuffer(pq_proof.encoder+i,pq_proof.image[i].view,pq_proof.fb+i);
        if (rc!=PQW_OK) error(1,"headless PQ framebuffer: %s",pqw_status_name(rc));
        buffer(pq_proof.pixels+i,(VkDeviceSize)size.width*size.height*4,VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    }
    free(vert.p); free(frag.p);
}

static void g8_pq_proof_render(void)
{
    const PqwSource src=g8_pq_source(1);
    for (unsigned i=0;i<2;++i) {
        if (pqw_encoder_record(pq_proof.encoder+i,cmd,pq_proof.fb[i],&src)!=PQW_OK)
            error(1,"headless PQ command rejected");
        const VkExtent2D s=pq_proof.size[i];
        const VkBufferImageCopy region={.imageSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1},
                                        .imageExtent={s.width,s.height,1}};
        vkCmdCopyImageToBuffer(cmd,pq_proof.image[i].id,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                               pq_proof.pixels[i].id,1,&region);
        const VkBufferMemoryBarrier b={.sType=VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER,
            .srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT,.dstAccessMask=VK_ACCESS_HOST_READ_BIT,
            .srcQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED,.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED,
            .buffer=pq_proof.pixels[i].id,.size=VK_WHOLE_SIZE};
        vkCmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_HOST_BIT,0,
                             0,NULL,1,&b,0,NULL);
    }
}

static void g8_pq_proof_write(FILE **out)
{
    for (unsigned i=0;i<2;++i) {
        const size_t size=(size_t)pq_proof.size[i].width*pq_proof.size[i].height*4;
        if (fwrite(pq_proof.pixels[i].ptr,1,size,out[i])!=size) error(1,"headless PQ witness write failed");
    }
}

static void g8_pq_proof_close(void)
{
    for (unsigned i=0;i<2;++i) {
        vkDestroyFramebuffer(dev,pq_proof.fb[i],NULL);
        pqw_encoder_destroy(pq_proof.encoder+i);
        vkDestroyImageView(dev,pq_proof.image[i].view,NULL);
        vkDestroyImage(dev,pq_proof.image[i].id,NULL);
        vkFreeMemory(dev,pq_proof.image[i].mem,NULL);
        vkUnmapMemory(dev,pq_proof.pixels[i].mem);
        vkDestroyBuffer(dev,pq_proof.pixels[i].id,NULL);
        vkFreeMemory(dev,pq_proof.pixels[i].mem,NULL);
    }
}
