package dev.hdr210.stream1080;

import android.app.Activity;
import android.graphics.Color;
import android.graphics.PixelFormat;
import android.os.Bundle;
import android.os.PowerManager;
import android.view.Gravity;
import android.view.Surface;
import android.view.SurfaceHolder;
import android.view.SurfaceView;
import android.view.WindowManager;
import android.widget.Button;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;
import java.util.concurrent.Future;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.atomic.AtomicBoolean;
import java.util.concurrent.atomic.AtomicLong;

public final class BenchmarkActivity extends Activity implements SurfaceHolder.Callback {
    private static final AtomicLong EPOCH = new AtomicLong();
    private final ExecutorService worker = Executors.newSingleThreadExecutor();
    private final AtomicBoolean cancelled = new AtomicBoolean();
    private FrameLayout preview;
    private SurfaceView video;
    private TextView report;
    private Button start, cancel;
    private Future<?> operation;
    private boolean begun, returned, geometryOk, attempted, joinFailed;

    @Override public void onCreate(Bundle saved) {
        super.onCreate(saved);
        LinearLayout panel = new LinearLayout(this);
        panel.setOrientation(LinearLayout.VERTICAL);
        panel.setPadding(dp(12), dp(12), dp(12), dp(12));
        panel.setBackgroundColor(0xff10161b);
        TextView title = new TextView(this);
        title.setText("G7 · 1080p 厂商硬解连续测试");
        title.setTextColor(0xffaff8d7);
        title.setTextSize(19);
        panel.addView(title);

        preview = new FrameLayout(this);
        video = new SurfaceView(this);
        preview.setBackgroundColor(Color.BLACK);
        preview.addView(video, new FrameLayout.LayoutParams(-1, -1, Gravity.CENTER));
        SurfaceHolder holder = video.getHolder();
        holder.setFormat(PixelFormat.RGBA_8888);
        holder.setFixedSize(Metrics.VIEW_W, Metrics.VIEW_H);
        holder.addCallback(this);
        panel.addView(preview, new LinearLayout.LayoutParams(-1, dp(96)));

        report = new TextView(this);
        report.setText("只用固定合成影片；验证真 1080p 输出路径。按开始后运行一次，不自动重试。\n" +
            "通过前三帧校验才开始计时。结束后只需截取这一页。");
        report.setTextSize(14);
        report.setTextColor(Color.WHITE);
        report.setTextIsSelectable(true);
        ScrollView scroll = new ScrollView(this);
        scroll.setFillViewport(true);
        scroll.addView(report);
        panel.addView(scroll, new LinearLayout.LayoutParams(-1, 0, 1f));

        start = new Button(this);
        start.setText("开始一次 1080p24 实测");
        start.setEnabled(false);
        start.setOnClickListener(v -> startOnce());
        panel.addView(start);
        cancel = new Button(this);
        cancel.setText("中止测试");
        cancel.setEnabled(false);
        cancel.setOnClickListener(v -> {
            cancelled.set(true);
            cancel.setEnabled(false);
            report.setText("已取消，等待释放编解码器和显示资源…");
        });
        panel.addView(cancel);
        setContentView(panel);
    }

    private int dp(int n) { return Math.round(n * getResources().getDisplayMetrics().density); }

    private void state() {
        if (start != null) start.setEnabled(begun && geometryOk && !attempted && !joinFailed);
    }

    @Override protected void onStart() {
        super.onStart();
        begun = true;
        state();
    }

    @Override protected void onStop() {
        begun = false;
        if (!returned) cancelled.set(attempted);
        state();
        super.onStop();
    }

    private void startOnce() {
        if (!begun || !geometryOk || attempted || joinFailed) return;
        Surface target = video.getHolder().getSurface();
        if (!target.isValid()) return;
        attempted = true;
        long epoch = EPOCH.incrementAndGet();
        state();
        cancel.setEnabled(true);
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        report.setText("验证授权本地素材，接着试厂商 Main10。\n前三帧校验通过后约有 12 秒连续计时。");
        PowerManager thermal = getSystemService(PowerManager.class);
        operation = worker.submit(() -> {
            String result;
            try (LocalBundle bundle = LocalBundle.open(getApplicationContext(), cancelled)) {
                result = new Run1080(target, bundle.directory, epoch, cancelled, thermal).run();
            } catch (Exception | LinkageError e) {
                result = "G7 未通过\n" +
                    (e instanceof GateFailure ? e.getMessage() : "OWNER_INPUT_OR_CLEANUP_FAILED") +
                    "\n无帧率结论，不自动重试。";
            }
            String page = result;
            runOnUiThread(() -> finishPage(page));
        });
    }

    private void finishPage(String result) {
        returned = true;
        cancel.setVisibility(android.view.View.GONE);
        start.setVisibility(android.view.View.GONE);
        getWindow().clearFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        // The native session already stopped; make the one result page easy to capture.
        preview.setVisibility(android.view.View.GONE);
        if (!joinFailed) report.setText(result);
    }

    @Override public void surfaceCreated(SurfaceHolder holder) {}

    @Override public void surfaceChanged(SurfaceHolder holder, int format, int width, int height) {
        geometryOk = width == Metrics.VIEW_W && height == Metrics.VIEW_H;
        state();
    }

    @Override public void surfaceDestroyed(SurfaceHolder holder) {
        geometryOk = false;
        if (!returned) cancelled.set(attempted);
        if (operation != null) {
            try {
                operation.get(3800, TimeUnit.MILLISECONDS);
            } catch (InterruptedException e) {
                Thread.currentThread().interrupt();
                failJoin();
            } catch (Exception e) {
                failJoin();
            }
        }
        state();
    }

    private void failJoin() {
        joinFailed = true;
        report.setText("G7 未通过 · SURFACE_JOIN_FAILED\n显示清理未确认；本轮不报性能。");
    }

    @Override protected void onDestroy() {
        worker.shutdown();
        super.onDestroy();
    }
}
