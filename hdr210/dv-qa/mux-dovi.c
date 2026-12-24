/* SPDX-License-Identifier: MIT */
/* QA fixture muxer: combine generated pixel streams and public test metadata. */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <libavutil/mem.h>
#include <libavutil/dovi_meta.h>
#include <libavutil/mathematics.h>
#include <libavformat/avformat.h>
#include <libavcodec/packet.h>
#include <libavcodec/codec_par.h>

#define CHECK(op) do { int rc_=(op); if(rc_<0) { char b[256]; av_strerror(rc_,b,sizeof b); fprintf(stderr,"%s: %s\n",#op,b); goto fail; } } while(0)
int main(int argc, char **argv) {
    if (argc != 5 && argc != 6) {
        fprintf(stderr,"usage: %s input.hevc output.mp4 profile compat [el.mp4]\n",argv[0]); return 2;
    }
    AVFormatContext *in=NULL, *out=NULL, *el=NULL;
    AVPacket *pkt=av_packet_alloc();
    int profile=atoi(argv[3]),compat=atoi(argv[4]), result=1;
    CHECK(avformat_open_input(&in,argv[1],NULL,NULL));
    CHECK(avformat_find_stream_info(in,NULL));
    CHECK(avformat_alloc_output_context2(&out,NULL,"mp4",argv[2]));
    out->strict_std_compliance = FF_COMPLIANCE_UNOFFICIAL;
    AVStream *s=avformat_new_stream(out,NULL);
    if(!s || !pkt) goto fail;
    AVCodecParameters *par=s->codecpar;
    CHECK(avcodec_parameters_copy(par,in->streams[0]->codecpar));
    par->codec_tag=0;
    av_packet_side_data_remove(par->coded_side_data,&par->nb_coded_side_data,AV_PKT_DATA_DOVI_CONF);
    size_t n=0;
    AVDOVIDecoderConfigurationRecord *cfg=av_dovi_alloc(&n);
    if(!cfg) goto fail;
    cfg->dv_version_major=1;
    cfg->dv_version_minor=0;
    cfg->dv_profile=profile;
    cfg->dv_level=3;
    cfg->rpu_present_flag=1;
    cfg->bl_present_flag=1;
    cfg->el_present_flag=profile==7;
    cfg->dv_bl_signal_compatibility_id=compat;
    if(!av_packet_side_data_add(&par->coded_side_data,&par->nb_coded_side_data,AV_PKT_DATA_DOVI_CONF,(uint8_t*)cfg,n,0)) {
        av_free(cfg); goto fail;
    }
    if(argc==6) {
        CHECK(avformat_open_input(&el,argv[5],NULL,NULL));
        CHECK(avformat_find_stream_info(el,NULL));
        AVCodecParameters *e=el->streams[0]->codecpar;
        if(e->extradata_size<=0) goto fail;
        uint8_t *buf=av_memdup(e->extradata,e->extradata_size);
        if(!buf) goto fail;
        if(!av_packet_side_data_add(&par->coded_side_data,&par->nb_coded_side_data,AV_PKT_DATA_HEVC_CONF,buf,e->extradata_size,0)) {
            av_free(buf); goto fail;
        }
    }
    s->time_base=(AVRational){1,24000};
    s->avg_frame_rate=(AVRational){24,1};
    CHECK(avio_open(&out->pb,argv[2],AVIO_FLAG_WRITE));
    CHECK(avformat_write_header(out,NULL));
    int64_t frame=0;
    while(av_read_frame(in,pkt)>=0) {
        if(pkt->stream_index!=0) {av_packet_unref(pkt);continue;}
        pkt->stream_index=0; pkt->pos=-1;
        pkt->pts=pkt->dts=av_rescale_q(frame,(AVRational){1,24},s->time_base);
        pkt->duration=av_rescale_q(1,(AVRational){1,24},s->time_base);
        frame++;
        CHECK(av_interleaved_write_frame(out,pkt));
        av_packet_unref(pkt);
    }
    CHECK(av_write_trailer(out));
    printf("%s: %lld packets, P%d, compatibility %d\n",argv[2],(long long)frame,profile,compat);
    result=0;
fail:
    av_packet_free(&pkt);
    avformat_close_input(&in);
    avformat_close_input(&el);
    if(out) { if(out->pb) avio_closep(&out->pb); avformat_free_context(out); }
    return result;
}
