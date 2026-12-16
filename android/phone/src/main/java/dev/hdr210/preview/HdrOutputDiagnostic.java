package dev.hdr210.preview;

import org.json.JSONException;
import org.json.JSONObject;

/** Strict versioned JNI wire: no paths, vendor strings, pointers, IDs or timestamps. */
final class HdrOutputDiagnostic {
    private static final String[] STAGES={
        "NONE","START_GUARD","DISPLAY_GATE","NATIVE_WINDOW","INSTANCE_EXTENSIONS","INSTANCE_CREATE",
        "ANDROID_SURFACE","PHYSICAL_DEVICE","QUEUE_FAMILY","TV2_LIMITS","DEVICE_EXTENSIONS","MAINTENANCE_FEATURE",
        "DEVICE_CREATE","GRAPH_INIT","GRAPH_IMAGE","GRAPH_TV2","SURFACE_PAIRS","SURFACE_CAPS",
        "SWAPCHAIN_CREATE","DATASPACE_CREATE","SWAPCHAIN_IMAGES","WINDOW_PIPELINE","READY","DISPLAY_EPOCH",
        "ACQUIRE","FRAME_ANALYZE","FRAME_RECORD","QUEUE_RENDER","DATASPACE_PRE","PRESENT","DATASPACE_POST","QUALIFIED"
    };
    private static final String[] REASONS={
        "OK","BAD_ARGUMENT","NO_COLORSPACE_EXTENSION","NO_SWAPCHAIN_EXTENSION","NO_DISPLAY_HDR10",
        "NO_PRESENT_QUEUE","NO_EXACT_COLOR_PAIR","BAD_SURFACE_CAPS","BAD_SURFACE_EXTENT","BAD_LAYER_DATASPACE",
        "BAD_SOURCE_FORMAT","BAD_REFERENCE_PROFILE","INVALID_FRAME_ORDER","VULKAN_FAILURE"
    };
    private static final String[] CLEAN={"unknown","not_needed","confirmed","uncertain"};
    private static final int WORDS=25, CLEANUP=22;
    // These fields are fixed per pq_diagnostic.h. Vulkan errors and dataspace can be negative.
    private static final String[] KEYS={null,null,null,"vk_result","instance_extension_mask",
        "device_extension_mask","swapchain_maintenance1_feature","surface_format_pairs","exact_rgb10_pq_pairs",
        "selected_vk_format","selected_vk_color_space","supported_composite_alpha_mask","selected_composite_alpha",
        "supported_usage_mask","supported_transform_mask","surface_width","surface_height","producer_dataspace_created",
        "producer_dataspace_before_present","producer_dataspace_after_present","native_window_pixel_format",
        "graph_image_format",null,"present_attempts","qualified_submissions"};

    final String operation, availability;
    private final long[] values;
    private HdrOutputDiagnostic(String operation,String availability,long[] values) {
        this.operation=operation;
        this.availability=availability;
        this.values=values;
    }
    private static String operation(String p) {
        switch (p) {
            case "START": case "STAGE": case "COMMIT": case "FINISH": case "STOP": return p;
            default: return "NOT_STARTED";
        }
    }
    static HdrOutputDiagnostic unavailable(String operation, String availability) {
        switch (availability) {
            case "not_read": case "older_library": case "snapshot_failed": break;
            default: availability="unavailable";
        }
        return new HdrOutputDiagnostic(operation(operation),availability,null);
    }
    static HdrOutputDiagnostic parse(String operation,long[] v) {
        if (v==null) return unavailable(operation,"snapshot_failed");
        if (v.length!=WORDS || v[0]!=1 || v[1]<=0 || v[1]>=STAGES.length || v[2]<-1 ||
                v[2]>=REASONS.length || v[CLEANUP]<-1 || v[CLEANUP]==0 || v[CLEANUP]>=CLEAN.length)
            return new HdrOutputDiagnostic(operation(operation),"invalid_wire",null);
        for (int i=3;i<v.length;++i) {
            long min=(i==3) ? Integer.MIN_VALUE : (i>=17 && i<=20) ? Integer.MIN_VALUE : -1;
            if (v[i]<min || v[i]>0xffffffffL || (i==3 && v[i]>Integer.MAX_VALUE))
                return new HdrOutputDiagnostic(operation(operation),"invalid_wire",null);
        }
        if (v[4]>31 || v[5]>3 || v[6]>1 || v[7]>256 || v[8]>v[7] ||
                v[24]>v[23] || (v[12]!=-1 && v[12]!=1 && v[12]!=8))
            return new HdrOutputDiagnostic(operation(operation),"invalid_wire",null);
        return new HdrOutputDiagnostic(operation(operation),"available",v.clone());
    }
    private String stage() { return values==null ? "UNAVAILABLE" : STAGES[(int)values[1]]; }
    private String reason() { return values==null || values[2]<0 ? null : REASONS[(int)values[2]]; }
    boolean knownCleanup() { return values!=null && values[CLEANUP]>0; }
    boolean safeCleanup() { return knownCleanup() && values[CLEANUP]!=3; }

    String shortText() {
        if (values==null) return operation.equals("NOT_STARTED") ? "未启动 HDR 输出"
                : operation+" 阶段 · 此库未提供完整的 Vulkan 诊断";
        String detail=reason();
        if ("NO_EXACT_COLOR_PAIR".equals(detail)) return "Vulkan 窗口未枚举到 10 位 RGB + PQ 的同一格式对";
        if ("BAD_LAYER_DATASPACE".equals(detail)) return "Vulkan 窗口实际数据空间不是 BT.2020/PQ："+stage();
        if ("BAD_SURFACE_EXTENT".equals(detail)) return "窗口报告的尺寸不匹配 384×216";
        if ("BAD_SURFACE_CAPS".equals(detail)) return "窗口用途、混合模式或方向不满足：alpha="+values[11];
        if ("INSTANCE_EXTENSIONS".equals(stage())) return "实例扩展不满足 · mask="+values[4]+"（需 31）";
        if ("DEVICE_EXTENSIONS".equals(stage())) return "设备交换链扩展不满足 · mask="+values[5]+"（需 3）";
        if ("MAINTENANCE_FEATURE".equals(stage())) return "交换链退役功能未通过检查";
        return "最后阶段 "+stage()+(detail==null || detail.equals("OK") ? "" : " · "+detail);
    }

    JSONObject json() throws JSONException {
        JSONObject j=new JSONObject().put("status",availability).put("native_operation",operation);
        if (values==null) return j;
        j.put("wire_version",1).put("stage",stage()).put("reason",reason()==null?JSONObject.NULL:reason())
         .put("native_cleanup",knownCleanup()?CLEAN[(int)values[CLEANUP]]:"unknown");
        for (int i=3;i<WORDS;++i) if (KEYS[i]!=null) {
            long x=values[i];
            j.put(KEYS[i],x==(i==3 ? Integer.MIN_VALUE : -1) ? JSONObject.NULL : x);
        }
        return j;
    }
}
