package dev.hdr210.preview;

import java.util.Arrays;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.atomic.AtomicBoolean;
import java.util.concurrent.atomic.AtomicLong;
import java.util.concurrent.atomic.AtomicReference;

public final class TelemetryTest {
    static int assertions;
    static void check(boolean ok,String msg) {
        assertions++;
        if (!ok) throw new AssertionError(msg);
    }
    static void close(double expected,double got) { check(Math.abs(expected-got)<1e-6, expected+" != "+got); }
    static void done(CountDownLatch latch) throws Exception { check(latch.await(4,TimeUnit.SECONDS),"worker barrier"); }

    static void pause() throws Exception {
        AtomicLong clock = new AtomicLong(32);
        AtomicBoolean canceled = new AtomicBoolean();
        PauseGate p = new PauseGate(clock::get,canceled);
        check(p.state()==PauseGate.State.RUNNING,"new run");
        p.toggle();
        check(p.state()==PauseGate.State.PAUSING,"pause deferred while frame in flight");
        p.toggle();
        p.boundary(()->true,()->{throw new AssertionError("canceled request must not park");});
        check(p.count()==0 && p.state()==PauseGate.State.RUNNING,"cancel pending pause");
        CountDownLatch staged = new CountDownLatch(1), complete = new CountDownLatch(1),
                ack = new CountDownLatch(1), after = new CountDownLatch(1);
        AtomicReference<Throwable> error = new AtomicReference<>();
        AtomicLong clockAtStage = new AtomicLong();
        Thread owner = new Thread(()->{
            try {
                staged.countDown();
                if (!complete.await(4,TimeUnit.SECONDS)) throw new AssertionError("frame completion");
                clockAtStage.set(clock.get());
                p.boundary(()->true,ack::countDown);
                after.countDown();
            } catch (Throwable e) { error.set(e); }
        });
        owner.start();
        done(staged);
        clock.set(90);
        p.toggle(); // must return without waiting for owner to complete the simulated native commit
        check(p.state()==PauseGate.State.PAUSING && p.count()==0,"inflight until committed");
        clock.set(100);
        complete.countDown();
        done(ack);
        check(p.state()==PauseGate.State.PAUSED && p.count()==1 && clockAtStage.get()==100,
                "parked only after complete frame");
        clock.set(3100);
        check(p.wallNs()==3068 && p.pausedNs()==3000 && p.activeNs()==68,"pause excluded from active");
        check(after.getCount()==1,"no further native work while paused");
        p.toggle();
        done(after);
        owner.join(2000);
        check(!owner.isAlive() && error.get()==null && p.state()==PauseGate.State.RUNNING,"resume same worker");
        clock.set(4100);
        check(p.activeNs()==1068 && p.pausedNs()==3000,"active resumed");

        CountDownLatch again = new CountDownLatch(1), stopped = new CountDownLatch(1);
        p.toggle();
        Thread stop = new Thread(()->{
            try { p.boundary(()->true,again::countDown); stopped.countDown(); }
            catch (Throwable e) { error.set(e); }
        });
        stop.start();
        done(again);
        check(p.cancel() && !p.cancel(),"idempotent cancel");
        done(stopped);
        stop.join(2000);
        check(p.state()==PauseGate.State.STOPPING && error.get()==null,"cancel wakes parked worker");
        p.toggle();
        check(p.state()==PauseGate.State.STOPPING,"cancel prevents resume");

        AtomicBoolean surface = new AtomicBoolean(true), unrelated = new AtomicBoolean();
        PauseGate lost = new PauseGate(clock::get,unrelated);
        AtomicReference<Throwable> lostError = new AtomicReference<>();
        CountDownLatch lostAck = new CountDownLatch(1);
        lost.toggle();
        Thread lostThread = new Thread(()->{
            try { lost.boundary(surface::get,lostAck::countDown); }
            catch (Throwable e) { lostError.set(e); }
        });
        lostThread.start();
        done(lostAck);
        surface.set(false);
        lostThread.join(2000);
        check(!lostThread.isAlive() && lostError.get() instanceof PreviewPolicy.Failure
                && lostError.get().getMessage().equals("SURFACE_LOST"),"surface loss wakes paused boundary");
    }

