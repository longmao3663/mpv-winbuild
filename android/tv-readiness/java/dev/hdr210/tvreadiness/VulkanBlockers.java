package dev.hdr210.tvreadiness;

import java.util.ArrayList;
import java.util.List;
import org.json.JSONArray;
import org.json.JSONObject;

/** Formats existing T1 witnesses only. Never changes their decision or calls a device API. */
final class VulkanBlockers {
    private static final long U32_MAX=0xffffffffL;
    private static final long API_1_2=(1L<<22)|(2L<<12);
    private static final String[] ROLES={"y_upload","uv_upload","lut_linear","motion","rgb_linear","rgb_output",
        "history","rg_coefficients_0","rg_coefficients_1","rg_coefficients_2","rg_coefficients_3",
        "rgba_coefficients_x","rgba_coefficients_y","tv2_histogram"};
    private static final String[] LABELS={"Y 上传","UV 上传","LUT 线性采样","运动图","线性 RGB 图","输出图","历史图",
        "RG 系数 #0","RG 系数 #1","RG 系数 #2","RG 系数 #3","RGBA 横向系数","RGBA 纵向系数","TV2 直方图（1D）"};
    private VulkanBlockers() {}

    static String render(JSONObject vk) {
        StringBuilder b=new StringBuilder("Vulkan 阻断项 · 只读查询\n");
        if (vk==null) return b.append("当前没有 Vulkan 报告。").toString();
        b.append("装载器 ").append(version(vk.optLong("loader_api",-1)))
            .append(" ｜ 实例 ").append(version(vk.optLong("instance_api",-1))).append("（需 ≥1.2）\n");
        JSONArray ds=vk.optJSONArray("devices");
        if (ds==null || ds.length()==0) {
            if ("loader_missing".equals(vk.optString("reason"))) b.append("阻断：未找到 libvulkan.so。\n");
            else {
                if (failed(vk,"loader_version_vk_result"))
                    b.append("装载器版本：").append(result(vk,"loader_version_vk_result")).append('\n');
                if (failed(vk,"instance_extensions_vk_result"))
                    b.append("实例扩展枚举：").append(result(vk,"instance_extensions_vk_result")).append('\n');
                b.append("实例：").append(result(vk,"instance_vk_result")).append(" ｜ 枚举：")
                    .append(result(vk,"physical_devices_vk_result")).append('\n');
                b.append("没有查到物理设备。设备级离屏及 WSI 条件未判定。\n");
            }
            return b.append("实际提交、呈现和播放未测试。").toString();
        }
        for (int i=0;i<ds.length();++i) {
            JSONObject d=ds.optJSONObject(i);
            if (d==null) continue;
            b.append('\n').append(d.optString("name","设备 "+(i+1))).append(" ｜ API ")
                .append(version(d.optLong("api",-1))).append("（需 ≥1.2）\n");
            offscreen(vk,d,b);
            surface(vk,d,b);
        }
        return b.append("\n仅解释现有能力查询；不代表实际呈现或播放通过。").toString();
    }

