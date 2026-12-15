package dev.hdr210.hardwarebridge;

import android.app.Activity;
import android.graphics.Color;
import android.graphics.PixelFormat;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.util.Log;
import android.view.Gravity;
import android.view.SurfaceHolder;
import android.view.SurfaceView;
import android.view.WindowManager;
import android.widget.FrameLayout;
import android.widget.TextView;

import java.io.File;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;
import java.util.concurrent.Future;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.atomic.AtomicBoolean;

public final class ProbeActivity extends Activity {
    static final String TAG = "HDR210G6Java";
    private final ExecutorService owner = Executors.newSingleThreadExecutor();
    private final Handler main = new Handler(Looper.getMainLooper());
    private FrameLayout root;
    private TextView text;
    private long epoch;
    private boolean synthetic, forceUnorm, resultSent, quitting;
    private String preferred;
    private Session live;

    private static final class Session {
        final long epoch;
        final AtomicBoolean cancel = new AtomicBoolean();
        final SurfaceView view;
        Future<String> done;
        boolean expectedRemoval;
        Session(long epoch, SurfaceView view) { this.epoch = epoch; this.view = view; }
    }

    @Override public void onCreate(Bundle state) {
        super.onCreate(state);
        String mode = getIntent().getStringExtra("mode");
        synthetic = "synthetic".equals(mode);
        preferred = getIntent().getStringExtra("codec");
        forceUnorm = getIntent().getBooleanExtra("force_unorm", false);

        root = new FrameLayout(this);
        root.setBackgroundColor(Color.BLACK);
        text = new TextView(this);
        text.setTextColor(Color.WHITE);
        text.setGravity(Gravity.CENTER);
        text.setText("Private G6 laboratory probe");
        root.addView(text, new FrameLayout.LayoutParams(-1, -2, Gravity.BOTTOM));
        setContentView(root);
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        if (!synthetic && !"vendor".equals(mode)) {
            result("EXPLICIT_MODE_REQUIRED");
            return;
        }
        startSurface();
    }

    private void startSurface() {
        if (quitting || resultSent) return;
        SurfaceView view = new SurfaceView(this);
        Session session = new Session(++epoch, view);
        live = session;
        SurfaceHolder holder = view.getHolder();
        holder.setFormat(PixelFormat.RGBA_8888);
        holder.setFixedSize(Witness.OUT_W, Witness.OUT_H);
        holder.addCallback(new SurfaceHolder.Callback() {
            @Override public void surfaceCreated(SurfaceHolder h) {
                Log.i(TAG, "G6_SURFACE_CREATED epoch=" + session.epoch);
            }

            @Override public void surfaceChanged(SurfaceHolder h, int fmt, int width, int height) {
                if (live != session || quitting || session.done != null) return;
                if (width != Witness.OUT_W || height != Witness.OUT_H) {
                    result("SURFACE_GEOMETRY");
                    return;
                }
                Runner run = new Runner(new File(getFilesDir(), "assets"), h.getSurface(),
                    session.epoch, session.cancel, synthetic, forceUnorm, preferred);
                session.done = owner.submit(() -> {
                    String status = run.run();
                    main.post(() -> remove(session));
                    return status;
                });
            }

            @Override public void surfaceDestroyed(SurfaceHolder h) { join(session); }
        });
        root.addView(view, new FrameLayout.LayoutParams(Witness.OUT_W * 2, Witness.OUT_H * 2, Gravity.CENTER));
    }

    private void remove(Session session) {
        if (session != live || quitting || resultSent) return;
        session.expectedRemoval = true;
        root.removeView(session.view);
    }

    private void join(Session session) {
        if (!session.expectedRemoval) session.cancel.set(true);
        String status;
        try {
            status = session.done == null ? "SURFACE_NO_RUN" : session.done.get(9, TimeUnit.SECONDS);
        } catch (InterruptedException e) {
            Thread.currentThread().interrupt();
            result("SURFACE_JOIN_INTERRUPTED");
            return;
        } catch (Exception e) {
            result("SURFACE_JOIN_FAILED");
            return;
        }
        Log.i(TAG, "G6_SURFACE_JOINED epoch=" + session.epoch + " expected=" +
            session.expectedRemoval + " status=" + status);
        if (session != live) return;
        live = null;
        if (quitting || resultSent) return;
        if (!session.expectedRemoval) {
            result("UNEXPECTED_SURFACE_LOSS");
            return;
        }
        if (synthetic && session.epoch == 1 && "SYNTHETIC_JNI_PASS".equals(status)) {
            main.postDelayed(this::startSurface, 160);
            return;
        }
        result(status);
    }

    private void result(String status) {
        if (resultSent) return;
        resultSent = true;
        text.setText(status + " · Private G6");
        Log.i(TAG, "G6_RESULT mode=" + (synthetic ? "synthetic" : "vendor") +
            " status=" + status + " epochs=" + epoch);
    }

    @Override protected void onStop() {
        quitting = true;
        if (live != null) live.cancel.set(true);
        super.onStop();
    }

    @Override protected void onDestroy() {
        owner.shutdown();
        super.onDestroy();
    }
}
