package dev.hdr210.preview;

import android.view.Surface;

import java.nio.ByteBuffer;

/** Separate from G7/G8 JNI. All operations must run on the same owning worker. */
final class NativePreview {
    static void load() { System.loadLibrary("hdr210_preview"); }

    static native int nativeStart(Surface surface, String assetsDir, long epoch);
    static native int nativeStage(long epoch, long ordinal, long ptsUs, int imageFormat, int imageW,
                                  int imageH, int cropLeft, int cropTop, int cropRight, int cropBottom,
                                  ByteBuffer y, ByteBuffer cb, ByteBuffer cr, int[] stride6);
    static native int nativeCommit(long epoch, long ordinal, long durationUs);
    static native int nativeFinish(long epoch, long ordinal);
    /** Optional v1 readout; older validated rendering libs do not export it. */
    static native long[] nativeMetrics(long epoch);
    /** Independent G10 opt-in; both methods are absent in the baseline library. */
    static native boolean nativeEnableControllerPhases(long epoch);
    static native long[] nativeControllerPhases(long epoch);
    static native int nativeStop(long epoch);

    private NativePreview() {}
}
