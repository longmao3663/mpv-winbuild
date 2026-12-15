package dev.hdr210.surface;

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

import java.io.BufferedInputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;

/** Debug-only device probe. The Surface is drawn only by the Vulkan presenter. */
public final class ProbeActivity extends Activity {
    private static final String TAG = "HDR210Surface";
    private static final int W = 128, H = 128, BYTES = W * H * 8;
    private static final String[] STAGES =
            {"swatch", "wrong-tag", "bright", "dark", "bright-recreated"};
    private static final String[] INPUTS =
            {"swatch.rgba16", "swatch.rgba16", "bright.rgba16", "dark.rgba16", "bright.rgba16"};

    static { System.loadLibrary("hdr210surface"); }
    private static native long nativeCreate(Surface surface, boolean forceUnorm);
    private static native boolean nativeDraw(long session, byte[] pixels, boolean badColorTag);
    private static native void nativeDestroy(long session);

    private final ExecutorService gpu = Executors.newSingleThreadExecutor();
    private final Handler main = new Handler(Looper.getMainLooper());
    private FrameLayout root;
    private SurfaceView view;
    private int stage, generation, destroyed;
    private boolean surfaceStarted, finished, forceUnorm;
    /** Accessed only by the single worker. */
    private long nativeSession;

    @Override public void onCreate(Bundle saved) {
        super.onCreate(saved);
        forceUnorm = getIntent().getBooleanExtra("force_unorm", false);
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        root = new FrameLayout(this);
        root.setBackgroundColor(Color.BLACK);
        setContentView(root);
        createView();
    }

    private void createView() {
        SurfaceView next = new SurfaceView(this);
        view = next;
        int gen = ++generation;
        surfaceStarted = false;
        SurfaceHolder holder = next.getHolder();
        holder.setFormat(PixelFormat.RGBA_8888);
        holder.setFixedSize(W, H);
        holder.addCallback(new SurfaceHolder.Callback() {
            @Override public void surfaceCreated(SurfaceHolder h) {
                Log.i(TAG, "SURFACE_CREATED generation=" + gen);
            }
            @Override public void surfaceChanged(SurfaceHolder h, int format, int width, int height) {
                if (gen != generation || surfaceStarted || finished) return;
                if (width != W || height != H) {
                    fail("unexpected buffer extent " + width + "x" + height);
                    return;
                }
                surfaceStarted = true;
                Surface surface = h.getSurface();
                gpu.execute(() -> {
                    if (nativeSession != 0) {
                        main.post(() -> fail("old Vulkan session still live"));
                        return;
                    }
                    nativeSession = nativeCreate(surface, forceUnorm);
                    final boolean ready = nativeSession != 0;
                    main.post(() -> {
                        if (!ready) fail("native create failed");
                        else if (gen == generation && !finished) drawStage(gen, surface);
                    });
                });
            }
            @Override public void surfaceDestroyed(SurfaceHolder h) {
                ++destroyed;
                Log.i(TAG, "SURFACE_DESTROYED generation=" + gen);
                gpu.execute(ProbeActivity.this::closeSession);
            }
        });
        FrameLayout.LayoutParams layout = new FrameLayout.LayoutParams(W * 2, H * 2, Gravity.CENTER);
        root.addView(next, layout);
    }

    private void closeSession() {
        if (nativeSession != 0) {
            nativeDestroy(nativeSession);
            nativeSession = 0;
        }
    }

    private byte[] input(String name) throws IOException {
        byte[] data = new byte[BYTES];
        try (BufferedInputStream in = new BufferedInputStream(new FileInputStream(new File(getFilesDir(), name)))) {
            int offset = 0;
            while (offset < BYTES) {
                int n = in.read(data, offset, BYTES - offset);
                if (n < 1) throw new IOException("truncated fixture");
                offset += n;
            }
            if (in.read() != -1) throw new IOException("extra fixture data");
        }
        return data;
    }

