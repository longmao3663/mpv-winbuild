package dev.hdr210.tvreadiness;

import android.content.Context;
import android.content.pm.PackageManager;
import android.media.MediaCodecInfo;
import android.media.MediaCodecList;
import android.media.MediaFormat;
import android.os.Build;
import android.os.Process;
import android.view.Display;
import android.view.WindowManager;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Comparator;
import java.util.List;
import org.json.JSONArray;
import org.json.JSONException;
import org.json.JSONObject;

/** Framework descriptors only. Never instantiates a codec or changes the active display mode. */
final class Inventory {
    static final String ADVERTISED="advertised", UNSUPPORTED="unsupported", UNKNOWN="unknown", NOT_TESTED="not_tested";
    private static final String HEVC="video/hevc";
    private static final int P010=54;
    private static final int SURFACE=MediaCodecInfo.CodecCapabilities.COLOR_FormatSurface;
    private static final int[] FPS_N={24000,24,30,60000,60};
    private static final int[] FPS_D={1001,1,1,1001,1};
    private static final int[][] SIZES={{1920,1080},{3840,2160}};

    private Inventory() {}

    static JSONObject obj(Object... args) {
        JSONObject j=new JSONObject();
        for (int i=0;i<args.length;i+=2) add(j,(String)args[i],args[i+1]);
        return j;
    }

    static void add(JSONObject j,String key,Object value) {
        try {
            j.put(key,value==null?JSONObject.NULL:value);
        } catch (JSONException e) {
            throw new IllegalStateException("not a JSON value: " + key,e);
        }
    }

    static JSONObject unknown(String reason) { return obj("status",UNKNOWN,"reason",reason); }

    static JSONObject environment(Context ctx,JSONObject nativeAbi) {
        return obj("android_sdk",Build.VERSION.SDK_INT,
                   "android_release",Build.VERSION.RELEASE,
                   "manufacturer_product_label",Build.MANUFACTURER,
                   "model_product_label",Build.MODEL,
                   "public_soc_manufacturer",Build.VERSION.SDK_INT>=31?publicLabel(Build.SOC_MANUFACTURER):UNKNOWN,
                   "public_soc_model",Build.VERSION.SDK_INT>=31?publicLabel(Build.SOC_MODEL):UNKNOWN,
                   "android_tv_leanback_declared",ctx.getPackageManager().hasSystemFeature(PackageManager.FEATURE_LEANBACK),
                   "supported_abis",new JSONArray(Arrays.asList(Build.SUPPORTED_ABIS)),
                   "supported_32_bit_abis",new JSONArray(Arrays.asList(Build.SUPPORTED_32_BIT_ABIS)),
                   "supported_64_bit_abis",new JSONArray(Arrays.asList(Build.SUPPORTED_64_BIT_ABIS)),
                   "process_is_64_bit",Process.is64Bit(),
                   "jni",nativeAbi);
    }

    private static String publicLabel(String s) { return s==null||s.trim().isEmpty()?UNKNOWN:s; }

    private static JSONObject displayMode(Display.Mode m) {
        return obj("width",m.getPhysicalWidth(),"height",m.getPhysicalHeight(),"refresh_hz",(double)m.getRefreshRate());
    }

    @SuppressWarnings("deprecation")
    static JSONObject display(Context ctx) {
        try {
            WindowManager w=ctx.getSystemService(WindowManager.class);
            if (w==null) return unknown("window_manager_missing");
            Display display=w.getDefaultDisplay();
            if (display==null) return unknown("default_display_missing");
            Display.Mode[] modes=display.getSupportedModes();
            Arrays.sort(modes,Comparator.comparingInt(Display.Mode::getPhysicalWidth)
                .thenComparingInt(Display.Mode::getPhysicalHeight).thenComparingDouble(Display.Mode::getRefreshRate));
            JSONArray modeRows=new JSONArray();
            for (Display.Mode m:modes) modeRows.put(displayMode(m));
            Display.HdrCapabilities hdr=display.getHdrCapabilities();
            JSONArray hdrs=new JSONArray();
            if (hdr!=null) {
                int[] ids=hdr.getSupportedHdrTypes().clone();
                Arrays.sort(ids);
                for (int id:ids) hdrs.put(obj("value",id,"name",hdrName(id)));
            }
            return obj("status",ADVERTISED,"framework_current_mode",displayMode(display.getMode()),
                       "framework_display_modes",modeRows,"framework_hdr_type_status",hdr==null?UNKNOWN:ADVERTISED,
                       "framework_hdr_types",hdrs,"physical_panel_measurement",NOT_TESTED);
        } catch (RuntimeException error) {
            return unknown("display_query_failed_"+error.getClass().getSimpleName());
        }
    }

