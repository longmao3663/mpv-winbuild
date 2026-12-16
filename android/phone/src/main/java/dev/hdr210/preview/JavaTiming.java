package dev.hdr210.preview;

import java.util.Arrays;

/** Exact per-frame Java wall-time metrics. First three frames are kept in the image history, not sample stats. */
final class JavaTiming {
    static final int WARMUP = 3;
    static final int INPUT_WAIT = 0, READ_QUEUE = 1, OUTPUT_WAIT = 2,
            STAGE = 3, COMMIT = 4, FRAME_INTERVAL = 5;
    static final String[] STAGES = {
            "decoder_input_poll", "extractor_and_input_queue", "decoder_output_poll",
            "p010_get_stage_release", "native_commit_call", "active_commit_interval"
    };

    static final class Stat {
        final int count;
        final long meanNs, p50Ns, p95Ns, p99Ns;
        Stat(long[] values, int count) {
            this.count = count;
            if (count == 0) { meanNs = p50Ns = p95Ns = p99Ns = -1; return; }
            Arrays.sort(values, 0, count);
            long sum = 0;
            for (int i = 0; i < count; i++) sum += values[i];
            meanNs = sum / count;
            p50Ns = percentile(values, count, 50);
            p95Ns = percentile(values, count, 95);
            p99Ns = percentile(values, count, 99);
        }
        private static long percentile(long[] values, int count, int percent) {
            return values[(count * percent + 99) / 100 - 1];
        }
    }

    private static final long MAX_TIME_NS = PreviewPolicy.MAX_ACTIVE_MS * 1_000_000L;
    private final long[] pending = new long[STAGES.length];
    private final long[][] samples = new long[STAGES.length][PreviewPolicy.MAX_RENDERED];
    private int observed, sampleCount;
    private long firstWall = -1, lastWall = -1, lastActive = -1;

    void add(int stage, long elapsedNs) {
        pending[stage] = Math.min(MAX_TIME_NS, pending[stage] + Math.max(0, Math.min(MAX_TIME_NS, elapsedNs)));
    }

    void committed(int ordinal, long commitWallNs, long commitActiveNs) {
        if (ordinal != observed+1 || ordinal > PreviewPolicy.MAX_RENDERED) throw new IllegalArgumentException("ordinal");
        if (observed == 0) firstWall = commitWallNs;
        if (lastActive >= 0) pending[FRAME_INTERVAL] = Math.max(0, commitActiveNs - lastActive);
        lastActive = commitActiveNs;
        lastWall = commitWallNs;
        if (ordinal > WARMUP) {
            for (int s = 0; s < STAGES.length; s++) samples[s][sampleCount] = pending[s];
            sampleCount++;
        }
        Arrays.fill(pending, 0);
        observed++;
    }

    long firstCommitWallNs() { return firstWall; }
    long commitSpanNs() { return lastWall > firstWall && firstWall >= 0 ? lastWall-firstWall : -1; }
    Stat[] finish() {
        Stat[] stat = new Stat[STAGES.length];
        for (int i = 0; i < stat.length; i++) stat[i] = new Stat(samples[i], sampleCount);
        return stat;
    }

    static double comparableRate(int count, long spanNs, boolean completed, int pauses) {
        if (!completed || pauses != 0 || count < 2 || spanNs <= 0) return -1;
        return (count-1) * 1_000_000_000.0 / spanNs;
    }
}
