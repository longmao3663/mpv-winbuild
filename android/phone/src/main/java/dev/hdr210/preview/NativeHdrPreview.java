package dev.hdr210.preview;

import android.graphics.PixelFormat;
import android.os.Build;
import android.view.Display;
import android.view.Surface;
import android.view.SurfaceView;
import java.nio.ByteBuffer;

/**
 * Experimental native endpoint only. The app still owns a dedicated
 * SurfaceView, its callback generation, source validation, worker, pacing,
 * decoder and safe mode switches. This class never uses an SDR video surface.
 */
public final class NativeHdrPreview {
    public static final int OUTPUT_WIDTH = 384, OUTPUT_HEIGHT = 216;
    public static final int UNSUPPORTED = -77;

    private NativeHdrPreview() {}

    private static boolean loaded;
    public static synchronized boolean tryLoad() {
        if (loaded) return true;
        if (Build.VERSION.SDK_INT < 29) return false;
        try {
            System.loadLibrary("hdr210_hdrpreview");
            loaded = true;
            return true;
        } catch (LinkageError e) {
            return false;
        }
    }

    /** Call before attaching the independent view. Never retag an existing window. */
    public static void configureNewView(SurfaceView view) {
        view.getHolder().setFormat(PixelFormat.RGBA_1010102);
        view.getHolder().setFixedSize(OUTPUT_WIDTH, OUTPUT_HEIGHT);
    }

    @SuppressWarnings("deprecation")
    private static boolean hdr10(Display display) {
        if (display == null || !display.isValid()) return false;
        final int[] types = Build.VERSION.SDK_INT >= 34
            ? display.getMode().getSupportedHdrTypes()
            : display.getHdrCapabilities().getSupportedHdrTypes();
        for (int type : types) if (type == Display.HdrCapabilities.HDR_TYPE_HDR10) return true;
        return false;
    }

    /** Snapshot from the attached view. Replace the snapshot on every Surface generation. */
    public static final class DisplayEpoch {
        private final int displayId, modeId;
        private final long generation;
        private final Surface surface;

        private DisplayEpoch(Display display, Surface surface, long callbackGeneration) {
            this.displayId = display.getDisplayId();
            this.modeId = display.getMode().getModeId();
            this.generation = callbackGeneration;
            this.surface = surface;
        }

        public static DisplayEpoch capture(SurfaceView view, long callbackGeneration) {
            final Display display = view.getDisplay();
            final Surface surface = view.getHolder().getSurface();
            if (callbackGeneration <= 0 || !hdr10(display) || surface == null || !surface.isValid()) return null;
            return new DisplayEpoch(display, surface, callbackGeneration);
        }

        /** Invoke on the UI thread. A stale display or Surface invalidates all staged frames. */
        public boolean isCurrent(SurfaceView view, long callbackGeneration) {
            final Display display = view.getDisplay();
            final Surface now = view.getHolder().getSurface();
            return now == surface && now.isValid() && callbackGeneration == generation &&
                hdr10(display) && display.getDisplayId() == displayId &&
                display.getMode().getModeId() == modeId;
        }

        public Surface surface() { return surface; }
    }

    // All JNI calls for an epoch use one worker thread. Turn UI epoch validity
    // into a fail-closed boolean at each start/commit; never use a cached true
    // following DisplayListener/SurfaceHolder invalidation. nativeStop still
    // runs on the owner worker when the UI is paused or a surface is destroyed.
    public static native int nativeStart(Surface surface, String pinnedAssets, long epoch,
                                         boolean displayHdr10);
    public static native int nativeStage(long epoch, long ordinal, long ptsUs, int format,
                                         int width, int height, int left, int top, int right, int bottom,
                                         ByteBuffer y, ByteBuffer cb, ByteBuffer cr, int[] stride6);
    public static native int nativeCommit(long epoch, long ordinal, long durationUs,
                                          boolean displayEpochValid);
    public static native int nativeFinish(long epoch, long ordinal);
    public static native int nativeStop(long epoch);
    public static native long[] nativeOutputDiagnostic(long epoch);
}
