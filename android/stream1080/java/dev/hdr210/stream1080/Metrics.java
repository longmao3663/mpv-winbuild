package dev.hdr210.stream1080;

import java.util.Arrays;
import java.util.Locale;

/** G7 wire version 1. No Android dependencies, so the report math is exercised on the host. */
final class Metrics {
    static final int WIDTH = 1920, HEIGHT = 1080, VIEW_W = 384, VIEW_H = 216;
    static final int COUNT = 288, PRECHECK = 3, TIMED = COUNT - PRECHECK, FPS = 24;
    private static final int HEADER = 8, STRIDE = 22;
    private static final int ORDINAL = 0, PTS = 1, DUE = 2, STAGE_IN = 3, STAGE_OUT = 4;
    private static final int HASH = 5, ACQUIRE = 6, ANALYSIS = 7, CONTROLLER = 8, TONE_FENCE = 9;
    private static final int PRESENT_CALL = 10, QUEUED = 11, ACTUAL = 12;
    private static final int GPU_UPLOAD = 14, GPU_CHROMA = 15, GPU_TV2 = 16, GPU_MOTION = 17, GPU_TONE = 18;

    private final long[] data, decodeWaitNs;
    private final int actualCount, lateCount;
    private final boolean timing, gpu, actualDistinct;

    static long ptsUs(int ordinal) { return Math.multiplyExact(ordinal - 1L, 1_000_000L) / FPS; }

    static long dueNs(long anchor, int ordinal) {
        return Math.addExact(anchor, Math.multiplyExact((long)ordinal - PRECHECK, 1_000_000_000L) / FPS);
    }

    static long startNs(long anchor, int ordinal) { return dueNs(anchor, ordinal - 1); }

    static void validPts(int ordinal, long observed) throws GateFailure {
        long pts = ptsUs(ordinal);
        if (observed < pts - 1 || observed > pts + 1) {
            throw new GateFailure("PTS_ORDER ordinal=" + ordinal + " pts_us=" + observed);
        }
    }

    Metrics(long[] wire, long[] appDecodeWait, long anchor) throws GateFailure {
        if (wire == null || wire.length != HEADER + COUNT * STRIDE || wire[0] != 1 || wire[1] != STRIDE ||
            wire[2] != COUNT || (wire[3] != 0 && wire[3] != 1) || (wire[4] != 0 && wire[4] != 1) ||
            wire[5] < 0 || wire[5] > COUNT || wire[6] != 1 || wire[7] < 0 || wire[7] > 64 ||
            appDecodeWait == null || appDecodeWait.length != COUNT) {
            throw new GateFailure("INCOMPLETE_NATIVE_STATS");
        }
        data = wire.clone();
        decodeWaitNs = appDecodeWait.clone();
        timing = wire[4] == 1;
        gpu = wire[3] == 1;
        long lastQueued = Long.MIN_VALUE, lastActual = Long.MIN_VALUE;
        int allActual = 0, measuredActual = 0, late = 0;
        boolean distinct = true;
        for (int i = 1; i <= COUNT; i++) {
            validPts(i, field(i, PTS));
            long at = field(i, QUEUED), in = field(i, STAGE_IN), out = field(i, STAGE_OUT);
            long deadline = field(i, DUE), actual = field(i, ACTUAL);
            if (field(i, ORDINAL) != i || in <= 0 || out < in || at < out || at <= lastQueued ||
                deadline != (i <= PRECHECK ? 0 : dueNs(anchor, i)) || actual < 0 ||
                (actual > 0 && (!timing || actual < lastActual)) ||
                decodeWaitNs[i - 1] < 0 || (i > PRECHECK && field(i, HASH) != 0)) {
                throw new GateFailure("NATIVE_STATS_ORDER ordinal=" + i);
            }
            if (actual > 0) {
                if (i > PRECHECK + 1 && actual == lastActual) distinct = false;
                lastActual = actual;
                allActual++;
                if (i > PRECHECK) measuredActual++;
            }
            lastQueued = at;
            if (i > PRECHECK && at > deadline) late++;
        }
        if (allActual != wire[5]) throw new GateFailure("NATIVE_DISPLAY_FEEDBACK_COUNT");
        actualCount = measuredActual;
        lateCount = late;
        actualDistinct = distinct;
    }

    private long field(int ordinal, int offset) { return data[HEADER + (ordinal - 1) * STRIDE + offset]; }

    private interface RowValue { long at(int ordinal); }

    private static long[] series(RowValue value) {
        long[] out = new long[TIMED];
        for (int i = PRECHECK + 1; i <= COUNT; i++) out[i - PRECHECK - 1] = value.at(i);
        return out;
    }

