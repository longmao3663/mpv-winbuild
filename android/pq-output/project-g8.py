#!/usr/bin/env python3
"""Build an isolated G8 HDR→PQ bridge. Never edit either source worktree."""
from pathlib import Path
import argparse
import shutil
import subprocess
import sys
import tempfile

HERE = Path(__file__).resolve().parent
sys.path.insert(0,str(HERE/"g8"))
from instrument import instrument
MAPPER = "cb113f8fad1db1b976176318f74ae1117be18753"
def edit(path, *patches):
    if not path.is_file() or path.is_symlink() or path.stat().st_nlink != 1:
        raise ValueError("not a new standalone projection file: "+str(path))
    text=path.read_text()
    for old,new in patches:
        if text.count(old)!=1:
            raise ValueError(f"{path.name}: expected one anchor {old!r}")
        text=text.replace(old,new,1)
    path.write_text(text)

def replace_block(path, beginning, end, new):
    text=path.read_text()
    start=text.index(beginning)
    stop=text.index(end,start+len(beginning))
    edit(path,(text[start:stop],new))

def project(producer, mapper, out):
    if out.exists() or out.is_symlink() or any(out.is_relative_to(src) for src in (producer,mapper,HERE)):
        raise ValueError("choose a new projection destination outside source trees")
    with tempfile.TemporaryDirectory(dir=out.parent,prefix=".mapped-source-") as d:
        m=Path(d)
        for f in ("project-preview.py","pq-preview-profile.inc"):
            (m/f).write_bytes(subprocess.check_output(
                ["git","-C",str(mapper),"show",f"{MAPPER}:tools/android-mapped-pq/{f}"]))
        subprocess.run([sys.executable,"-B",str(m/"project-preview.py"),str(producer),str(out)],check=True)
    dst=out/"tools/android-pq-output"
    dst.mkdir(mode=0o700)
    for f in ("pq_output.h","pq_output.c","pq_diagnostic.h"):
        shutil.copyfile(HERE/f,dst/f)
    for f in ("common.inc","offscreen.inc","window-pipeline.inc","NativeHdrPreview.java","diagnostic.inc","diagnostics_export.inc"):
        shutil.copyfile(HERE/"g8"/f,dst/f)

    render=out/"tools/android-render/render.c"
    edit(render,('VK_KHR_GET_SURFACE_CAPABILITIES_2_EXTENSION_NAME,VK_EXT_SURFACE_MAINTENANCE_1_EXTENSION_NAME};',
                 'VK_KHR_GET_SURFACE_CAPABILITIES_2_EXTENSION_NAME,VK_EXT_SURFACE_MAINTENANCE_1_EXTENSION_NAME,\n        VK_EXT_SWAPCHAIN_COLOR_SPACE_EXTENSION_NAME};'))

    host=out/"tools/android-file-preview/host.inc"
    edit(host,
        ('#include "../android-file-preview/state.h"', '#include "../android-file-preview/state.h"\n#include "../android-pq-output/offscreen.inc"'),
        ('if (argc!=6)', 'if (argc!=9)'),
        ('NEW_RGBA16F NEW_LUT_LE16 < file.p010','NEW_RGBA16F NEW_LUT_LE16 NEW_RGB10A2 NEW_BGR10A2 full|preview < file.p010'),
        ('    if (!plan || !proof || !frames || !luts)',
         '''    FILE *pq[]={fopen(argv[6],"wbx"),fopen(argv[7],"wbx")};
    const bool small=!strcmp(argv[8],"preview");
    if ((!small && strcmp(argv[8],"full")) || !pq[0] || !pq[1])
        error(1,"invalid PQ witness arguments");
    if (!plan || !proof || !frames || !luts)'''),
        ('    motion_open_profiles(&run,argv[1],0,true);',
         '    motion_open_profiles(&run,argv[1],0,true);\n    g8_pq_proof_open(argv[1],small);'),
        ('        motion_record_tone((unsigned)ordinal);',
         '        motion_record_tone((unsigned)ordinal);\n        g8_pq_proof_render();'),
        ('        submit_wait();','        submit_wait();\n        g8_pq_proof_write(pq);'),
        ('|| fclose(frames) || fclose(luts))', '|| fclose(frames) || fclose(luts) || fclose(pq[0]) || fclose(pq[1]))'),
        ('PREVIEW_HDR_LINEAR_OFFSCREEN_ORDERED','PREVIEW_MAPPED_PQ_OFFSCREEN_ORDERED'),
        ('    release_motion_probe();','    g8_pq_proof_close();\n    release_motion_probe();'))

    window=out/"tools/android-window/window.inc"
    edit(window,
        ('enum { WINDOW_W=', '#include "../android-pq-output/common.inc"\n\nenum { WINDOW_W='),
        ('    VkSurfaceFormatKHR format;\n    VkImageView views[SWAP_MAX],source_view;',
         '''    VkSurfaceFormatKHR format;
    PqwSurface pqsurface;
    PqwEncoder pqencoder;
    PqwEvidence pqproof;
    struct Bytes pqvert,pqfrag;
    VkImageView views[SWAP_MAX];'''),
        ('    bool active,acquired,acquire_pending,unnamed_failure,present_pending[SWAP_MAX],srgb;',
         '    bool active,acquired,acquire_pending,unnamed_failure,present_pending[SWAP_MAX];'),
        ('''    VkShaderModule vert,frag;
    VkDescriptorSetLayout bindings;
    VkDescriptorPool descriptors;
    VkDescriptorSet sampled;
    VkRenderPass pass;
    VkPipelineLayout layout;
    VkPipeline pipeline;
''',''),
        ('''        vkDestroyPipeline(dev,wa.pipeline,NULL);
        vkDestroyRenderPass(dev,wa.pass,NULL);
        vkDestroyPipelineLayout(dev,wa.layout,NULL);
        vkDestroyDescriptorPool(dev,wa.descriptors,NULL);
        vkDestroyDescriptorSetLayout(dev,wa.bindings,NULL);
        vkDestroyShaderModule(dev,wa.vert,NULL);
        vkDestroyShaderModule(dev,wa.frag,NULL);
''','        pqw_encoder_destroy(&wa.pqencoder);\n'),
        ('    release_motion_probe();','    free(wa.pqvert.p); free(wa.pqfrag.p);\n    release_motion_probe();'),
        ('static void window_make(const char *assets,bool force_unorm)',
         'static void window_make(const char *assets,bool display_hdr10)'))
    replace_block(window,"static void window_format(","static void window_make(",
                  '#include "../android-pq-output/window-pipeline.inc"\n\n')
    replace_block(window,"    window_format(force_unorm);","    wa.release_images=",
        '''    const VkSwapchainCreateInfoKHR sci=window_format(display_hdr10);
    CHECK(vkCreateSwapchainKHR(dev,&sci,NULL,&wa.swap));
    const PqwStatus evidence=pqw_evidence_init(&wa.pqproof,(uint64_t)wa.epoch,&wa.pqsurface,pqw_android_dataspace(window_native));
    if (evidence!=PQW_OK) error(77,"PQ_WSI_UNSUPPORTED stage=create reason=%s ds=%d",
        pqw_status_name(evidence),wa.pqproof.created_dataspace);
''')
    replace_block(window,"        const VkFramebufferCreateInfo f=","        CHECK(vkCreateSemaphore",
        '''        const PqwStatus rc=pqw_encoder_framebuffer(&wa.pqencoder,wa.views[j],wa.fb+j);
        if (rc!=PQW_OK) error(1,"PQ framebuffer: %s vk=%d",pqw_status_name(rc),wa.pqencoder.last_result);
''')
    replace_block(window,'    WLOG("WSI epoch=',"\n}\n\nstatic void window_acquire",
        '''    WLOG("PQ_WSI_READY epoch=%lld family=%u size=%ux%u fmt=%d colorspace=%d producer_ds=%d bits=10 peak=400 metadata=omitted swap_images=%u present_fences=1",
         (long long)wa.epoch,window_family,WINDOW_W,WINDOW_H,wa.format.format,wa.format.colorSpace,
         wa.pqproof.created_dataspace,wa.count);''')
    edit(window,
        ('if (rc!=VK_SUCCESS && rc!=VK_SUBOPTIMAL_KHR) error(1,"acquire failed %d",rc);',
         'if (rc!=VK_SUCCESS && rc!=VK_SUBOPTIMAL_KHR) error(77,"PQ acquire failed %d",rc);'),
        ('    wa.acquire_pending=false;\n    if (wa.present_pending[wa.ix])',
         '    wa.acquire_pending=false;\n    if (rc!=VK_SUCCESS) error(77,"PQ acquire needs a fresh epoch %d",rc);\n    if (wa.present_pending[wa.ix])'))
    replace_block(window,"static void window_record(void)","    CHECK(vkEndCommandBuffer(cmd));",
        '''static void window_record(void)
{
    const PqwSource source=g8_pq_source((uint64_t)wa.epoch);
    const PqwStatus rc=pqw_encoder_record(&wa.pqencoder,cmd,wa.fb[wa.ix],&source);
    if (rc!=PQW_OK) error(1,"PQ command rejected: %s",pqw_status_name(rc));
}

static void window_present(uint32_t ordinal)
{
''')
    edit(window,
        ('    const VkResult rc=vkQueuePresentKHR(queue,&present);',
         '''    const PqwStatus before=pqw_before_present(&wa.pqproof,(uint64_t)wa.epoch,ordinal,pqw_android_dataspace(window_native));
    if (before!=PQW_OK) error(77,"PQ present guard: %s ds=%d",pqw_status_name(before),wa.pqproof.pre_dataspace);
    const VkResult rc=vkQueuePresentKHR(queue,&present);'''),
        ('    if (rc!=VK_SUCCESS && rc!=VK_SUBOPTIMAL_KHR) error(1,"present did not enqueue a usable frame %d",rc);',
         '''    const PqwStatus after=pqw_after_present(&wa.pqproof,(uint64_t)wa.epoch,ordinal,rc,pqw_android_dataspace(window_native));
    if (after!=PQW_OK) error(77,"PQ queue: %s result=%d ds=%d",
        pqw_status_name(after),rc,wa.pqproof.post_dataspace);'''),
        ('unsigned source_mode,jlong epoch,jboolean force_unorm)',
         'unsigned source_mode,jlong epoch,jboolean display_hdr10)'),
        ('    const char *dir=(*env)->GetStringUTFChars(env,assets,NULL);',
         '    if (!display_hdr10) { pthread_mutex_unlock(&window_mutex); return -77; }\n    const char *dir=(*env)->GetStringUTFChars(env,assets,NULL);'),
        ('        window_make(dir,force_unorm!=JNI_FALSE);','        window_make(dir,display_hdr10!=JNI_FALSE);'))

    bridge=out/"tools/android-file-preview/bridge.inc"
    for f in ("Start","Stage","Commit","Finish","Stop"):
        edit(bridge,(f"Java_dev_hdr210_preview_NativePreview_native{f}",f"Java_dev_hdr210_preview_NativeHdrPreview_native{f}"))
    edit(bridge,
        ('jobject surface,jstring assets,jlong epoch)', 'jobject surface,jstring assets,jlong epoch,jboolean display_hdr10)'),
        ('start_window(e,surface,assets,NULL,3,epoch,JNI_FALSE)', 'start_window(e,surface,assets,NULL,3,epoch,display_hdr10)'),
        ('PREVIEW_START epoch=%lld input=1920x1080_P010 output=384x216_SDR audio=off clock=source_pts',
         'PREVIEW_PQ_START epoch=%lld input=1920x1080_P010 output=384x216_BT2020_PQ_400nit audio=off clock=source_pts'),
        ('jlong epoch,jlong ordinal,jlong duration_us)', 'jlong epoch,jlong ordinal,jlong duration_us,jboolean display_epoch_valid)'),
        ('        window_acquire();',
         '        if (!display_epoch_valid) error(77,"PQ requires a fresh display epoch");\n        window_acquire();'),
        ('        window_present();','        window_present((uint32_t)ordinal);'),
        ('''if (!rc) WLOG("PREVIEW_EOS frames=%" PRIu32 " first_pts_us=%" PRId64 " last_pts_us=%" PRId64
                      " display_cadence=not_measured",preview.committed,preview.first_pts,preview.last_pts);''',
         '''if (!rc) WLOG("PREVIEW_PQ_EOS frames=%" PRIu32 " first_pts_us=%" PRId64 " last_pts_us=%" PRId64
                      " present_attempts=%u qualified_submissions=%u producer_ds=%d/%d/%d display_cadence=not_measured metadata=omitted",
                      preview.committed,preview.first_pts,preview.last_pts,wa.pqproof.present_attempts,wa.pqproof.qualified_submissions,
                      wa.pqproof.created_dataspace,wa.pqproof.pre_dataspace,wa.pqproof.post_dataspace);'''))

    instrument(edit,render,window,bridge)

    build=out/"tools/android-render/build-linked.sh"
    edit(build,
        ('    *) echo "this private projection supports --hdr-proof-host or --hdr-proof-arm64 only" >&2; exit 2;;',
         '''    --hdr-wsi)
        shift
        live_abi=${1:-}
        case "$live_abi" in arm64-v8a|x86_64) ;; *) exit 2;; esac
        shift
        hw_codec=1
        mode='-DHDR210_LINKED_MOTION=1 -DHDR210_ANDROID_WINDOW=1 -DVK_USE_PLATFORM_ANDROID_KHR=1 -DHDR210_ANDROID_HW_DECODE=1'
        prefix=window
        window_lib=libhdr210_hdrpreview.so
        ;;
    *) echo "use --hdr-proof-host, --hdr-proof-arm64 or --hdr-wsi ABI" >&2; exit 2;;'''),
        ('set -- "$@" "$root/tools/android-render/render.c" "$root/src/controller/hdr210_param_pow_sse2.c"',
         'set -- "$@" "$root/tools/android-render/render.c" "$root/tools/android-pq-output/pq_output.c" "$root/src/controller/hdr210_param_pow_sse2.c"'),
        ('"$out/$prefix-aarch64-android" -lvulkan', '"$out/$prefix-aarch64-android" "-lvulkan -lnativewindow"'),
        # Fixed local library list, not input text.
        ('"$@" "$vklib" -lm','"$@" $vklib -lm'), # fixed list internal to this script only
        ('aarch64-linux-android24-clang','aarch64-linux-android29-clang'),
        ('cc="$llvm/bin/${row#*:}24-clang"', 'cc="$llvm/bin/${row#*:}29-clang"'),
        ('-landroid -llog', '-landroid -lnativewindow -llog -include "$root/tools/android-pq-output/dev_hdr210_preview_NativeHdrPreview.h"'))

if __name__=="__main__":
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("g8_repo",type=Path)
    parser.add_argument("hdr_mapper_repo",type=Path)
    parser.add_argument("output",type=Path)
    a=parser.parse_args()
    try:
        project(a.g8_repo.resolve(),a.hdr_mapper_repo.resolve(),a.output.absolute())
    except (OSError,ValueError,subprocess.CalledProcessError) as exc:
        parser.exit(1,str(exc)+"\n")