    private static String hdrName(int id) {
        switch (id) {
        case 1: return "Dolby Vision";
        case 2: return "HDR10";
        case 3: return "HLG";
        case 4: return "HDR10+";
        default: return UNKNOWN;
        }
    }

    static JSONObject codecs() {
        JSONArray entries=new JSONArray();
        boolean surface= false,p010= false;
        boolean incomplete=false;
        try {
            MediaCodecInfo[] infos=new MediaCodecList(MediaCodecList.REGULAR_CODECS).getCodecInfos();
            Arrays.sort(infos,Comparator.comparing(MediaCodecInfo::getName));
            for (MediaCodecInfo info:infos) {
                if (info.isEncoder()) continue;
                for (String type:info.getSupportedTypes()) {
                    if (!HEVC.equalsIgnoreCase(type)) continue;
                    try {
                        JSONObject row=hevcDecoder(info,type);
                        entries.put(row);
                        surface|=ADVERTISED.equals(row.optString("main10_surface_candidate"));
                        p010|=ADVERTISED.equals(row.optString("main10_explicit_p010_candidate"));
                        incomplete|=UNKNOWN.equals(row.optString("main10_surface_candidate")) ||
                                    UNKNOWN.equals(row.optString("main10_explicit_p010_candidate"));
                    } catch (RuntimeException e) {
                        entries.put(obj("name",info.getName(),"status",UNKNOWN,
                            "reason","codec_capability_query_failed_"+e.getClass().getSimpleName()));
                        incomplete=true;
                    }
                    break;
                }
            }
            return obj("status",entries.length()==0?UNSUPPORTED:ADVERTISED,"registry","regular_hevc_decoders_only",
                "hevc_decoders",entries,"decoder_started",NOT_TESTED,
                "imageformat_ycbcr_p010_api_defined",Build.VERSION.SDK_INT>=31,
                "codec_color_format_yuvp010_api_defined",Build.VERSION.SDK_INT>=33,
                "codec_color_format_yuvp010_id",P010,
                "main10_surface_candidate",surface?ADVERTISED:incomplete?UNKNOWN:UNSUPPORTED,
                "main10_explicit_p010_candidate",p010?ADVERTISED:
                    Build.VERSION.SDK_INT<33?UNSUPPORTED:incomplete?UNKNOWN:UNSUPPORTED);
        } catch (RuntimeException error) {
            return unknown("codec_registry_query_failed_"+error.getClass().getSimpleName());
        }
    }

