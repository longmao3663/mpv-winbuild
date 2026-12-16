package dev.hdr210.preview;

/** Decoder of an optional versioned native snapshot. A malformed report must not affect playback. */
final class NativeTiming {
    static final int HEADER = 12, WIDTH = 5, VERSION = 1;
    static final long ACTUAL_PRESENT = 1;
    static final String[] STAGES = {
            "stage_to_submit", "p010_staging", "wsi_acquire", "analysis",
            "controller_wall", "controller_cpu", "tone_and_present", "gpu_upload", "gpu_rgb_chroma",
            "gpu_tv2", "gpu_motion", "gpu_tone_preview", "gpu_motion_m0", "gpu_motion_m1",
            "gpu_motion_m2", "gpu_motion_m3", "gpu_motion_m4", "gpu_motion_m5", "gpu_motion_m6",
            "gpu_motion_m7", "gpu_motion_m8", "gpu_readback"
    };

    final long[] values;
    final String availability;
    private NativeTiming(String availability, long[] values) {
        this.availability = availability;
        this.values = values;
    }
    static NativeTiming unavailable(String code) { return new NativeTiming(code, null); }

    static NativeTiming from(long[] a, int submitted, long firstPts, long lastPts) {
        if (a == null) return unavailable("native_snapshot_missing");
        if (a.length != HEADER + WIDTH * STAGES.length || a[0] != VERSION || a[1] != HEADER
                || a[2] != WIDTH || a[3] != STAGES.length || submitted <= 0
                || a[4] != submitted || a[5] != firstPts || a[6] != lastPts
                || (a[7] & ~ACTUAL_PRESENT) != 0 || a[8] < 0 || a[8] > submitted
                || a[11] < 0 || a[11] > 64) return unavailable("native_snapshot_rejected");
        if ((a[7] & ACTUAL_PRESENT) != 0) {
            if (a[8] != submitted || a[9] <= 0 || a[10] < a[9]
                    || (submitted > 1 && a[10] == a[9])) return unavailable("native_snapshot_rejected");
        } else if (a[9] != -1 || a[10] != -1) return unavailable("native_snapshot_rejected");
        for (int j = HEADER; j < a.length; j += WIDTH) {
            long count = a[j];
            if (count < 0 || count > submitted) return unavailable("native_snapshot_rejected");
            long previous = -1;
            for (int col = 1; col < WIDTH; col++) {
                long value = a[j+col];
                if (value < -1 || value > 86_400_000_000_000L
                        || (count < submitted && value != -1)
                        || (col >= 2 && value != -1 && previous > value)) {
                    return unavailable("native_snapshot_rejected");
                }
                if (col >= 2 && value >= 0) previous = value;
            }
        }
        return new NativeTiming("available", a.clone());
    }

    boolean hasActual() { return values != null && (values[7] & ACTUAL_PRESENT) != 0; }
    long actualFeedbackCount() { return values == null ? -1 : values[8]; }
    long actualSpanNs() { return hasActual() ? values[10] - values[9] : -1; }
    int gpuBits() { return values == null ? 0 : (int)values[11]; }
    long stage(int index, int field) { return values[HEADER + index*WIDTH + field]; }
}
