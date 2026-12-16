/* Included into the exact, independent G8 HDR projection, not stock SDR. */
#include "../android-pq-output/pq_output.h"
#include "../android-hw-codec/planes.h"

static PqwSource g8_pq_source(uint64_t epoch)
{
    _Static_assert(HDR_TEST_PEAK==400,"run the offscreen oracle before introducing new profile scales");
    const struct Image *p=im+FINAL;
    return (PqwSource){.epoch=epoch,.view=p->view,.format=p->fmt,
        .layout=VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,.extent={p->w,p->h},
        .profile=PQW_G8_400NIT_PROFILE_V1,.domain=PQW_DISPLAY_LINEAR_BT2020_D65,
        .reference_nits=HDR_TEST_PEAK};
}

static struct Bytes g8_pq_shader(const char *assets,const char *name,const char *sha)
{
    struct Bytes b=open_bytes(assets,name,2u<<20);
    uint8_t hash[G6_SHA_SIZE];
    g6_sha256(b.p,b.n,hash);
    static const char hex[]="0123456789abcdef";
    for (unsigned i=0;i<G6_SHA_SIZE;++i)
        if (hex[hash[i]>>4]!=sha[2*i] || hex[hash[i]&15]!=sha[2*i+1]) {
            free(b.p); error(1,"PQ shader hash mismatch %s",name);
        }
    return b;
}
static void g8_pq_shaders(const char *assets,struct Bytes *vert,struct Bytes *frag)
{
    *vert=g8_pq_shader(assets,"PQ_WSI_VERT.spv","afd1d25e59963c5cf80f12eb849f393afc00771093293e6e1ca0aa87860cce98");
    *frag=g8_pq_shader(assets,"PQ_WSI_FRAG.spv","23b453712779b24f692c69248ec488eae8b0745c09c53113b35093ba44347c0e");
}
static PqwSpirv g8_spv(struct Bytes b) { return (PqwSpirv){(const uint32_t *)b.p,b.n}; }
