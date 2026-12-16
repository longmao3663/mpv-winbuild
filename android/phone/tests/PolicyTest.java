package dev.hdr210.phone;

import java.util.Objects;
import static dev.hdr210.phone.PlaybackPolicy.*;

public final class PolicyTest {
    static int assertions;
    static void eq(Object expected, Object value) {
        assertions++;
        if (!Objects.equals(expected, value)) throw new AssertionError("Expected " + expected + ", got " + value);
    }
    public static void main(String[] args) {
        eq("--:--", time(-1));
        eq("00:00", time(0));
        eq("01:05", time(65_067));
        eq("1:00:00", time(3_600_000));
        eq("30:12:35", time(108_755_120));
        eq("1×", speed(1));
        eq("0.75×", speed(.75f));
        eq(0L, resume(960, 4800, false));
        eq(1100L, resume(1100, 4800, false));
        eq(0L, resume(4640, 4800, false));
        eq(0L, resume(3620000, 8000000, true));
        eq(0L, resume(7995000, 8000000, false));
        eq(7994999L, resume(7994999, 8000000, false));
        eq(15000L, resume(15000, -1, false));
        eq(0L, seek(3000, 360000, -10000));
        eq(359999L, seek(358000, 360000, 10000));
        eq(13000L, seek(3000, 360000, 10000));
        eq(0L, seek(3000, -1, 10000));
        eq(0L, millis(5000, -1));
        eq(0L, millis(-10, 100));
        eq(4999L, millis(TICKS, 5000));
        eq(5000, ticks(4444, 8888));
        eq(0, ticks(1, -1));
        eq(TICKS, ticks(6000, 5000));
        for (int tick = 0; tick < TICKS; ++tick) eq(tick, ticks(millis(tick, 3_656_789), 3_656_789));
        for (int[] s : new int[][]{{1080, 2400}, {1920, 1080}, {720, 720}, {640, 360}}) {
            for (float ratio : new float[]{.5f, 4/3f, 1.0f, 16/9f, 2.4f}) {
                int[] fitted = fit(s[0], s[1], ratio, false);
                int[] cropped = fit(s[0], s[1], ratio, true);
                eq(true, fitted[0] <= s[0] && fitted[1] <= s[1]);
                eq(true, cropped[0] >= s[0] && cropped[1] >= s[1]);
                eq(true, Math.abs(fitted[0] / (float) fitted[1] - ratio) < .02f);
            }
        }
        eq("本地影片", title(null));
        eq("中文 电影.mp4", title("content://private/folder/\n中文 电影.mp4\u202e"));
        eq("unknown", token("content://media/123"));
        eq("unknown", token("/storage/emulated/0/Download/video"));
        eq("unknown", token("\nerror"));
        eq("c2.qti.hevc.decoder", token("c2.qti.hevc.decoder"));
        eq("hevc", codec("video/hevc"));
        eq("unknown", codec("foo/content://secret/path"));
        eq(true, test(TEST_SDR));
        eq(true, test(TEST_PQ));
        eq(false, test("asset:///other.mp4"));
        eq(false, test("content://media/av-test.mp4"));
        System.out.println("PASS playback policy: " + assertions + " assertions");
    }
}
