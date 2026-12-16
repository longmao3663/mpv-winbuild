package dev.hdr210.preview;

/** Optional SDR-only diagnostic, independent of native timing v1. Numbers only. */
final class ControllerPhases {
    static final int VERSION=1, HEADER=7, WIDTH=5, WALL=0, CPU=1, ROWS=8;
    static final long BIN_NS=250_000;
    static final String[] KEYS={"draft","shadow","scene","finalize"};
    static final String[] LABELS={"曲线草稿","阴影调整","场景统计","LUT 定稿"};
    private final long[] wire;
    final String status;

    private ControllerPhases(String status,long[] wire) { this.status=status; this.wire=wire; }
    static ControllerPhases disabled() { return new ControllerPhases("disabled",null); }
    static ControllerPhases unavailable(String fixedCode) { return new ControllerPhases(fixedCode,null); }
    boolean requested() { return !status.equals("disabled"); }
    boolean available() { return wire!=null; }
    long row(int phase,int clock,int field) {
        return wire[HEADER+WIDTH*(phase*2+clock)+field];
    }

    static ControllerPhases from(long[] a,int count,long firstPts,long lastPts) {
        if (a==null) return unavailable("missing");
        if (a.length!=HEADER+WIDTH*ROWS || a[0]!=VERSION || a[1]!=HEADER || a[2]!=WIDTH || a[3]!=ROWS ||
                count<=0 || a[4]!=count || firstPts<0 || a[5]!=firstPts || a[6]!=lastPts ||
                lastPts<firstPts || ((count==1)!=(lastPts==firstPts))) return unavailable("rejected");
        boolean partial=false;
        for (int r=0;r<ROWS;r++) {
            int k=HEADER+r*WIDTH;
            long n=a[k];
            if (n<0 || n>count) return unavailable("rejected");
            if (n<count) partial=true;
            long prev=-1;
            for (int f=1;f<WIDTH;f++) {
                long ns=a[k+f];
                if (ns< -1 || ns>86_400_000_000_000L || (n<count && ns!=-1) ||
                        (f>=2 && ns>=0 && (prev>ns || ns%BIN_NS!=BIN_NS-1)))
                    return unavailable("rejected");
                if (f>=2) {
                    // Once a percentile falls outside the bounded histogram,
                    // a higher percentile cannot become available again.
                    if (f>2 && a[k+f-1]<0 && ns>=0) return unavailable("rejected");
                    prev=ns;
                }
            }
        }
        return new ControllerPhases(partial?"partial":"available",a.clone());
    }
}