    private void drawStage(int gen, Surface surface) {
        if (finished || gen != generation) return;
        int current = stage;
        gpu.execute(() -> {
            try {
                byte[] pixels = input(INPUTS[current]);
                if (nativeSession == 0 || !nativeDraw(nativeSession, pixels, current == 1)) {
                    main.post(() -> fail("native draw failed " + STAGES[current]));
                    return;
                }
                main.postDelayed(() -> copyStage(gen, surface, current, 0), 130);
            } catch (RuntimeException | IOException error) {
                main.post(() -> fail("render exception " + error));
            }
        });
    }

    private void copyStage(int gen, Surface surface, int current, int attempt) {
        if (finished || gen != generation || stage != current) return;
        Bitmap result = Bitmap.createBitmap(W, H, Bitmap.Config.ARGB_8888, true,
                ColorSpace.get(ColorSpace.Named.SRGB));
        Log.i(TAG, "PIXELCOPY_REQUEST stage=" + STAGES[current] + " generation=" + gen);
        try {
            PixelCopy.request(surface, result, status -> {
                if (finished || gen != generation || stage != current) {
                    result.recycle();
                    return;
                }
                if ((status == PixelCopy.ERROR_SOURCE_NO_DATA || status == PixelCopy.ERROR_TIMEOUT) && attempt < 3) {
                    result.recycle();
                    main.postDelayed(() -> copyStage(gen, surface, current, attempt + 1), 170);
                    return;
                }
                if (status != PixelCopy.SUCCESS || result.getColorSpace() == null || !result.getColorSpace().isSrgb()) {
                    result.recycle();
                    fail("PixelCopy status=" + status + " for " + STAGES[current]);
                    return;
                }
                try {
                    // Keep both an inspectable sRGB PNG and explicit copy-back ARGB values.
                    try (FileOutputStream stream = new FileOutputStream(new File(getFilesDir(), STAGES[current] + ".png"))) {
                        if (!result.compress(Bitmap.CompressFormat.PNG, 100, stream)) throw new IOException("PNG write");
                    }
                    int[] argb = new int[W * H];
                    result.getPixels(argb, 0, W, 0, 0, W, H);
                    byte[] raw = new byte[W * H * 4];
                    for (int i = 0; i < argb.length; i++) {
                        raw[4*i] = (byte)(argb[i] >>> 16);
                        raw[4*i+1] = (byte)(argb[i] >>> 8);
                        raw[4*i+2] = (byte)argb[i];
                        raw[4*i+3] = (byte)(argb[i] >>> 24);
                    }
                    try (FileOutputStream stream = new FileOutputStream(new File(getFilesDir(), STAGES[current] + ".rgba8"))) {
                        stream.write(raw);
                    }
                    Log.i(TAG, "PIXELCOPY_OK stage=" + STAGES[current] + " generation=" + gen + " colorspace=sRGB");
                } catch (IOException error) {
                    fail("capture save failed " + error);
                    return;
                } finally {
                    result.recycle();
                }
                ++stage;
                if (stage == STAGES.length) {
                    if (generation != 2 || destroyed != 1) fail("expected one destroy/recreate, generations="+generation+" destroyed="+destroyed);
                    else finishProbe("PASS 5 sRGB PixelCopy captures; generations=2; recreations=1");
                } else if (stage == 4) {
                    root.removeView(view);
                    main.postDelayed(this::createView, 300);
                } else {
                    drawStage(gen, surface);
                }
            }, main);
        } catch (IllegalArgumentException error) {
            result.recycle();
            fail("PixelCopy request failed " + error);
        }
    }

    private void fail(String reason) {
        finishProbe("FAIL " + reason);
    }

    private void finishProbe(String message) {
        if (finished) return;
        finished = true;
        try (FileOutputStream status = new FileOutputStream(new File(getFilesDir(), "result.txt"))) {
            status.write((message + "\n").getBytes(StandardCharsets.UTF_8));
        } catch (IOException error) {
            Log.e(TAG, "result file failed", error);
        }
        Log.i(TAG, message);
    }
}