    private static void offscreen(JSONObject vk,JSONObject d,StringBuilder b) {
        String status=d.optString("offscreen_candidate","unknown");
        b.append("离屏（").append(status).append("）\n");
        List<String> failed=new ArrayList<>();
        needApi(vk,"instance_api","实例 API",failed);
        needApi(d,"api","物理设备 API",failed);
        JSONArray queues=d.optJSONArray("queues");
        boolean gc=false;
        if (queues!=null) for (int i=0;i<queues.length();++i) {
            JSONObject q=queues.optJSONObject(i);
            if (q!=null && q.optInt("count")>0 && (q.optLong("flags")&3)==3) gc=true;
        }
        if (!gc) failed.add(queues==null?"图形＋计算队列：未查到":"无同时支持图形＋计算的可用队列族");
        requireTrue(d,"host_visible_coherent","HOST_VISIBLE＋HOST_COHERENT 内存类型",failed);
        min(d,"max_uniform_buffer_range",3584,"UBO 上限"," B",failed);
        JSONObject lim=d.optJSONObject("limits");
        if (lim==null) failed.add("P4 工作组：未查到");
        else {
            JSONArray size=lim.optJSONArray("size"),count=lim.optJSONArray("count");
            List<String> p4=new ArrayList<>();
            min(lim,"invocations",512,"invocations","",p4);
            min3(size,new int[]{16,32,1},"workgroup size",p4);
            min3(count,new int[]{15,5,1},"dispatch count",p4);
            min(lim,"shared_bytes",9376,"shared memory"," B",p4);
            b.append("  P4 ").append(number(lim,"invocations")).append("/512 inv；")
                .append(dims(size,3)).append("/16×32×1；")
                .append(dims(count,3)).append("/15×5×1 groups；")
                .append(number(lim,"shared_bytes")).append("/9376 B\n");
            if (!p4.isEmpty()) failed.add("P4 未达到："+join(p4,"；"));
            else if (d.has("p4_advertised")&&!d.optBoolean("p4_advertised"))
                failed.add("P4 查询未通过；现有明细不足以拆分");
        }
        JSONArray rows=d.optJSONArray("formats");
        for (int i=0;i<ROLES.length;++i) {
            JSONObject f=findRole(rows,ROLES[i]);
            if (f==null) failed.add(LABELS[i]+" ["+ROLES[i]+"]：未查到");
            else if (!f.optBoolean("advertised"))
                failed.add(formatFailure(f,LABELS[i],ROLES[i]));
        }
        bullets(b,failed,status);
    }

    private static void surface(JSONObject vk,JSONObject d,StringBuilder b) {
        String status=d.optString("sdr_wsi_candidate","unknown");
        String off=d.optString("offscreen_candidate","unknown");
        b.append("SDR Surface（").append(status).append("）\n");
        List<String> fail=new ArrayList<>();
        if (!"advertised".equals(off)) fail.add("依赖上面的固定离屏路径（"+off+"）；另查以下 WSI 条件");
        JSONObject ix=vk.optJSONObject("instance_extensions");
        boolean iok=goodResult(vk,"instance_extensions_vk_result");
        if (!iok) fail.add("实例扩展枚举："+result(vk,"instance_extensions_vk_result"));
        requireExt(ix,iok,"KHR_surface","VK_KHR_surface",false,fail);
        requireExt(ix,iok,"KHR_android_surface","VK_KHR_android_surface",false,fail);
        requireExt(ix,iok,"KHR_get_surface_capabilities2","VK_KHR_get_surface_capabilities2",false,fail);
        JSONObject w=d.optJSONObject("wsi");
        boolean extAlias=hasTrue(ix,"KHR_surface_maintenance1");
        requireExt(ix,iok,"EXT_surface_maintenance1","VK_EXT_surface_maintenance1",extAlias,fail);
        if (!goodResult(vk,"surface_vk_result")) fail.add("临时 Android Surface："+result(vk,"surface_vk_result"));
        boolean dok=goodResult(d,"extensions_vk_result");
        if (!dok) fail.add("设备扩展枚举："+result(d,"extensions_vk_result"));
        requireExt(w,dok,"swapchain","VK_KHR_swapchain",false,fail);
        boolean devAlias=hasTrue(w,"KHR_swapchain_maintenance1");
        requireExt(w,dok,"EXT_swapchain_maintenance1","VK_EXT_swapchain_maintenance1",devAlias,fail);
        requireTrue(w,"maintenance1_feature","swapchainMaintenance1 特性（不是扩展名）",fail);

        if (w==null) {
            fail.add("Surface 队列、格式、尺寸和 FIFO：未查到");
            bullets(b,fail,status);
            return;
        }
        if (!hasTrue(w,"same_graphics_compute_present_family"))
            fail.add(w.has("capabilities_vk_result")?
                "没有同一图形＋计算＋呈现队列族"+queueResults(d.optJSONArray("queues")):
                "同族图形＋计算＋呈现：未查到"+queueResults(d.optJSONArray("queues")));
        if (!goodResult(w,"capabilities_vk_result"))
            fail.add("Surface 尺寸、变换、用法和合成 alpha："+result(w,"capabilities_vk_result"));
        else {
            JSONArray now=w.optJSONArray("current_extent"),min=w.optJSONArray("min_extent"),max=w.optJSONArray("max_extent");
            if (!validExtent(now,min,max)) fail.add("尺寸需 384×128；当前 "+currentExtent(now)+
                "，范围 "+dims(min,2)+" 到 "+dims(max,2));
            requireBit(w,"transforms",1,"变换 VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR",fail);
            requireBit(w,"usage",16,"用法 VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT",fail);
            long alpha=w.optLong("composite_alpha",-1);
            if (alpha<0 || (alpha&9)==0) fail.add("合成 alpha 需 OPAQUE 或 INHERIT；实测 "+alphaNames(alpha));
            else if ((alpha&1)==0) b.append("  合成 alpha：INHERIT 可用，与 maintenance1 无关。\n");
        }
        if (!goodResult(w,"formats_vk_result") || !hasTrue(w,"sdr_pair"))
            fail.add("需 RGBA/BGRA8 SRGB 或 UNORM ＋ SRGB_NONLINEAR_KHR；"+
                result(w,"formats_vk_result")+pairs(w.optJSONArray("formats")));
        if (!goodResult(w,"present_modes_vk_result") || !contains(w.optJSONArray("present_modes"),2))
            fail.add("需 VK_PRESENT_MODE_FIFO_KHR；"+result(w,"present_modes_vk_result")+
                "；模式 "+modes(w.optJSONArray("present_modes")));
        bullets(b,fail,status);
    }

