package dev.hdr210.linkedsurface;

import android.app.Activity;
import android.graphics.Bitmap;
import android.graphics.Color;
import android.graphics.ColorSpace;
import android.graphics.PixelFormat;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.util.Log;
import android.view.Gravity;
import android.view.PixelCopy;
import android.view.Surface;
import android.view.SurfaceHolder;
import android.view.SurfaceView;
import android.view.WindowManager;
import android.widget.FrameLayout;

import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;
import java.util.concurrent.TimeUnit;

/** Debug-only visual verification of native HGP3 playback to a real Android Surface. */
public final class ProbeActivity extends Activity {
    private static final String TAG = "HDR210LinkedSurface";
    private static final int W = 384, H = 128;
    private static final long IDLE_MS = 900;
    private static final int OK = 0, STALE = -3, BAD_ORDINAL = -4;

    static { System.loadLibrary("hdr210_linked"); }
    static native int nativeStart(Surface surface, String assetsDir, String hgpPath,
                                   long epoch, boolean forceUnorm);
    static native int nativeStartEncoded(Surface surface, String assetsDir, String mp4,
                                          int mode, long epoch, boolean forceUnorm);
    static native int nativeStep(long epoch, int ordinal);
    static native int nativeStop(long epoch);

    private final ExecutorService gpu = Executors.newSingleThreadExecutor();
    private final Handler main = new Handler(Looper.getMainLooper());
    private FrameLayout root;
    private SurfaceView view;
    private long epoch;
    private int joinedDestroys;
    private int encodedMode, frameCount;
    private boolean forceUnorm, surfaceStarted, expectedDestroy, finished;
    /** Accessed only by the GPU executor: actual JNI session ownership. */
    private long active;

    @Override public void onCreate(Bundle saved) {
        super.onCreate(saved);
        forceUnorm = getIntent().getBooleanExtra("force_unorm", false);
        encodedMode = getIntent().getIntExtra("encoded_mode", 0);
        if (encodedMode < 0 || encodedMode > 2) { fail("unsupported encoded mode"); return; }
        frameCount = encodedMode == 2 ? 6 : 3;
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        root = new FrameLayout(this);
        root.setBackgroundColor(Color.BLACK);
        setContentView(root);
        createSurface();
    }

    private void createSurface() {
        if (finished) return;
        long current = ++epoch;
        surfaceStarted = false;
        expectedDestroy = false;
        SurfaceView next = new SurfaceView(this);
        view = next;
        SurfaceHolder holder = next.getHolder();
        holder.setFormat(PixelFormat.RGBA_8888);
        holder.setFixedSize(W, H);
        holder.addCallback(new SurfaceHolder.Callback() {
            @Override public void surfaceCreated(SurfaceHolder h) {
                Log.i(TAG, "SURFACE_CREATED epoch=" + current);
            }

            @Override public void surfaceChanged(SurfaceHolder h, int format, int w, int hgt) {
                if (current != epoch || surfaceStarted || finished) return;
                if (w != W || hgt != H) {
                    fail("expected fixed buffer " + W + "x" + H + ", got " + w + "x" + hgt);
                    return;
                }
                surfaceStarted = true;
                Surface surface = h.getSurface();
                gpu.execute(() -> start(surface, current));
            }

            @Override public void surfaceDestroyed(SurfaceHolder h) {
                // Join so no native render can retain the Surface past this callback.
                int rc;
                try {
                    rc = gpu.submit(() -> stop(current)).get(15, TimeUnit.SECONDS);
                } catch (InterruptedException error) {
                    Thread.currentThread().interrupt();
                    fail("native stop join interrupted");
                    return;
                } catch (Exception error) {
                    fail("native stop join failed " + error);
                    return;
                }
                ++joinedDestroys;
                Log.i(TAG, "SURFACE_DESTROYED_JOINED epoch=" + current + " rc=" + rc);
                if (rc != OK || !expectedDestroy) {
                    fail("unexpected Surface loss or stop rc=" + rc);
                    return;
                }
                if (!finished && current == 1) {
                    main.postDelayed(ProbeActivity.this::createSurface, 220);
                } else if (!finished && current == 2) {
                    if (joinedDestroys != 2) fail("expected two joined destroys");
                    else finishProbe("PASS " + (2*frameCount+1) +
                            " sRGB PixelCopy captures; idle held frame; 2 epochs; stale and ordinal guards");
                }
            }
        });
        FrameLayout.LayoutParams layout = new FrameLayout.LayoutParams(W * 2, H * 2, Gravity.CENTER);
        root.addView(next, layout);
    }

