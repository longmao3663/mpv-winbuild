package dev.hdr210.hardwarebridge;

import android.view.Surface;
import java.nio.ByteBuffer;

final class NativeBridge {
    static { System.loadLibrary("hdr210_g6"); }

    static native int nativeStart(Surface surface, int origin, String assetsDir, long epoch, boolean forceUnorm);
    static native int nativeStage(long epoch, int ordinal, long ptsUs, int imageFormat, int imageW, int imageH,
                                  int cropLeft, int cropTop, int cropRight, int cropBottom,
                                  ByteBuffer y, ByteBuffer cb, ByteBuffer cr, int[] stride6, byte[] expectedSha256);
    static native int nativeCommit(long epoch, int ordinal, boolean exactDecoderEos);
    static native int nativeStop(long epoch);

    private NativeBridge() {}
}
