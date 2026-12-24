/* SPDX-License-Identifier: MIT */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <libavcodec/dovi_rpu.h>
#include <libavutil/mem.h>
#define CHECK(x) do { if(!(x)){fprintf(stderr,"%d: %s\n",__LINE__,#x);exit(1);} } while(0)
static size_t read_file(const char *path,uint8_t *dst){
    FILE *f=fopen(path,"rb");CHECK(f);
    size_t n=fread(dst,1,65536,f);fclose(f);return n;
}
int main(int argc,char **argv){
    CHECK(argc==3);
    uint8_t good[65536+64]={0},reuse[65536+64]={0},bad[65536+64]={0};
    size_t n=read_file(argv[1],good),m=read_file(argv[2],reuse);
    DOVIContext ctx={0},peer={0};
    AVDOVIMetadata *before=NULL,*after=NULL,*other=NULL;
    int strict=AV_EF_CRCCHECK|AV_EF_EXPLODE;
    CHECK(ff_dovi_rpu_parse_hevc_atomic(&ctx,good,n,strict)==0);
    int size=ff_dovi_get_metadata(&ctx,&before);CHECK(size>0);
    ff_dovi_ctx_replace(&peer,&ctx);
    memcpy(bad,good,n); bad[n-6]^=1; /* CRC invalid after partial parser writes */
    CHECK(ff_dovi_rpu_parse_hevc_atomic(&ctx,bad,n,strict)<0);
    CHECK(ff_dovi_get_metadata(&ctx,&after)==size);
    CHECK(!memcmp(after,before,size));
    CHECK(ff_dovi_get_metadata(&peer,&other)==size);
    CHECK(!memcmp(other,before,size));
    av_free(after); after=NULL; av_free(other);other=NULL;
    CHECK(ff_dovi_rpu_parse_hevc_atomic(&ctx,reuse,m,strict)==0);
    CHECK(ff_dovi_get_metadata(&ctx,&after)>0);
    CHECK(!memcmp(av_dovi_get_mapping(after),av_dovi_get_mapping(before),sizeof(AVDOVIDataMapping)));
    CHECK(ff_dovi_get_metadata(&peer,&other)==size);
    CHECK(!memcmp(other,before,size));
    av_free(after);av_free(other);av_free(before);
    ff_dovi_ctx_flush(&ctx);
    CHECK(ff_dovi_rpu_parse_hevc_atomic(&ctx,reuse,m,strict)<0);
    CHECK(ff_dovi_get_metadata(&ctx,&after)==0);
    ff_dovi_ctx_unref(&peer);ff_dovi_ctx_unref(&ctx);
    puts("Valid -> malformed after partial parse -> reuse: prior mapping, peer state unchanged; flush rejects stale reuse");
}
