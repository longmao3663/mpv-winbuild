package dev.hdr210.hardwarebridge;

import android.app.Activity;
import android.graphics.PixelFormat;
import android.os.Bundle;
import android.util.Log;
import android.view.Gravity;
import android.view.Surface;
import android.view.SurfaceHolder;
import android.view.SurfaceView;
import android.widget.Button;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.TextView;

import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;
import java.util.concurrent.Future;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.atomic.AtomicBoolean;
import java.util.concurrent.atomic.AtomicLong;

public final class OwnerActivity extends Activity implements SurfaceHolder.Callback {
    private static final AtomicLong EPOCH = new AtomicLong();
    private static final String CODEC = "c2.qti.hevc.decoder";
    private final ExecutorService owner = Executors.newSingleThreadExecutor();
    private SurfaceView display;
    private Button start;
    private TextView result;
    private boolean started, ready, unrecovered;
    private Future<?> live;
    private AtomicBoolean cancelled;

    @Override public void onCreate(Bundle state) {
        super.onCreate(state);
        LinearLayout panel = new LinearLayout(this);
        panel.setOrientation(LinearLayout.VERTICAL);
        panel.setPadding(16, 24, 16, 16);
        TextView intro = new TextView(this);
        intro.setText("G6 本机验证 · 只用已获授权的本地合成样片和素材。\n不联网、不改设置。验收范围是 3 帧，不是 HDR 出光或 4K 性能。");
        panel.addView(intro);

        FrameLayout frame = new FrameLayout(this);
        display = new SurfaceView(this);
        SurfaceHolder holder = display.getHolder();
        holder.setFormat(PixelFormat.RGBA_8888);
        holder.setFixedSize(Witness.OUT_W, Witness.OUT_H);
        holder.addCallback(this);
        int w = Math.min(Witness.OUT_W * 2, Math.max(1, getResources().getDisplayMetrics().widthPixels - 48));
        frame.addView(display, new FrameLayout.LayoutParams(w, w / 3, Gravity.CENTER));
        panel.addView(frame, new LinearLayout.LayoutParams(-1, 0, 1));

        result = new TextView(this);
        result.setText("未运行。按「开始厂商硬解验证」后才会读取内置素材。");
        panel.addView(result);
        start = new Button(this);
        start.setText("开始厂商硬解验证");
        start.setOnClickListener(v -> runExplicitly());
        start.setEnabled(false);
        panel.addView(start);
        Button stop = new Button(this);
        stop.setText("中止");
        stop.setOnClickListener(v -> cancel());
        panel.addView(stop);
        setContentView(panel);
    }

    @Override protected void onStart() {
        super.onStart();
        started = true;
        updateStart();
    }

    @Override protected void onStop() {
        started = false;
        cancel();
        updateStart();
        super.onStop();
    }

    private void cancel() {
        if (cancelled != null) cancelled.set(true);
    }

    private void updateStart() {
        if (start != null) start.setEnabled(started && ready && live == null && !unrecovered);
    }

    private void runExplicitly() {
        if (!started || !ready || live != null || unrecovered) return;
        Surface surface = display.getHolder().getSurface();
        if (!surface.isValid()) return;
        long epoch = EPOCH.incrementAndGet();
        AtomicBoolean token = new AtomicBoolean(false);
        cancelled = token;
        result.setText("校验本机素材并执行厂商硬解…");
        start.setEnabled(false);
        live = owner.submit(() -> {
            String status;
            try (BundleAssets bundle = BundleAssets.open(getApplicationContext(), token)) {
                // No intent-supplied mode or codec; synthetic/raw mode is never requested.
                status = new Runner(bundle.directory, surface, epoch, token, false, false, CODEC).run();
            } catch (Exception e) {
                status = e instanceof Failure ? e.getMessage().split(" ", 2)[0] : "OWNER_ASSET_OR_CLEANUP_FAILED";
            }
            String finalStatus = status;
            runOnUiThread(() -> {
                live = null;
                if (!unrecovered) {
                    result.setText(finalStatus + "\n指定解码器：" + CODEC +
                        "\n只有 VENDOR_CODEC_SURFACE_PASS 表示本次 3 帧 P010、EOS 与 SDR 校验通过。");
                }
                updateStart();
            });
        });
    }

    @Override public void surfaceCreated(SurfaceHolder h) {}

    @Override public void surfaceChanged(SurfaceHolder h, int format, int width, int height) {
        ready = width == Witness.OUT_W && height == Witness.OUT_H;
        updateStart();
    }

    @Override public void surfaceDestroyed(SurfaceHolder h) {
        ready = false;
        cancel();
        Future<?> job = live;
        if (job != null) try {
            job.get(3800, TimeUnit.MILLISECONDS);
        } catch (InterruptedException e) {
            Thread.currentThread().interrupt();
            rejectAfterLostSurface();
        } catch (Exception e) {
            rejectAfterLostSurface();
        }
        updateStart();
    }

    private void rejectAfterLostSurface() {
        unrecovered = true;
        result.setText("SURFACE_JOIN_FAILED：本轮不能判定通过。请退出，不要在本进程内重试。");
        Log.e(ProbeActivity.TAG, "OWNER_SURFACE_JOIN_FAILED");
    }

    @Override protected void onDestroy() {
        owner.shutdown();
        super.onDestroy();
    }
}