    static long[] nativePacket(int n) {
        long[] v = new long[NativeTiming.HEADER+NativeTiming.WIDTH*NativeTiming.STAGES.length];
        System.arraycopy(new long[]{1,12,5,22,n,100000,225000,0,1,-1,-1,36},0,v,0,12);
        for (int i=NativeTiming.HEADER; i<v.length; i+=NativeTiming.WIDTH) {
            v[i] = 0;
            Arrays.fill(v,i+1,i+5,-1);
        }
        System.arraycopy(new long[]{n,190_200,250_000,500_000,750_000},0,v,12,5);
        return v;
    }

    static void timing() {
        JavaTiming j = new JavaTiming();
        for (int i = 1; i <= 288; i++) {
            j.add(JavaTiming.COMMIT,1000*i);
            j.add(JavaTiming.COMMIT,900);
            j.add(JavaTiming.INPUT_WAIT,-20);
            j.committed(i,i*90_000_000L,i*90_000_000L);
        }
        JavaTiming.Stat[] r = j.finish();
        check(j.firstCommitWallNs()==90_000_000L,"first commit startup wall timing");
        check(j.commitSpanNs()==287 * 90_000_000L,"exclude startup before first and after final commit");
        check(r[JavaTiming.COMMIT].count==285 && r[JavaTiming.COMMIT].p50Ns==146900
                && r[JavaTiming.COMMIT].p95Ns==274900 && r[JavaTiming.COMMIT].p99Ns==286900,"nearest-rank");
        check(r[JavaTiming.INPUT_WAIT].p99Ns==0 && r[JavaTiming.FRAME_INTERVAL].p99Ns==90_000_000,"wall stages");
        close(11.11111111,JavaTiming.comparableRate(288,j.commitSpanNs(),true,0));
        check(JavaTiming.comparableRate(288,j.commitSpanNs(),true,1)<0,"paused not comparable");
        check(JavaTiming.comparableRate(288,j.commitSpanNs(),false,0)<0,"failed not comparable");
        check(JavaTiming.comparableRate(1,j.commitSpanNs(),true,0)<0,"one frame not a rate");
        check(JavaTiming.comparableRate(288,0,true,0)<0,"invalid span");
    }

    static void wire() {
        int n = 4;
        long[] v=nativePacket(n);
        NativeTiming partial=NativeTiming.from(v,n,100000,225000);
        check(partial.values != null && !partial.hasActual() && partial.actualFeedbackCount()==1
                && partial.actualSpanNs()==-1 && partial.gpuBits()==36,"partial presentation distinct");
        v[8]=4;
        check(NativeTiming.from(v,n,100000,225000).values!=null
                && !NativeTiming.from(v,n,100000,225000).hasActual(),"sample count alone insufficient");
        v[7]=1;
        v[9]=731_000_000L;
        v[10]=1_031_000_000L;
        NativeTiming exact=NativeTiming.from(v,n,100000,225000);
        check(exact.hasActual() && exact.actualSpanNs()==300_000_000,"ordered full feedback");
        close(10,JavaTiming.comparableRate(n,exact.actualSpanNs(),true,0));
        v[7]=0;
        check(NativeTiming.from(v,n,100000,225000).values==null,"no pretend endpoints when incomplete");
        v[7]=1;
        v[8]=3;
        check(NativeTiming.from(v,n,100000,225000).values==null,"incomplete invalid flag");
        v[8]=4;
        v[9]=v[10]+1;
        check(NativeTiming.from(v,n,100000,225000).values==null,"regressing actual timestamps");
        v=nativePacket(n);
        check(NativeTiming.from(v,n+1,100000,225000).values==null,"mismatched count");
        check(NativeTiming.from(v,n,100001,225000).values==null,"mismatched PTS");
        v[12]=3;
        check(NativeTiming.from(v,n,100000,225000).values==null,"partial stage cannot report quantiles");
        Arrays.fill(v,13,17,-1);
        check(NativeTiming.from(v,n,100000,225000).values!=null,"partial stage statistics unknown");
        v[0]=2;
        check(NativeTiming.from(v,n,100000,225000).values==null,"unrecognized schema");
        check(NativeTiming.from(null,n,100000,225000).values==null,"optional absent");
    }

    public static void main(String[] argv) throws Exception {
        pause(); timing(); wire();
        System.out.println("PASS pause/cancel/Surface, exact Java timing and v1 telemetry wire: "+assertions+" assertions");
    }
}
