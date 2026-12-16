package dev.hdr210.preview;

/** Strict format and bounded prefix only, separate from Media3 playback. Plain JVM testable. */
final class PreviewPolicy {
    static final int WIDTH = 1920, HEIGHT = 1080, VIEW_W = 384, VIEW_H = 216;
    static final long LENGTH_US = 12_000_000L, MAX_ACTIVE_MS = 120_000L, STALL_MS = 5_000L;
    static final int MAX_INPUT_AUS = 512, MAX_SAMPLE = 16 * 1024 * 1024;
    static final int MAX_RENDERED = 293; // resource guard, not a witness/pinned frame count
    static final long MAX_ABSOLUTE_PTS = 365L * 24 * 3600 * 1_000_000L;

    static int nominal(double fps) throws Failure {
        if (!Double.isFinite(fps) || (!near(fps, 24.0) && !near(fps, 24_000.0/1001))) {
            throw new Failure("UNSUPPORTED_RATE");
        }
        return (int) Math.round(1_000_000 / fps);
    }

    private static boolean near(double a, double b) { return Math.abs(a-b) <= .011; }

    /** Tolerate millisecond container quantization, not drift. Check both rational rates. */
    static final class Cadence {
        private static final long ALLOWED_DRIFT_US = 1_000L;
        private int viable = 3; // bit 0 = 24/1, bit 1 = 24000/1001
        private int count;
        private long start = -1, previous = -1;

        long append(long pts, int nominalUs) throws Failure {
            if (count == 0) {
                firstPts(pts);
                start = previous = pts;
                count = 1;
                return nominalUs;
            }
            long interval = delta(previous, pts);
            long elapsed = pts - start;
            if (Math.abs(elapsed - (count * 1_000_000L + 12)/24) > ALLOWED_DRIFT_US) viable &= ~1;
            if (Math.abs(elapsed - (count * 1_001_000_000L + 12_000)/24_000) > ALLOWED_DRIFT_US) viable &= ~2;
            if (viable == 0) throw new Failure("UNSUPPORTED_CADENCE");
            previous = pts;
            count++;
            return interval;
        }

        long elapsedAt(long pts) { return start < 0 || pts < start ? 0 : pts - start; }
        boolean atLimit(long pts) { return elapsedAt(pts) >= LENGTH_US; }
    }

    static long delta(long previous, long pts) throws Failure {
        if (pts < 0 || pts > MAX_ABSOLUTE_PTS || previous < 0 || pts <= previous) {
            throw new Failure("UNSUPPORTED_PTS");
        }
        long elapsed = pts - previous;
        if (elapsed < 41_000 || elapsed > 42_500) throw new Failure("UNSUPPORTED_CADENCE");
        return elapsed;
    }

    static void firstPts(long pts) throws Failure {
        if (pts < 0 || pts > MAX_ABSOLUTE_PTS) throw new Failure("UNSUPPORTED_PTS");
    }

    static void plane(int row, int pixel, int samples, int rows, int available) throws Failure {
        if (!((pixel == 2 || pixel == 4) && samples > 0 && rows > 0 && row > 0 && row % 2 == 0)) {
            throw new Failure("P010_PLANES");
        }
        long rowUse = (long) (samples-1) * pixel + 2;
        if (row < rowUse || (long) (rows-1) * row + rowUse > available) {
            throw new Failure("P010_PLANES");
        }
    }

    static final class Failure extends Exception {
        final String code;
        Failure(String code) { super(code); this.code = code; }
    }

    static String reason(String code) {
        switch (code) {
            case "NO_BUNDLE": return "当前安装包没有本地 HDR210 引擎。返回可继续用系统播放器。";
            case "NO_ABI": return "预览仅支持 Android 13+ 的 ARM64 进程。";
            case "GRAPH_MISSING": case "GRAPH_DIGEST": case "NATIVE_LOAD":
                return "本地 HDR210 引擎或固定资源未通过完整性检查。";
            case "FILE_ACCESS":
                return "文件不可读。请选择可随机读取的本机视频，不能用在线流。";
            case "DRM": return "受 DRM 保护的影片不能进入此预览。";
            case "UNSUPPORTED_SOURCE": case "UNSUPPORTED_PROFILE":
                return "仅接受无旋转的 1920×1080 HEVC Main10 文件，不支持 4K、SDR 或其他视频格式。";
            case "UNSUPPORTED_COLOR":
                return "片源需有明确的 BT.2020 / PQ / 限量范围标签。不会把 SDR、HLG、DV 当作 HDR10。";
            case "UNSUPPORTED_RATE": case "UNSUPPORTED_CADENCE": case "UNSUPPORTED_PTS":
                return "仅支持连续 23.976/24p 样本，时间戳不得重复、倒退或跳变。";
            case "CODEC_UNAVAILABLE": case "CODEC_FAILURE":
                return "未找到可用的 Qualcomm Main10/P010 硬解码链路，或解码失败。";
            case "P010_OUTPUT": case "P010_PLANES":
                return "实际解码输出不是预期的完整 P010 平面，预览已停止。";
            case "NO_OUTPUT": case "WALL_TIMEOUT":
                return "解码或渲染超时，未继续处理剩余影片。";
            case "SAMPLE_LIMIT": case "FRAME_LIMIT":
                return "输入超出本版的预览资源限制，或不是支持的恒定帧率片源。";
            case "EMPTY_VIDEO": return "未解出完整视频帧。";
            case "SURFACE_LOST": return "预览画面已被系统回收，可从头重试。";
            case "NATIVE_UNSUPPORTED": return "本机 GPU/Vulkan 或 SDR 窗口格式不满足 HDR210 要求。";
            case "HDR_DISPLAY_UNAVAILABLE": return "当前显示模式未声明 HDR10，未开始 PQ 预览。";
            case "HDR_DISPLAY_CHANGED": return "显示模式或 HDR 画面窗口已变化，本次 PQ 预览已停止。";
            case "HDR_OUTPUT_UNSUPPORTED": return "未能确认 10 位 BT.2020/PQ 输出，本次预览已停止。没有自动改为 SDR。";
            case "ENGINE_BUSY": return "之前的预览仍在关闭，请稍后重试。";
            case "NATIVE_CLEANUP": return "未能确认渲染资源已释放，建议退出应用后重新启动。";
            default: return "HDR210 预览未完成。可用系统播放器打开同一影片。";
        }
    }

    static void rc(String phase, int code) throws Failure {
        if (code == 0) return;
        if (code == -77) throw new Failure("NATIVE_UNSUPPORTED");
        throw new Failure("NATIVE_" + phase + "_" + (-((long) code)));
    }
}
