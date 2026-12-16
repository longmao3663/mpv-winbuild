package dev.hdr210.preview;

import java.util.concurrent.atomic.AtomicReference;

/** The explicit experiment mode and its one-way, single-use display lease. */
final class PreviewOutput {
    enum Mode {
        SDR("HDR210 → SDR", "384x216_SDR_preview", "owner-hdr210-preview", "preview-pins.tsv"),
        PQ("HDR210 → HDR PQ", "384x216_BT2020_PQ_400nit_preview", "owner-hdr210-pq-preview", "pq-preview-pins.tsv");

        final String label, report, assets, pins;
        Mode(String label,String report,String assets,String pins) {
            this.label=label;
            this.report=report;
            this.assets=assets;
            this.pins=pins;
        }

        boolean isPq() { return this == PQ; }
        static Mode restore(String saved) { return "PQ".equals(saved) ? PQ : SDR; }
    }

    static final class Lease {
        final Mode mode;
        final long generation;
        private final AtomicReference<String> invalid = new AtomicReference<>();
        Lease(Mode mode, long generation) {
            if (mode == null || generation <= 0) throw new IllegalArgumentException("invalid output lease");
            this.mode=mode;
            this.generation=generation;
        }
        boolean valid() { return invalid.get() == null; }
        String reason() { return invalid.get(); }
        void invalidate(String reason) {
            if (reason == null) throw new IllegalArgumentException("reason");
            invalid.compareAndSet(null,reason);
        }
        boolean matches(Mode mode,long generation) {
            return valid() && this.mode == mode && this.generation == generation;
        }
    }

    private PreviewOutput() {}
}
