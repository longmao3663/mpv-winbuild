package dev.hdr210.preview;

import java.util.concurrent.atomic.AtomicBoolean;
import java.util.function.BooleanSupplier;
import java.util.function.LongSupplier;

import static dev.hdr210.preview.PreviewPolicy.Failure;

/** Busy requests never wait for GPU/codec work. The owner parks with no frame or JNI stage pending. */
final class PauseGate {
    enum State { RUNNING, PAUSING, PAUSED, RESUMING, STOPPING }
    private final LongSupplier clock;
    private final AtomicBoolean canceled;
    private final long start;
    private boolean wanted;
    private int pauses;
    private long parkedAt, parkedTotal;
    private boolean parked;

    PauseGate(LongSupplier clock, AtomicBoolean canceled) {
        this.clock = clock;
        this.canceled = canceled;
        start = clock.getAsLong();
    }

    synchronized State state() {
        if (canceled.get()) return State.STOPPING;
        if (parked) return wanted ? State.PAUSED : State.RESUMING;
        return wanted ? State.PAUSING : State.RUNNING;
    }

    synchronized void toggle() {
        if (canceled.get()) return;
        wanted = !wanted;
        notifyAll();
    }

    synchronized boolean cancel() {
        if (!canceled.compareAndSet(false, true)) return false;
        notifyAll();
        return true;
    }

    private long elapsed(long begin, long now) { return Math.max(0, now-begin); }

    synchronized long wallNs() { return elapsed(start, clock.getAsLong()); }

    synchronized long activeNs() {
        long now = clock.getAsLong();
        return Math.max(0, elapsed(start, now) - parkedTotal - (parked ? elapsed(parkedAt, now) : 0));
    }

    synchronized long pausedNs() {
        return parkedTotal + (parked ? elapsed(parkedAt, clock.getAsLong()) : 0);
    }

    synchronized int count() { return pauses; }

    /** Worker only; never call while holding the current Image or with nativeStage outstanding. */
    synchronized void boundary(BooleanSupplier validSurface, Runnable notifyOwner) throws Failure {
        if (!wanted || canceled.get()) return;
        parkedAt = clock.getAsLong();
        parked = true;
        pauses++;
        try {
            notifyOwner.run();
            while (wanted && !canceled.get()) {
                if (!validSurface.getAsBoolean()) throw new Failure("SURFACE_LOST");
                wait(150);
            }
        } catch (InterruptedException interrupted) {
            Thread.currentThread().interrupt();
            canceled.set(true);
            throw new Failure("CANCELLED");
        } finally {
            parkedTotal += elapsed(parkedAt, clock.getAsLong());
            parked = false;
            notifyOwner.run();
        }
    }
}
