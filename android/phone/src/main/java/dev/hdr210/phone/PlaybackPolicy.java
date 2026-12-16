package dev.hdr210.phone;

import java.util.Locale;

/** UI-independent, covered by tests/PolicyTest.java. Times are always milliseconds. */
final class PlaybackPolicy {
    static final int TICKS = 10_000;
    static final int AUTO = -1;
    static final int OFF = -2;
    static final int MAX_RECENT = 10;
    static final float[] SPEEDS = {0.5f, 0.75f, 1f, 1.25f, 1.5f, 1.75f, 2f};
    static final String TEST_SDR = "asset:///av-test.mp4";
    static final String TEST_PQ = "asset:///pq-test.mp4";

    static String time(long ms) {
        if (ms < 0) return "--:--";
        long s = ms / 1000;
        return s >= 3600
                ? String.format(Locale.ROOT, "%d:%02d:%02d", s/3600, s/60 % 60, s % 60)
                : String.format(Locale.ROOT, "%02d:%02d", s/60, s % 60);
    }

    static String speed(float speed) {
        return (speed == (int) speed ? Integer.toString((int) speed) : Float.toString(speed)) + "×";
    }

    static boolean test(String source) {
        return TEST_SDR.equals(source) || TEST_PQ.equals(source);
    }

    static String testName(String uri) {
        return TEST_PQ.equals(uri) ? "HDR10 · 灰阶测试" : "SDR · 双音轨与字幕";
    }

    static long resume(long pos, long duration, boolean ended) {
        if (ended || pos < 1000) return 0;
        if (duration > 0 && pos >= duration - Math.min(5000, duration/20)) return 0;
        return pos;
    }

    static long seek(long pos, long duration, int delta) {
        if (duration <= 0) return 0;
        return Math.max(0, Math.min(duration-1, Math.min(duration-1, Math.max(0, pos)) + delta));
    }

    static int ticks(long ms, long duration) {
        if (duration <= 0 || ms <= 0) return 0;
        return Math.min(TICKS, (int) Math.round(ms / (double) duration * TICKS));
    }

    static long millis(int ticks, long duration) {
        if (duration <= 0) return 0;
        return Math.min(duration - 1, Math.round(duration * (Math.max(0, ticks) / (double) TICKS)));
    }

    static int[] fit(int w, int h, float aspect, boolean crop) {
        if (w < 1 || h < 1 || !Float.isFinite(aspect) || aspect < 0.05f || aspect > 20f) {
            return new int[]{w, h};
        }
        boolean fillWidth = (w / (float) h < aspect) != crop;
        return fillWidth
                ? new int[]{w, Math.max(1, Math.round(w / aspect))}
                : new int[]{Math.max(1, Math.round(h * aspect)), h};
    }

    // Only used on screen and in the local, non-backed-up history. Never in exported data.
    static String title(String name) {
        if (name == null) return "本地影片";
        int end = Math.max(name.lastIndexOf('/'), name.lastIndexOf('\\'));
        String result = name.substring(end + 1).replaceAll("[\\p{Cc}\\p{Cf}]", "").trim();
        if (result.isEmpty()) return "本地影片";
        return result.substring(0, Math.min(result.length(), 160));
    }

    // Strict token allowlist for machine-generated decoder/format/error names. No freeform metadata.
    static String token(String input) {
        return input != null && input.matches("[A-Za-z0-9_.+\\-]{1,96}") ? input : "unknown";
    }

    static String codec(String sampleMimeType) {
        if (sampleMimeType == null) return "unknown";
        int slash = sampleMimeType.indexOf('/');
        return token(sampleMimeType.substring(slash + 1));
    }
}