    private void start(Surface surface, long current) {
        if (active != 0) { postFail("already active epoch=" + active); return; }
        File files = getFilesDir();
        String assets = new File(files, "assets").getAbsolutePath();
        // G3's raw test route stays unchanged. The encoded test opens only the MP4.
        int rc = encodedMode == 0
                ? nativeStart(surface, assets, new File(files, "source.hgp").getAbsolutePath(), current, forceUnorm)
                : nativeStartEncoded(surface, assets, new File(files, "source.mp4").getAbsolutePath(),
                                     encodedMode, current, forceUnorm);
        Log.i(TAG, "NATIVE_START epoch=" + current + " force_unorm=" + forceUnorm + " rc=" + rc);
        if (encodedMode != 0) Log.i(TAG, "INPUT_MODE epoch=" + current + " encoded_mode=" + encodedMode + " frames=" + frameCount);
        if (rc != OK) { postFail("native start rc=" + rc); return; }
        active = current;
        int bad = nativeStep(current, 0);
        Log.i(TAG, "ORDINAL_REJECT epoch=" + current + " ordinal=0 rc=" + bad);
        if (bad != BAD_ORDINAL) { postFail("ordinal guard expected -4, got " + bad); return; }
        int outOfOrder = nativeStep(current, 2);
        Log.i(TAG, "ORDINAL_REJECT epoch=" + current + " ordinal=2-before-1 rc=" + outOfOrder);
        if (outOfOrder != BAD_ORDINAL) { postFail("ordering guard expected -4, got " + outOfOrder); return; }
        if (current == 2) {
            int stale = nativeStep(1, 1);
            Log.i(TAG, "STALE_REJECT old_epoch=1 active_epoch=2 ordinal=1 rc=" + stale);
            if (stale != STALE) { postFail("stale epoch expected -3, got " + stale); return; }
        }
        step(surface, current, 1);
    }

    private int stop(long current) {
        if (active == 0) return OK;
        if (active != current) return STALE;
        int rc = nativeStop(current);
        active = 0;
        return rc;
    }

    private void step(Surface surface, long current, int ordinal) {
        if (active != current) { postFail("step on unexpected epoch"); return; }
        int rc = nativeStep(current, ordinal);
        Log.i(TAG, "NATIVE_STEP epoch=" + current + " ordinal=" + ordinal + " rc=" + rc);
        if (rc != OK) { postFail("native step rc=" + rc); return; }
        main.postDelayed(() -> copy(surface, current, ordinal, false, 0), 275);
    }

    private void copy(Surface surface, long current, int ordinal, boolean paused, int retry) {
        if (finished || current != epoch || expectedDestroy) return;
        String label = "e" + current + (paused ? "-held" : "-f" + ordinal);
        Bitmap b = Bitmap.createBitmap(W, H, Bitmap.Config.ARGB_8888, true,
                ColorSpace.get(ColorSpace.Named.SRGB));
        try {
            PixelCopy.request(surface, b, status -> {
                if (finished || current != epoch || expectedDestroy) {
                    b.recycle();
                    return;
                }
                if ((status == PixelCopy.ERROR_SOURCE_NO_DATA || status == PixelCopy.ERROR_TIMEOUT) && retry < 3) {
                    b.recycle();
                    main.postDelayed(() -> copy(surface, current, ordinal, paused, retry+1), 170);
                    return;
                }
                if (status != PixelCopy.SUCCESS || b.getColorSpace() == null || !b.getColorSpace().isSrgb()) {
                    b.recycle();
                    fail("PixelCopy rc=" + status + " stage=" + label);
                    return;
                }
                try {
                    writeCapture(b, label);
                } catch (IOException error) {
                    fail("capture save failed " + error);
                    return;
                } finally {
                    b.recycle();
                }
                Log.i(TAG, "PIXELCOPY_OK stage=" + label + " colorspace=sRGB");
                if (current == 1 && ordinal == 1 && !paused) {
                    // No step while held. Surface and native history remain live.
                    Log.i(TAG, "HOLD_SAME_SURFACE_WITHOUT_STEP interval_ms=" + IDLE_MS);
                    main.postDelayed(() -> copy(surface, current, ordinal, true, 0), IDLE_MS);
                } else if (ordinal < frameCount) {
                    gpu.execute(() -> step(surface, current, ordinal + 1));
                } else {
                    expectedDestroy = true;
                    root.removeView(view);
                }
            }, main);
        } catch (IllegalArgumentException error) {
            b.recycle();
            fail("PixelCopy request failed " + error);
        }
    }

    private void writeCapture(Bitmap result, String label) throws IOException {
        try (FileOutputStream stream = new FileOutputStream(new File(getFilesDir(), label + ".png"))) {
            if (!result.compress(Bitmap.CompressFormat.PNG, 100, stream)) throw new IOException("PNG write");
        }
        int[] argb = new int[W * H];
        byte[] raw = new byte[W * H * 4];
        result.getPixels(argb, 0, W, 0, 0, W, H);
        for (int i = 0; i < argb.length; ++i) {
            raw[i*4]=(byte)(argb[i]>>>16); raw[i*4+1]=(byte)(argb[i]>>>8);
            raw[i*4+2]=(byte)argb[i]; raw[i*4+3]=(byte)(argb[i]>>>24);
        }
        try (FileOutputStream f = new FileOutputStream(new File(getFilesDir(), label + ".rgba8"))) {
            f.write(raw);
        }
    }

    private void postFail(String detail) { main.post(() -> fail(detail)); }
    private void fail(String detail) { finishProbe("FAIL " + detail); }
    private void finishProbe(String message) {
        if (finished) return;
        finished = true;
        try (FileOutputStream f = new FileOutputStream(new File(getFilesDir(), "result.txt"))) {
            f.write((message + "\n").getBytes(StandardCharsets.UTF_8));
        } catch (IOException error) {
            Log.e(TAG, "result write failed", error);
        }
        Log.i(TAG, message);
    }
}
