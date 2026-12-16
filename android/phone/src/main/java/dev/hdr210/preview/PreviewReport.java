package dev.hdr210.preview;

import org.json.JSONException;
import org.json.JSONObject;

import java.util.Locale;

/** Prescriptive allowlist: no URI/title/path, device identifier, raw diagnostic or clock timestamp. */
final class PreviewReport {
    final PreviewSession.Result data;

    PreviewReport(PreviewSession.Result result) { this.data = result; }

    boolean comparable() {
        return data.cleanup && (data.end == PreviewSession.End.EOS || data.end == PreviewSession.End.LIMIT);
    }

    double submitFps() {
        return JavaTiming.comparableRate(data.submitted, data.commitSpanNs, comparable(), data.pauses);
    }

    double actualFps() {
        if (!data.nativeTiming.hasActual() || data.mode.isPq()) return -1;
        return JavaTiming.comparableRate(data.submitted, data.nativeTiming.actualSpanNs(), comparable(), data.pauses);
    }

    String summary() {
        String s = String.format(Locale.ROOT,
                "%s · %d 帧 / 片源 %.2f 秒\n真实用时 %.2f 秒 · 活动 %.2f 秒 · 暂停 %d 次",
                ending(), data.submitted, data.ptsUs/1e6, data.wallNs/1e9, data.activeNs/1e9, data.pauses);
        s += "\n提交吞吐 " + (data.pauses > 0 ? "不作对比（中途暂停）" : rateText(submitFps()));
        s += "\n实际呈现 " + (data.mode.isPq() ? "无已验证反馈" : data.nativeTiming.hasActual() && data.pauses > 0 ? "有完整反馈，已暂停，不作对比"
                : actualFps() > 0 ? rateText(actualFps())
                : data.nativeTiming.actualFeedbackCount() >= 0
                        ? data.nativeTiming.actualFeedbackCount() + "/" + data.submitted + " 反馈，未达可对比条件"
                        : "无已验证反馈");
        s = data.mode.label + " · 1080p 处理 / 384×216 预览\n" + s;
        if (data.mode.isPq()) s += data.submitted > 0
                ? "\nBT.2020/PQ 10 位窗口已提交；400 nit 是试验参考，不是面板实测"
                : "\n未确认 PQ 提交；没有改走 SDR";
        if (data.mode.isPq()) s += "\n" + data.hdrDiagnostic.shortText();
        if (data.thermalBefore >= 0 && data.thermalAfter >= 0) {
            s += "\n热状态 " + data.thermalBefore + " → " + data.thermalAfter + "（Android 枚举）";
        }
        return s;
    }

    String detail() {
        StringBuilder info = new StringBuilder(summary());
        info.append("\n\nJava 阶段 P95 · 前 ").append(JavaTiming.WARMUP)
                .append(" 帧不计入阶段统计\n");
        for (int i = 0; i < JavaTiming.STAGES.length; i++) {
            JavaTiming.Stat j = data.javaTiming[i];
            info.append(javaLabel(i)).append(' ').append(ms(j.p95Ns))
                    .append("  (").append(j.count).append(")\n");
        }
        info.append("\n原生阶段 P95 · 全部提交；0.25ms 量化上界\n");
        if (data.nativeTiming.values == null) info.append("无可用原生计时\n");
        else for (int i = 0; i < 12; i++) {
            info.append(nativeLabel(i)).append(' ').append(ms(data.nativeTiming.stage(i, 3)))
                    .append("  (").append(data.nativeTiming.stage(i, 0)).append(")\n");
        }
        ControllerPhases c=data.controllerPhases;
        if (!data.mode.isPq() && c.requested()) {
            info.append("\n控制器分段 P95 · 墙钟 / 线程 CPU · 全部提交\n");
            if (!c.available()) info.append("无可用控制器分段计时\n");
            else for (int i=0;i<ControllerPhases.KEYS.length;i++) {
                info.append(ControllerPhases.LABELS[i]).append(' ')
                        .append(ms(c.row(i,ControllerPhases.WALL,3))).append(" / ")
                        .append(ms(c.row(i,ControllerPhases.CPU,3))).append('\n');
            }
        }
        return info.append("\n各段可能嵌套，不能相加。性能按本次片源与预览分辨率；不是 4K 或面板 HDR 测试。").toString();
    }