    private static JSONObject hevcDecoder(MediaCodecInfo info,String type) {
        MediaCodecInfo.CodecCapabilities c=info.getCapabilitiesForType(type);
        MediaCodecInfo.CodecProfileLevel[] profiles=c.profileLevels.clone();
        Arrays.sort(profiles,Comparator.comparingInt((MediaCodecInfo.CodecProfileLevel p)->p.profile)
                                      .thenComparingInt(p->p.level));
        List<Integer> tenBit=new ArrayList<>();
        JSONArray pairs=new JSONArray();
        for (MediaCodecInfo.CodecProfileLevel p:profiles) {
            pairs.put(obj("profile",p.profile,"level",p.level));
            if (isMain10Family(p.profile)&&!tenBit.contains(p.profile)) tenBit.add(p.profile);
        }
        int[] formats=c.colorFormats.clone();
        Arrays.sort(formats);
        JSONArray formatRows=new JSONArray();
        for (int id:formats) formatRows.put(id);
        boolean surfaceListed=Arrays.binarySearch(formats,SURFACE)>=0;
        boolean p010Listed=Arrays.binarySearch(formats,P010)>=0;
        MediaCodecInfo.VideoCapabilities v=c.getVideoCapabilities();
        boolean surfaceCandidate=false,p010Candidate=false,needUnknown=false;
        JSONArray rates=new JSONArray();
        for (int[] shape:SIZES) {
            for (int i=0;i<FPS_N.length;++i) {
                double fps=(double)FPS_N[i]/FPS_D[i];
                String supportsRange=range(v,shape[0],shape[1],fps);
                String plain=matches(c,tenBit,shape[0],shape[1],fps,false);
                String exactP010=Build.VERSION.SDK_INT>=33?
                    matches(c,tenBit,shape[0],shape[1],fps,true):UNKNOWN;
                boolean p=ADVERTISED.equals(supportsRange)&&ADVERTISED.equals(plain);
                boolean q=Build.VERSION.SDK_INT>=33&&p010Listed&&ADVERTISED.equals(supportsRange)&&ADVERTISED.equals(exactP010);
                needUnknown|=UNKNOWN.equals(supportsRange)||UNKNOWN.equals(plain)||
                    (Build.VERSION.SDK_INT>=33&&p010Listed&&UNKNOWN.equals(exactP010));
                surfaceCandidate|=p; p010Candidate|=q;
                rates.put(obj("width",shape[0],"height",shape[1],"fps_num",FPS_N[i],"fps_den",FPS_D[i],
                    "size_rate",supportsRange,"exact_main10_default_color_query",plain,
                    "exact_main10_color_54_query",exactP010,
                    "main10_surface_candidate",p?ADVERTISED:UNKNOWN.equals(plain)||UNKNOWN.equals(supportsRange)?UNKNOWN:UNSUPPORTED,
                    "main10_explicit_p010_candidate",q?ADVERTISED:
                         Build.VERSION.SDK_INT<33||!p010Listed?UNSUPPORTED:
                         UNKNOWN.equals(supportsRange)||UNKNOWN.equals(exactP010)?UNKNOWN:UNSUPPORTED));
            }
        }
        Object canonical=Build.VERSION.SDK_INT>=29?info.getCanonicalName():UNKNOWN;
        Object alias=Build.VERSION.SDK_INT>=29?info.isAlias():UNKNOWN;
        Object hardware=Build.VERSION.SDK_INT>=29?info.isHardwareAccelerated():UNKNOWN;
        Object software=Build.VERSION.SDK_INT>=29?info.isSoftwareOnly():UNKNOWN;
        Object vendor=Build.VERSION.SDK_INT>=29?info.isVendor():UNKNOWN;
        return obj("status",ADVERTISED,"name",info.getName(),"canonical_name",canonical,"alias",alias,
            "hardware_accelerated_declared",hardware,"software_only_declared",software,"vendor_declared",vendor,
            "profiles_levels",pairs,"color_formats",formatRows,"main10_family_profiles",new JSONArray(tenBit),
            "color_format_surface_listed",surfaceListed,"color_format_54_listed",p010Listed,
            "main10_surface_candidate",surfaceCandidate?ADVERTISED:needUnknown?UNKNOWN:UNSUPPORTED,
            "main10_explicit_p010_candidate",p010Candidate?ADVERTISED:
                Build.VERSION.SDK_INT<33||!p010Listed?UNSUPPORTED:needUnknown?UNKNOWN:UNSUPPORTED,
            "performance_points",perf(v),"requested_sizes_and_rates",rates);
    }

    private static boolean isMain10Family(int profile) {
        return profile==MediaCodecInfo.CodecProfileLevel.HEVCProfileMain10 ||
            profile==MediaCodecInfo.CodecProfileLevel.HEVCProfileMain10HDR10 ||
            profile==MediaCodecInfo.CodecProfileLevel.HEVCProfileMain10HDR10Plus;
    }

    private static String range(MediaCodecInfo.VideoCapabilities v,int w,int h,double fps) {
        if (v==null) return UNKNOWN;
        try {
            return v.areSizeAndRateSupported(w,h,fps)?ADVERTISED:UNSUPPORTED;
        } catch (IllegalArgumentException error) {
            return UNKNOWN;
        }
    }

    private static String matches(MediaCodecInfo.CodecCapabilities c,List<Integer> profiles,
                                  int w,int h,double fps,boolean p010) {
        boolean error=false;
        for (int profile:profiles) {
            MediaFormat f=MediaFormat.createVideoFormat(HEVC,w,h);
            f.setFloat(MediaFormat.KEY_FRAME_RATE,(float)fps);
            f.setInteger(MediaFormat.KEY_PROFILE,profile);
            if (p010) f.setInteger(MediaFormat.KEY_COLOR_FORMAT,P010);
            try {
                if (c.isFormatSupported(f)) return ADVERTISED;
            } catch (IllegalArgumentException e) { error=true; }
        }
        return error?UNKNOWN:UNSUPPORTED;
    }

    private static JSONObject perf(MediaCodecInfo.VideoCapabilities v) {
        if (Build.VERSION.SDK_INT<29||v==null) return unknown("performance_points_api_or_video_caps_unavailable");
        List<MediaCodecInfo.VideoCapabilities.PerformancePoint> points=v.getSupportedPerformancePoints();
        if (points==null) return obj("status",UNKNOWN,"list_state","null","rows",new JSONArray());
        List<String> strings=new ArrayList<>();
        for (MediaCodecInfo.VideoCapabilities.PerformancePoint pt:points) strings.add(pt.toString());
        strings.sort(String::compareTo);
        return obj("status",points.isEmpty()?UNSUPPORTED:ADVERTISED,
            "list_state",points.isEmpty()?"empty":"non_empty","rows",new JSONArray(strings));
    }
}
