#ifndef HDR210_PQ_OUTPUT_H
#define HDR210_PQ_OUTPUT_H
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include <vulkan/vulkan.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Independent leaf for the G8 private HDR projection. 400 nit describes the
 * profile, NOT measured panel brightness, the movie's MaxCLL or a scene target. */
enum {
    PQW_G8_400NIT_PROFILE_V1 = 0x47383431,
    PQW_DISPLAY_LINEAR_BT2020_D65 = 0x42543230,
    PQW_DATASPACE_BT2020_PQ = 163971072,
    PQW_MAX_SURFACE_PAIRS = 256
};
typedef enum {
    PQW_OK, PQW_BAD_ARGUMENT, PQW_NO_COLORSPACE_EXTENSION, PQW_NO_SWAPCHAIN_EXTENSION,
    PQW_NO_DISPLAY_HDR10, PQW_NO_PRESENT_QUEUE, PQW_NO_EXACT_COLOR_PAIR,
    PQW_BAD_SURFACE_CAPS, PQW_BAD_SURFACE_EXTENT, PQW_BAD_LAYER_DATASPACE,
    PQW_BAD_SOURCE_FORMAT, PQW_BAD_REFERENCE_PROFILE, PQW_INVALID_FRAME_ORDER,
    PQW_VULKAN_FAILURE
} PqwStatus;
const char *pqw_status_name(PqwStatus status);

typedef struct {
    bool display_hdr10; /* active mode where API exposes it, otherwise display-wide */
    bool colorspace_extension_enabled; /* enabled on the instance, not just enumerated */
    bool swapchain_extension_enabled;  /* enabled on the logical device */
} PqwRequirements;

typedef struct {
    VkSurfaceFormatKHR pair;
    VkSurfaceCapabilitiesKHR caps;
    VkExtent2D extent;
    VkResult query_result;
    VkCompositeAlphaFlagBitsKHR alpha;
    bool formats_known,caps_known;
    uint32_t pairs_count;
    VkSurfaceFormatKHR pairs[PQW_MAX_SURFACE_PAIRS]; /* local-only diagnostics */
} PqwSurface;

bool pqw_is_hdr10_pair(VkSurfaceFormatKHR pair);
PqwStatus pqw_select_surface(PqwSurface *out, PqwRequirements requirements, bool present_queue,
                              VkExtent2D expected, const VkSurfaceCapabilitiesKHR *caps,
                              uint32_t count, const VkSurfaceFormatKHR *pairs);
PqwStatus pqw_query_surface(PqwSurface *out, PqwRequirements requirements,
                             VkPhysicalDevice device, uint32_t family, VkSurfaceKHR surface,
                             VkExtent2D expected);
bool pqw_swapchain_info(VkSwapchainCreateInfoKHR *out, const PqwSurface *surface,
                         VkSurfaceKHR window);

typedef struct {
    uint64_t epoch;
    VkImageView view;
    VkFormat format;
    VkImageLayout layout;
    VkExtent2D extent;
    uint32_t profile; /* verified by graph constructing the in-memory profile; never inferred from surface */
    uint32_t domain;
    float reference_nits;
} PqwSource;
PqwStatus pqw_validate_source(const PqwSource *source, VkExtent2D output);

typedef struct {
    const uint32_t *words;
    size_t bytes;
} PqwSpirv;

/* Owned by integration caller. Producer view and output framebuffers are
 * borrowed/owned by integration; retire references before destruction. Do not
 * copy a live struct. This module neither creates VkDevice nor calls the queue. */
typedef struct {
    VkDevice dev;
    VkRenderPass render_pass;
    VkDescriptorSetLayout set_layout;
    VkDescriptorPool set_pool;
    VkDescriptorSet sampled;
    VkPipelineLayout layout;
    VkPipeline pipeline;
    VkExtent2D extent;
    PqwSource source;
    VkResult last_result;
} PqwEncoder;

/* Pass freshly zero-initialized storage. Pass only approved/pinned SPIR-V
 * built from paired pq.vert/pq.frag. Only PRESENT or test transfer final. */
PqwStatus pqw_encoder_init(PqwEncoder *encoder, VkDevice device, const PqwSource *source,
                            VkSurfaceFormatKHR target, VkExtent2D extent, VkImageLayout final_layout,
                            PqwSpirv vertex, PqwSpirv fragment);
PqwStatus pqw_encoder_framebuffer(PqwEncoder *encoder, VkImageView target, VkFramebuffer *result);
/* Requires producer write→fragment read visibility and agreed shader-read
 * layout on the same graphics queue. Does not transition the borrowed view. */
PqwStatus pqw_encoder_record(const PqwEncoder *encoder, VkCommandBuffer command,
                             VkFramebuffer target, const PqwSource *fresh_source);
void pqw_encoder_destroy(PqwEncoder *encoder);

typedef struct {
    uint64_t epoch;
    VkSurfaceFormatKHR pair;
    VkExtent2D extent;
    uint32_t present_attempts, qualified_submissions, last_ordinal, pending_ordinal;
    int32_t created_dataspace, pre_dataspace, post_dataspace;
    VkResult raw_result;
    bool closed, started;
} PqwEvidence;
/* Queue SUCCESS is not observed display timing. This adapter deliberately
 * sends no metadata; maintain full-range RGB codes without source SEI reuse. */
PqwStatus pqw_evidence_init(PqwEvidence *e, uint64_t epoch, const PqwSurface *surface,
                            int32_t producer_dataspace);
PqwStatus pqw_before_present(PqwEvidence *e, uint64_t epoch, uint32_t ordinal,
                             int32_t producer_dataspace);
PqwStatus pqw_after_present(PqwEvidence *e, uint64_t epoch, uint32_t ordinal, VkResult queue_result,
                            int32_t producer_dataspace);

#ifdef __ANDROID__
struct ANativeWindow;
int32_t pqw_android_dataspace(struct ANativeWindow *window);
#endif
#ifdef __cplusplus
}
#endif
#endif
