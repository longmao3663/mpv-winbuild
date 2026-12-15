package dev.hdr210.stream1080;

import java.util.Arrays;

public final class MetricsTest {
    private static final long BASE = 5_000_000_000L;
    private static final long[] WAIT = new long[288];

    private static int row(int ordinal) { return 8 + (ordinal - 1) * 22; }

    private static long[] wire(boolean useActual) {
        long[] result = new long[8 + 288 * 22];
        int[] header = new int[]{1, 22, 288, 1, useActual ? 1 : 0, useActual ? 288 : 0, 1, 64};
        for (int i = 0; i < header.length; i++) result[i] = header[i];
        for (int i = 1; i <= 288; i++) {
            int r = row(i);
            long due = Metrics.dueNs(BASE, i);
            result[r] = i;
            result[r + 1] = Metrics.ptsUs(i);
            result[r + 2] = i <= 3 ? 0 : due;
            result[r + 3] = due - 20_000_000;
            result[r + 4] = due - 18_000_000;
            result[r + 5] = i <= 3 ? 1_000_000 : 0;
            result[r + 7] = 12_000_000;
            result[r + 8] = 3_000_000;
            result[r + 11] = due - 1_000_000;
            result[r + 12] = useActual ? due : 0;
            result[r + 14] = 1_000_000;
            result[r + 15] = 2_000_000;
            result[r + 16] = 3_000_000;
            result[r + 17] = 4_000_000;
            result[r + 18] = 5_000_000;
        }
        return result;
    }

    private static void need(boolean ok) {
        if (!ok) throw new AssertionError("metrics assertion failed");
    }

    private static void reject(long[] broken) throws Exception {
        try {
            new Metrics(broken, WAIT, BASE);
        } catch (GateFailure expected) {
            return;
        }
        throw new AssertionError("malformed metrics accepted");
    }

    public static void main(String[] args) throws Exception {
        Arrays.fill(WAIT, 500_000);
        need(Metrics.ptsUs(1) == 0 && Metrics.ptsUs(2) == 41666 && Metrics.ptsUs(3) == 83333);
        need(Metrics.ptsUs(288) == 11958333);
        need(Metrics.startNs(BASE, 4) == BASE);
        need(Metrics.dueNs(BASE, 288) - BASE == 11_875_000_000L);
        need(Metrics.nearestRank(new long[]{5, 1, 3, 2, 4}, 50) == 3);
        need(Metrics.nearestRank(new long[]{5, 1, 3, 2, 4}, 95) == 5);
        long[] ok = wire(true);
        String valid = new Metrics(ok, WAIT, BASE).screenshot("c2.test", 0, 1);
        need(valid.contains("提交 24.00 fps") && valid.contains("实际呈现反馈 24.00 fps (285/285)"));
        need(valid.contains("超提交截止 0/285"));
        need(valid.contains("12.00 / 12.00 / 12.00 ms"));
        long[] late = wire(true);
        late[row(33) + 11] = late[row(33) + 2] + 500_000;
        need(new Metrics(late, WAIT, BASE).screenshot("c2.test", 1, 1).contains("超提交截止 1/285"));
        long[] partial = wire(true);
        partial[row(35) + 12] = 0;
        partial[5]--;
        need(new Metrics(partial, WAIT, BASE).screenshot("c2.test", 0, 0).contains("不完整 284/285"));
        long[] repeats = wire(true);
        repeats[row(36) + 12] = repeats[row(35) + 12];
        need(new Metrics(repeats, WAIT, BASE).screenshot("c2.test", 0, 0).contains("有重复时间戳"));
        need(new Metrics(wire(false), WAIT, BASE).screenshot("c2.test", 0, 0).contains("不可用，不推断掉帧"));
        long[] bad = wire(true); bad[row(23)] = 22; reject(bad);
        bad = wire(true); bad[row(17) + 1] += 2; reject(bad);
        bad = wire(true); bad[row(18) + 2] -= 1; reject(bad);
        bad = wire(true); bad[row(28) + 5] = 1; reject(bad);
        bad = wire(true); bad[6] = 0; reject(bad);
        bad = wire(true); bad[5] -= 1; reject(bad);
        reject(Arrays.copyOf(ok, ok.length - 1));
        System.out.println("PASS: 288 rows, 285 timed, exact CFR + deadlines, nearest-rank percentiles, feedback and EOS negatives");
    }
}
