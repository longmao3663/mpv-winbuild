#ifndef HDR210_PQ_DIAGNOSTIC_H
#define HDR210_PQ_DIAGNOSTIC_H
#include "pq_output.h"
#include <limits.h>

/* Versioned allowlist; no source paths, device name, handles, epoch or clocks
 * in the exported wire. The owning worker reads this after start/failure. */
enum PqdField {
    Q_SCHEMA,Q_STAGE,Q_STATUS,Q_VK,Q_INST_EXT,Q_DEV_EXT,Q_MAINT,Q_PAIRS,Q_EXACT_PAIRS,
    Q_FMT,Q_SPACE,Q_ALPHA_MASK,Q_ALPHA_CHOSEN,Q_USAGE,Q_TRANSFORM,Q_W,Q_H,
    Q_DS_CREATE,Q_DS_PRE,Q_DS_POST,Q_WINDOW_FMT,Q_GRAPH_FMT,Q_CLEANUP,Q_ATTEMPTS,Q_QUALIFIED,
    PQD_WORDS
};
enum PqdStage {
    D_NONE,D_START_GUARD,D_DISPLAY_GATE,D_NATIVE_WINDOW,D_INSTANCE_EXTENSIONS,D_INSTANCE_CREATE,
    D_ANDROID_SURFACE,D_PHYSICAL_DEVICE,D_QUEUE_FAMILY,D_TV2_LIMITS,D_DEVICE_EXTENSIONS,D_MAINTENANCE_FEATURE,
    D_DEVICE_CREATE,D_GRAPH_INIT,D_GRAPH_IMAGE,D_GRAPH_TV2,D_SURFACE_PAIRS,D_SURFACE_CAPS,
    D_SWAPCHAIN_CREATE,D_DATASPACE_CREATE,D_SWAPCHAIN_IMAGES,D_WINDOW_PIPELINE,D_READY,D_DISPLAY_EPOCH,
    D_ACQUIRE,D_ANALYZE,D_RECORD,D_QUEUE_RENDER,D_DATASPACE_PRE,D_PRESENT,D_DATASPACE_POST,D_QUALIFIED
};
enum PqdCleanup { D_CLEANUP_NOT_NEEDED=1,D_CLEANUP_CONFIRMED=2,D_CLEANUP_UNCERTAIN=3 };
typedef struct { uint64_t epoch; int64_t word[PQD_WORDS]; } PqwDiagnostic;
static inline void pqd_start(PqwDiagnostic *d,uint64_t epoch) {
    d->epoch=epoch;
    for (unsigned i=0;i<PQD_WORDS;++i) d->word[i]=-1;
    d->word[Q_SCHEMA]=1;
    d->word[Q_STAGE]=D_START_GUARD;
    d->word[Q_VK]=INT32_MIN;
}
/* Update phase without discarding already checked window attributes. */
static inline void pqd_at(PqwDiagnostic *d,enum PqdStage stage) {
    d->word[Q_STAGE]=stage;
    d->word[Q_STATUS]=-1;
    d->word[Q_VK]=INT32_MIN;
}
static inline void pqd_surface(PqwDiagnostic *d,const PqwSurface *s,PqwStatus status) {
    pqd_at(d,status==PQW_BAD_SURFACE_CAPS || status==PQW_BAD_SURFACE_EXTENT ? D_SURFACE_CAPS : D_SURFACE_PAIRS);
    d->word[Q_STATUS]=status;
    if (s->query_result!=VK_SUCCESS) d->word[Q_VK]=s->query_result;
    if (s->formats_known) {
        d->word[Q_PAIRS]=s->pairs_count;
        d->word[Q_EXACT_PAIRS]=0;
        for (uint32_t i=0;i<s->pairs_count;++i)
            if (pqw_is_hdr10_pair(s->pairs[i])) ++d->word[Q_EXACT_PAIRS];
    }
    if (s->caps_known) {
        d->word[Q_ALPHA_MASK]=s->caps.supportedCompositeAlpha;
        d->word[Q_USAGE]=s->caps.supportedUsageFlags;
        d->word[Q_TRANSFORM]=s->caps.supportedTransforms;
        d->word[Q_W]=s->caps.currentExtent.width==UINT32_MAX ? -1 : (int64_t)s->caps.currentExtent.width;
        d->word[Q_H]=s->caps.currentExtent.height==UINT32_MAX ? -1 : (int64_t)s->caps.currentExtent.height;
    }
    if (pqw_is_hdr10_pair(s->pair)) {
        d->word[Q_FMT]=s->pair.format;
        d->word[Q_SPACE]=s->pair.colorSpace;
        d->word[Q_ALPHA_CHOSEN]=s->alpha;
    }
}
#endif