    String json() {
        try {
            JSONObject j = new JSONObject().put("schema","hdr210.preview.timing.v1")
                    .put("result", data.end.name()).put("failure_code", safeCode(data.code))
                    .put("cleanup_confirmed", data.cleanup).put("submitted_frames", data.submitted)
                    .put("media_elapsed_us",data.ptsUs)
                    .put("requested_input_profile","1920x1080_HEVC_Main10_HDR10_PQ_CFR_23.976_or_24")
                    .put("requested_output_profile",data.mode.report)
                    .put("confirmed_window_submission", data.submitted == 0 ? JSONObject.NULL
                            : data.mode.isPq() ? "BT2020_PQ_10bit_window_submit" : "SDR_window_submit")
                    .put("panel_hdr_verified",false)
                    .put("reference_nits",data.mode.isPq() ? 400 : JSONObject.NULL)
                    .put("hdr_static_metadata",data.mode.isPq() ? "omitted" : "not_applicable")
                    .put("first_frame_submitted", data.submitted > 0).put("audio",false)
                    .put("wall_ns",data.wallNs).put("active_ns",data.activeNs).put("paused_ns",data.pausedNs)
                    .put("pause_count",data.pauses).put("preview_decode_active_ns", nsValue(data.decodeActiveNs))
                    .put("setup_ns",nsValue(data.setupNs)).put("first_submit_elapsed_ns",nsValue(data.firstSubmitNs))
                    .put("first_to_last_submit_ns",nsValue(data.commitSpanNs))
                    .put("continuous_submit_fps",rateValue(submitFps())).put("thermal_before",nsValue(data.thermalBefore))
                    .put("thermal_after",nsValue(data.thermalAfter)).put("java_stage_warmup_excluded", JavaTiming.WARMUP);
            if (data.mode.isPq()) j.put("hdr_output_diagnostic",data.hdrDiagnostic.json());
            JSONObject javaStages = new JSONObject();
            for (int i = 0; i < JavaTiming.STAGES.length; i++) {
                JavaTiming.Stat k = data.javaTiming[i];
                javaStages.put(JavaTiming.STAGES[i], row(k.count,k.meanNs,k.p50Ns,k.p95Ns,k.p99Ns));
            }
            j.put("java_stage_wall",javaStages);
            NativeTiming n = data.nativeTiming;
            JSONObject nativeStats = new JSONObject().put("status",n.availability)
                    .put("actual_feedback_count",nsValue(data.mode.isPq() ? -1 : n.actualFeedbackCount()))
                    .put("actual_feedback_complete_ordered",!data.mode.isPq() && n.hasActual())
                    .put("actual_feedback_span_ns",nsValue(data.mode.isPq() ? -1 : n.actualSpanNs()))
                    .put("continuous_actual_present_fps",rateValue(actualFps()))
                    .put("gpu_timestamp_valid_bits",n.gpuBits());
            if (n.values != null) {
                JSONObject nativeStages = new JSONObject();
                for (int i = 0; i < NativeTiming.STAGES.length; i++) {
                    nativeStages.put(NativeTiming.STAGES[i],
                            row(n.stage(i,0),n.stage(i,1),n.stage(i,2),n.stage(i,3),n.stage(i,4)));
                }
                nativeStats.put("per_stage",nativeStages).put("percentile_upper_bound_bin_ns",250_000);
            }
            if (!data.mode.isPq() && data.controllerPhases.requested()) {
                ControllerPhases c=data.controllerPhases;
                JSONObject levels=new JSONObject().put("status",c.status)
                        .put("percentile_upper_bound_bin_ns",ControllerPhases.BIN_NS);
                if (c.available()) for (int i=0;i<ControllerPhases.KEYS.length;i++) {
                    levels.put(ControllerPhases.KEYS[i],new JSONObject()
                            .put("wall",phaseRow(c,i,ControllerPhases.WALL))
                            .put("thread_cpu",phaseRow(c,i,ControllerPhases.CPU)));
                }
                nativeStats.put("controller_phases_v1",levels);
            }
            return j.put("native",nativeStats).toString(2);
        } catch (JSONException impossible) { throw new AssertionError(impossible); }
    }

    private static String safeCode(String s) {
        return s != null && s.matches("[A-Z0-9_]{1,64}") ? s : "UNAVAILABLE";
    }

    private static Object nsValue(long value) { return value < 0 ? JSONObject.NULL : value; }
    private static Object rateValue(double value) { return value > 0 && Double.isFinite(value) ? value : JSONObject.NULL; }
    private static JSONObject row(long count, long mean, long p50, long p95, long p99) throws JSONException {
        return new JSONObject().put("samples",count).put("mean_ns",nsValue(mean)).put("p50_ns",nsValue(p50))
                .put("p95_ns",nsValue(p95)).put("p99_ns",nsValue(p99));
    }

    private static JSONObject phaseRow(ControllerPhases c,int index,int mode) throws JSONException {
        return row(c.row(index,mode,0),c.row(index,mode,1),c.row(index,mode,2),c.row(index,mode,3),c.row(index,mode,4));
    }

    private static String ms(long nano) {
        return nano >= 0 ? String.format(Locale.ROOT,"%.2f ms",nano / 1e6) : "未测得";
    }

    private static String rateText(double rate) {
        return rate > 0 ? String.format(Locale.ROOT,"%.2f fps",rate) : "未达可对比条件";
    }

    private String ending() {
        switch (data.end) {
            case EOS: return "已到解码片尾";
            case LIMIT: return "到达约 12 秒上限，非片尾";
            case CANCELLED: return "中途停止";
            default: return data.cleanup ? "预览未完成" : "清理未确认";
        }
    }

    private static String javaLabel(int stage) {
        return new String[]{"解码输入等待","读取/推送码流","解码输出等待","P010 取帧/暂存/放回",
                "JNI 提交调用","两次提交间活动时长"}[stage];
    }

    private static String nativeLabel(int stage) {
        return new String[]{"暂存→提交返回","P010 暂存","WSI 取图","测量/运动/曲线","CPU 曲线墙钟",
                "曲线线程 CPU","映射与预览墙钟","GPU 上传","GPU 色度","GPU TV2","GPU 运动","GPU 映射/预览"}[stage];
    }
}
