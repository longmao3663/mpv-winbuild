/* SPDX-License-Identifier: MIT
 * Real client API initialization, native P7 software decode and GPU playback
 * on a caller-supplied isolated X11/Vulkan desktop. No audio or user config. */
#include <mpv/client.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

#define REQUIRE(x) do { if (!(x)) { fprintf(stderr,"require line %d: %s\n",__LINE__,#x); goto fail; } } while (0)
#define OPT(name,value) REQUIRE(mpv_set_option_string(m,(name),(value))>=0)

static int get_flag(mpv_handle *m,const char *name)
{
    int b=0;
    return mpv_get_property(m,name,MPV_FORMAT_FLAG,&b)>=0 && b;
}
static double now(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC,&t);
    return t.tv_sec + t.tv_nsec*1e-9;
}
static int ready(mpv_handle *m,double target)
{
    double deadline=now()+20;
    while(now()<deadline) {
        const mpv_event *event=mpv_wait_event(m,.1);
        if (event->event_id==MPV_EVENT_SHUTDOWN || event->event_id==MPV_EVENT_END_FILE)
            return 0;
        double pts=-100;
        if (get_flag(m,"vo-configured") && !get_flag(m,"seeking") &&
            get_flag(m,"video-frame-info/dolby-vision-el-associated") &&
            get_flag(m,"video-frame-info/dolby-vision-mapped-metadata") &&
            mpv_get_property(m,"time-pos",MPV_FORMAT_DOUBLE,&pts)>=0 &&
            fabs(pts-target)<.09) {
            printf("libmpv active EL at %.3fs\n",pts);
            return 1;
        }
    }
    return 0;
}
int main(int argc,char **argv)
{
    if (argc!=2) {
        fprintf(stderr,"usage: libmpv-smoke synthetic-p7fel.mp4\n");
        return 1;
    }
    mpv_handle *m=NULL;
    REQUIRE(mpv_client_api_version() == MPV_MAKE_VERSION(2,7));
    m=mpv_create();
    REQUIRE(m);
    OPT("config","no");OPT("load-scripts","no");
    OPT("vo","gpu-next");OPT("gpu-api","vulkan");OPT("gpu-context","x11vk");
    OPT("geometry","384x256");OPT("hwdec","no");OPT("audio","no");
    OPT("ao","null");OPT("osc","no");OPT("osd-level","0");
    OPT("pause","yes");OPT("keep-open","yes");OPT("terminal","no");
    REQUIRE(mpv_initialize(m)>=0);
    const char *load[]={"loadfile",argv[1],NULL};
    REQUIRE(mpv_command(m,load)>=0);
    REQUIRE(ready(m,0.0));
    const char *seek[]={"seek","0.625","absolute+exact",NULL};
    REQUIRE(mpv_command(m,seek)>=0);
    REQUIRE(ready(m,.625));
    mpv_terminate_destroy(m);
    puts("PASS libmpv API 2.7 actual native GPU P7 FEL playback and seek");
    return 0;
fail:
    if (m) mpv_terminate_destroy(m);
    return 1;
}
