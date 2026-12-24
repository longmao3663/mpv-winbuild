/* SPDX-License-Identifier: MIT */
/* Local regression harness; synthetic HEVC with public test RPU. */
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include <stdlib.h>
#include <libavformat/avformat.h>
#include <libavcodec/avcodec.h>
#include <libavutil/dovi_meta.h>
#include <libavutil/error.h>

#define CHECK(x) do { if(!(x)){fprintf(stderr,"%d: %s\n",__LINE__,#x);exit(1);} } while(0)
typedef struct Counts { int frames, metadata, raw, blocks, valid, stale, missed_raw, recovery; } Counts;
static int inspect(AVFrame *frame, Counts *c) {
    c->frames++;
    AVFrameSideData *raw=av_frame_get_side_data(frame,AV_FRAME_DATA_DOVI_RPU_BUFFER);
    AVFrameSideData *sd=av_frame_get_side_data(frame,AV_FRAME_DATA_DOVI_METADATA);
    if(raw && raw->size){c->raw++; if(sd && c->missed_raw)c->recovery++;}
    else c->missed_raw++;
    if(!sd)return 0;
    c->metadata++;
    if(!raw||!raw->size)c->stale++;
    CHECK(sd->size>=sizeof(AVDOVIMetadata));
    const AVDOVIMetadata *meta=(void*)sd->data;
    CHECK(meta->ext_block_size==sizeof(AVDOVIDmData));
    CHECK(meta->num_ext_blocks>=0 && meta->num_ext_blocks<=AV_DOVI_MAX_EXT_BLOCKS);
    CHECK(meta->ext_block_offset+meta->ext_block_size*meta->num_ext_blocks<=sd->size);
    for(int i=0;i<meta->num_ext_blocks;i++) {
        const AVDOVIDmData *dm=av_dovi_get_ext(meta,i);
        c->blocks++;
        (void)dm;
        c->valid++;
    }
    return 0;
}
static void drain(AVCodecContext *ctx, AVFrame *fr, Counts *c) {
    int rc;
    while((rc=avcodec_receive_frame(ctx,fr))==0){
        inspect(fr,c);
        av_frame_unref(fr);
    }
    CHECK(rc==AVERROR(EAGAIN) || rc==AVERROR_EOF);
}
static Counts play(AVCodecContext **decoder,const char *path){
    AVFormatContext *format=NULL;
    CHECK(avformat_open_input(&format,path,NULL,NULL)>=0);
    CHECK(avformat_find_stream_info(format,NULL)>=0);
    int stream=av_find_best_stream(format,AVMEDIA_TYPE_VIDEO,-1,-1,NULL,0);
    CHECK(stream>=0);
    if(!*decoder){
        const AVCodec *codec=avcodec_find_decoder(format->streams[stream]->codecpar->codec_id);
        CHECK(codec!=NULL); *decoder=avcodec_alloc_context3(codec);
        CHECK(*decoder!=NULL);
        CHECK(avcodec_parameters_to_context(*decoder,format->streams[stream]->codecpar)>=0);
        (*decoder)->thread_count=getenv("DV_TEST_THREADS")?atoi(getenv("DV_TEST_THREADS")):1;
        (*decoder)->thread_type=FF_THREAD_FRAME;
        CHECK(avcodec_open2(*decoder,codec,NULL)>=0);
    }
    AVPacket *pkt=av_packet_alloc(); AVFrame *fr=av_frame_alloc();
    CHECK(pkt && fr);
    Counts c={0};
    while(av_read_frame(format,pkt)>=0){
        if(pkt->stream_index==stream){
            CHECK(avcodec_send_packet(*decoder,pkt)>=0);
            drain(*decoder,fr,&c);
        }
        av_packet_unref(pkt);
    }
    CHECK(avcodec_send_packet(*decoder,NULL)>=0);
    drain(*decoder,fr,&c);
    av_frame_free(&fr); av_packet_free(&pkt);
    avformat_close_input(&format);
    CHECK(c.frames>0);
    printf("%s: frames=%d metadata=%d raw=%d blocks=%d verified=%d metadata_without_raw=%d\n",path,c.frames,c.metadata,c.raw,c.blocks,c.valid,c.stale);
    return c;
}
int main(int argc,char **argv){
    CHECK(argc==3 || argc==4 || argc==5);
    AVCodecContext *decoder=NULL;
    Counts first=play(&decoder,argv[1]);
    CHECK(first.metadata>0 && first.raw>0 && first.valid>0);
    avcodec_flush_buffers(decoder);
    Counts second=play(&decoder,argv[2]);
    CHECK(second.metadata==0 && second.raw==0 && second.blocks==0);
    if(argc>=4){
        avcodec_flush_buffers(decoder);
        Counts third=play(&decoder,argv[3]);
        CHECK(third.raw==third.frames-(argc==5?2:1));
        CHECK(third.recovery>0);
#ifdef EXPECT_STALE
        CHECK(third.stale>0);
        puts("Stock stale metadata reproduced after invalid RPU");
#else
        CHECK(third.stale==(argc==5?1:0));
        CHECK(third.metadata==third.frames-1);
        puts(argc==5 ? "Malformed frame suppressed, explicit reuse and legal no-RPU frame retained"
                     : "Malformed RPU rejected: no stale metadata, subsequent good RPU recovered");
#endif
    }
    avcodec_free_context(&decoder);
    return 0;
}
