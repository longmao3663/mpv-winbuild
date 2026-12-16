package dev.hdr210.preview;

import java.util.concurrent.CountDownLatch;
import java.util.concurrent.atomic.AtomicBoolean;

public final class OutputLeaseTest {
    public static void main(String[] args) throws Exception {
        final PreviewOutput.Mode sdr=PreviewOutput.Mode.SDR,pq=PreviewOutput.Mode.PQ;
        assert PreviewOutput.Mode.restore("PQ")==pq;
        assert PreviewOutput.Mode.restore(null)==sdr && PreviewOutput.Mode.restore("UNKNOWN")==sdr;
        final PreviewOutput.Lease first=new PreviewOutput.Lease(pq,7);
        assert first.matches(pq,7);
        assert !first.matches(pq,8) && !first.matches(sdr,7);
        final CountDownLatch ready=new CountDownLatch(1), test=new CountDownLatch(1);
        final AtomicBoolean rendererAllowed=new AtomicBoolean(true);
        final Thread render=new Thread(() -> {
            ready.countDown();
            try { test.await(); } catch (InterruptedException e) { throw new AssertionError(e); }
            rendererAllowed.set(first.matches(pq,7));
        });
        render.start();
        assert ready.await(5,java.util.concurrent.TimeUnit.SECONDS);
        first.invalidate("HDR_DISPLAY_CHANGED");
        first.invalidate("SURFACE_LOST");
        test.countDown();
        render.join(5000);
        assert !render.isAlive() && !rendererAllowed.get() && !first.valid();
        assert "HDR_DISPLAY_CHANGED".equals(first.reason());
        final PreviewOutput.Lease sdrFresh=new PreviewOutput.Lease(sdr,8);
        assert sdrFresh.matches(sdr,8) && !sdrFresh.matches(pq,8) && !first.matches(pq,8);
        final PreviewOutput.Lease pqFresh=new PreviewOutput.Lease(pq,9);
        assert pqFresh.valid() && !pqFresh.matches(sdr,9) && sdrFresh.valid();
        assert !pq.assets.equals(sdr.assets) && !pq.pins.equals(sdr.pins) && !pq.report.equals(sdr.report);
        try { new PreviewOutput.Lease(pq,0); assert false; } catch (IllegalArgumentException expected) {}
        System.out.println("PASS separate SDR/PQ mode, exact generation, atomic invalidation and no stale re-authorization");
    }
}