    private static String formatFailure(JSONObject f,String label,String role) {
        long expected=f.optLong("required_features",-1),observed=f.optLong("optimal_features",-1);
        long missing=(expected<0||observed<0)?0:expected&~observed;
        JSONArray need=f.optJSONArray("required_extent"),has=f.optJSONArray("max_extent");
        StringBuilder m=new StringBuilder(label).append(" [").append(role).append("] ")
            .append(format(f.optInt("format",-1))).append("：").append(result(f,"vk_result"));
        if (missing!=0) m.append("；缺 ").append(features(missing));
        if (goodResult(f,"vk_result")) {
            boolean tooSmall=at(need,0)>at(has,0)||at(need,1)>at(has,1);
            if (tooSmall) m.append("；最大 ").append(dims(has,2)).append("，需 ").append(dims(need,2));
            if (!tooSmall && missing==0) m.append("；未满足完整的图像条件（含单采样，原报告未单列采样位）");
        }
        return m.toString();
    }

    private static JSONObject findRole(JSONArray formats,String role) {
        if (formats!=null) for (int i=0;i<formats.length();++i) {
            JSONObject f=formats.optJSONObject(i);
            if (f!=null && role.equals(f.optString("role"))) return f;
        }
        return null;
    }
    private static void needApi(JSONObject v,String k,String label,List<String> a) {
        long raw=v.optLong(k,-1);
        if (raw<API_1_2) a.add(label+" "+version(raw)+"（需 ≥1.2）");
    }
    private static void min(JSONObject o,String k,long want,String label,String suffix,List<String> a) {
        long got=o.optLong(k,-1);
        if (got<want) a.add(label+" "+(got<0?"未知":got+suffix)+"，需 ≥"+want+suffix);
    }
    private static void min3(JSONArray a,int[] need,String label,List<String> out) {
        for (int i=0;i<3;++i) if (at(a,i)<need[i]) {
            out.add(label+" "+dims(a,3)+"，需 ≥"+need[0]+"×"+need[1]+"×"+need[2]);
            return;
        }
    }
    private static void requireTrue(JSONObject o,String key,String label,List<String> a) {
        if (!hasTrue(o,key)) a.add(label+"："+
            (o==null||o.isNull(key)?"未查询/无法确认":"不支持"));
    }
    private static void requireExt(JSONObject o,boolean queried,String key,String label,boolean alias,List<String> a) {
        if (queried&&hasTrue(o,key)) return;
        a.add(label+"："+(!queried||o==null||o.isNull(key)?"无法确认":"未宣告")+
            (alias?"（有 KHR 版本；当前固定路线仍要求 EXT）":""));
    }
    private static boolean hasTrue(JSONObject o,String k) { return o!=null&&!o.isNull(k)&&o.optBoolean(k); }
    private static void requireBit(JSONObject o,String k,long mask,String label,List<String> a) {
        long flags=o.optLong(k,-1);
        if (flags<0||(flags&mask)==0) a.add(label+"："+
            (flags<0?"未查到":"未宣告（flags=0x"+Long.toHexString(flags)+"）"));
    }
    private static boolean goodResult(JSONObject o,String key) { return o!=null&&o.optInt(key,Integer.MIN_VALUE)==0; }
    private static boolean failed(JSONObject o,String key) { return o.has(key)&&!o.isNull(key)&&!goodResult(o,key); }
    private static long at(JSONArray a,int i) { return a==null?-1:a.optLong(i,-1); }
    private static String number(JSONObject o,String key) { long n=o.optLong(key,-1); return n<0?"?":Long.toString(n); }
    private static String dims(JSONArray a,int n) {
        if (a==null||a.length()<n) return "未知";
        List<String> t=new ArrayList<>();
        for (int i=0;i<n;++i) t.add(at(a,i)<0?"?":Long.toString(at(a,i)));
        return join(t,"×");
    }
    private static String currentExtent(JSONArray a) { return at(a,0)==U32_MAX?"由应用指定":dims(a,2); }
    private static boolean validExtent(JSONArray now,JSONArray min,JSONArray max) {
        return at(min,0)>=0&&at(min,1)>=0&&at(min,0)<=384&&at(min,1)<=128&&at(max,0)>=384&&at(max,1)>=128&&
            (at(now,0)==U32_MAX||(at(now,0)==384&&at(now,1)==128));
    }
    private static boolean contains(JSONArray a,long v) {
        if (a!=null) for (int i=0;i<a.length();++i) if (at(a,i)==v) return true;
        return false;
    }
    private static String join(List<String> terms,String sep) {
        StringBuilder b=new StringBuilder();
        for (String term:terms) {
            if (b.length()!=0) b.append(sep);
            b.append(term);
        }
        return b.toString();
    }
    private static void bullets(StringBuilder b,List<String> terms,String originalStatus) {
        if (terms.isEmpty()) b.append("  ")
            .append("advertised".equals(originalStatus)?"无阻断项":"原报告未宣告成功；现有明细未指出原因").append('\n');
        else for (String t:terms) b.append("  • ").append(t).append('\n');
    }
    static String version(long raw) {
        if (raw<0) return "未知";
        long variant=(raw>>>29)&7;
        return ((raw>>>22)&127)+"."+((raw>>>12)&1023)+"."+(raw&4095)+(variant!=0?" (variant "+variant+")":"");
    }
    private static String result(JSONObject o,String key) {
        if (o==null||o.isNull(key)) return "VkResult 未记录";
        int n=o.optInt(key,Integer.MIN_VALUE);
        String name;
        switch (n) {
        case 0: name="VK_SUCCESS"; break;
        case 5: name="VK_INCOMPLETE"; break;
        case -1: name="VK_ERROR_OUT_OF_HOST_MEMORY"; break;
        case -2: name="VK_ERROR_OUT_OF_DEVICE_MEMORY"; break;
        case -3: name="VK_ERROR_INITIALIZATION_FAILED"; break;
        case -4: name="VK_ERROR_DEVICE_LOST"; break;
        case -6: name="VK_ERROR_LAYER_NOT_PRESENT"; break;
        case -7: name="VK_ERROR_EXTENSION_NOT_PRESENT"; break;
        case -8: name="VK_ERROR_FEATURE_NOT_PRESENT"; break;
        case -9: name="VK_ERROR_INCOMPATIBLE_DRIVER"; break;
        case -11: name="VK_ERROR_FORMAT_NOT_SUPPORTED"; break;
        case -1000000000: name="VK_ERROR_SURFACE_LOST_KHR"; break;
        default: name="VkResult"; break;
        }
        return name+"("+n+")";
    }
    private static String queueResults(JSONArray q) {
        if (q==null) return "";
        List<String> statuses=new ArrayList<>();
        for (int i=0;i<q.length();++i) {
            JSONObject r=q.optJSONObject(i);
            if (r!=null && r.optInt("count")>0 && (r.optLong("flags")&3)==3)
                statuses.add("#"+i+" "+result(r,"present_vk_result")+(hasTrue(r,"present")?"/支持":"/不支持或未知"));
        }
        return statuses.isEmpty()?"":"（"+join(statuses,"，")+"）";
    }
    private static String alphaNames(long flags) {
        if (flags<0) return "未知";
        List<String> a=new ArrayList<>();
        if ((flags&1)!=0) a.add("OPAQUE");
        if ((flags&2)!=0) a.add("PRE_MULTIPLIED");
        if ((flags&4)!=0) a.add("POST_MULTIPLIED");
        if ((flags&8)!=0) a.add("INHERIT");
        return (a.isEmpty()?"无":join(a," / "))+" (0x"+Long.toHexString(flags)+")";
    }
    private static String pairs(JSONArray a) {
        if (a==null) return "";
        List<String> s=new ArrayList<>();
        for (int i=0;i<Math.min(a.length(),6);++i) {
            JSONArray pair=a.optJSONArray(i);
            if (pair!=null) s.add(format((int)at(pair,0))+"＋"+(at(pair,1)==0?"SRGB_NONLINEAR_KHR":"colorSpace "+at(pair,1)));
        }
        return "；实测 "+(s.isEmpty()?"无":join(s," / "))+(a.length()>6?" …":"");
    }
    private static String modes(JSONArray a) {
        if (a==null) return "未知";
        List<String> s=new ArrayList<>();
        for (int i=0;i<a.length();++i) {
            switch ((int)at(a,i)) {
            case 0: s.add("IMMEDIATE"); break;
            case 1: s.add("MAILBOX"); break;
            case 2: s.add("FIFO"); break;
            case 3: s.add("FIFO_RELAXED"); break;
            default: s.add(Long.toString(at(a,i))); break;
            }
        }
        return s.isEmpty()?"无":join(s," / ");
    }
    private static String features(long flags) {
        final long[] bits={1,2,4,128,4096,16384,32768};
        final String[] names={"SAMPLED_IMAGE","STORAGE_IMAGE","STORAGE_IMAGE_ATOMIC","COLOR_ATTACHMENT",
            "SAMPLED_IMAGE_FILTER_LINEAR","TRANSFER_SRC","TRANSFER_DST"};
        List<String> s=new ArrayList<>();
        for (int i=0;i<bits.length;++i) if ((flags&bits[i])!=0) { s.add(names[i]); flags&=~bits[i]; }
        if (flags!=0) s.add("features 0x"+Long.toHexString(flags));
        return join(s,"＋");
    }
    private static String format(int f) {
        switch (f) {
        case 37: return "R8G8B8A8_UNORM";
        case 43: return "R8G8B8A8_SRGB";
        case 44: return "B8G8R8A8_UNORM";
        case 50: return "B8G8R8A8_SRGB";
        case 70: return "R16_UNORM";
        case 77: return "R16G16_UNORM";
        case 91: return "R16G16B16A16_UNORM";
        case 97: return "R16G16B16A16_SFLOAT";
        case 98: return "R32_UINT";
        case 103: return "R32G32_SFLOAT";
        case 109: return "R32G32B32A32_SFLOAT";
        default: return "VkFormat "+f;
        }
    }
}