    static long nearestRank(long[] values, int pct) {
        if (values.length == 0 || pct < 1 || pct > 100) throw new IllegalArgumentException("percentile");
        long[] sorted = values.clone();
        Arrays.sort(sorted);
        int rank = (sorted.length * pct + 99) / 100;
        return sorted[rank - 1];
    }

    private static String durations(long[] all) {
        long[] samples = Arrays.stream(all).filter(v -> v >= 0).toArray();
        if (samples.length == 0) return "N/A";
        return String.format(Locale.ROOT, "%.2f / %.2f / %.2f ms%s",
            nearestRank(samples, 50) / 1e6, nearestRank(samples, 95) / 1e6,
            nearestRank(samples, 99) / 1e6,
            samples.length == TIMED ? "" : " (" + samples.length + "/" + TIMED + ")");
    }

    private String metric(int column) { return durations(series(i -> field(i, column))); }

    private String gpuP95(int column) {
        long[] subset = Arrays.stream(series(i -> field(i, column))).filter(v -> v >= 0).toArray();
        if (subset.length == 0) return "N/A";
        return String.format(Locale.ROOT, "%.2f%s", nearestRank(subset, 95) / 1e6,
            subset.length == TIMED ? "" : "*");
    }

    String screenshot(String codec, int thermalBefore, int thermalAfter) {
        double submits = ((TIMED - 1) * 1e9) / (field(COUNT, QUEUED) - field(PRECHECK + 1, QUEUED));
        String feedback;
        if (actualCount == TIMED && actualDistinct) {
            double actualFps = ((TIMED - 1) * 1e9) / (field(COUNT, ACTUAL) - field(PRECHECK + 1, ACTUAL));
            feedback = String.format(Locale.ROOT, "%.2f fps (%d/%d)", actualFps, actualCount, TIMED);
        } else {
            feedback = !timing ? "不可用，不推断掉帧" : !actualDistinct ? "有重复时间戳，不报实际频率" :
                "不完整 " + actualCount + "/" + TIMED + "，不报实际频率";
        }
        String submitted = String.format(Locale.ROOT, "%.2f fps | 超提交截止 %d/%d", submits, lateCount, TIMED);
        String perFrame = durations(series(i -> field(i, QUEUED) - field(i, STAGE_IN)));
        return "G7-1080/24 · 288/288 · EOS ✓\n" +
            "前三帧 P010 + SDR 像素通过；计时帧 #4–288\n" +
            "1920×1080 全处理 → 384×216 SDR 预览\n" +
            codec + "\n提交 " + submitted + "\n实际呈现反馈 " + feedback +
            "\nP50 / P95 / P99（仅计时帧）\nP010 暂存起点→提交 " + perFrame +
            "\n解码取帧等待 " + durations(series(i -> decodeWaitNs[i - 1])) +
            "\n图像暂存 " + durations(series(i -> field(i, STAGE_OUT) - field(i, STAGE_IN))) +
            "\n测量/运动墙钟 " + metric(ANALYSIS) + "\nCPU 曲线 " + metric(CONTROLLER) +
            "\nGPU 计时 " + (gpu ? "已取得（详细本机日志）" : "不可用") +
            " | 热状态 " + thermalBefore + "→" + thermalAfter +
            (gpu ? "\nGPU P95 ms 上传/色度/TV2/运动/映射\n" +
                gpuP95(GPU_UPLOAD) + " / " + gpuP95(GPU_CHROMA) + " / " + gpuP95(GPU_TV2) + " / " +
                gpuP95(GPU_MOTION) + " / " + gpuP95(GPU_TONE) + "（*为部分样本）" : "") +
            "\n不是裸跑上限、4K 成绩或面板 HDR";
    }

    String detailed() {
        return "stage_to_submit_p509599=" + durations(series(i -> field(i, QUEUED) - field(i, STAGE_IN))) +
            " acquire_wait=" + metric(ACQUIRE) + " analysis_wall=" + metric(ANALYSIS) +
            " cpu_curve=" + metric(CONTROLLER) + " tone_fence_wall=" + metric(TONE_FENCE) +
            " present_call=" + metric(PRESENT_CALL) + " gpu_upload=" + metric(GPU_UPLOAD) +
            " gpu_chroma_rgb=" + metric(GPU_CHROMA) + " gpu_tv2=" + metric(GPU_TV2) +
            " gpu_motion=" + metric(GPU_MOTION) + " gpu_tone_adapter=" + metric(GPU_TONE);
    }
}
