package dev.hdr210.pqprobe;

import android.app.Activity;
import android.graphics.Color;
import android.graphics.Insets;
import android.graphics.PixelFormat;
import android.hardware.display.DisplayManager;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.view.Display;
import android.view.Surface;
import android.view.SurfaceHolder;
import android.view.SurfaceView;
import android.view.WindowInsets;
import android.widget.Button;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;
import java.util.Arrays;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;

/** Purposefully not part of the player. Buttons never launch playback or change display settings. */
public final class ProbeActivity extends Activity implements DisplayManager.DisplayListener {
    private static native long createProbe();
    private static native String showProbe(long handle, Surface target, boolean hdr10, boolean metadata);
    private static native void freeProbe(long handle);

    private final Handler ui = new Handler(Looper.getMainLooper());
    private final ExecutorService gpu = Executors.newSingleThreadExecutor();
    private DisplayManager displays;
    private FrameLayout stage;
    private TextView report;
    private Button plain, metadata, stop;
    private Session active;

    private TextView text(String value, float size) {
        TextView t = new TextView(this);
        t.setText(value);
        t.setTextColor(0xffc2ccd5);
        t.setTextSize(size);
        return t;
    }

    private Button button(LinearLayout row, String label, Runnable action) {
        Button b = new Button(this);
        b.setText(label);
        b.setTextSize(13);
        b.setOnClickListener(v -> action.run());
        row.addView(b, new LinearLayout.LayoutParams(0, -2, 1));
        return b;
    }

    @SuppressWarnings("deprecation") // API 29 lacks the typed insets API
    private static Insets systemBars(WindowInsets insets) {
        if (Build.VERSION.SDK_INT >= 30) {
            return insets.getInsets(WindowInsets.Type.systemBars() | WindowInsets.Type.displayCutout());
        }
        return insets.getSystemWindowInsets();
    }

    @Override public void onCreate(Bundle state) {
        super.onCreate(state);
        displays = getSystemService(DisplayManager.class);
        LinearLayout layout = new LinearLayout(this);
        layout.setOrientation(LinearLayout.VERTICAL);
        layout.setBackgroundColor(Color.BLACK);
        int pad = Math.round(8 * getResources().getDisplayMetrics().density);
        layout.setOnApplyWindowInsetsListener((v, insets) -> {
            Insets bars = systemBars(insets);
            v.setPadding(pad + bars.left, pad + bars.top, pad + bars.right, pad + bars.bottom);
            return insets;
        });
        layout.addView(text("PQ · 独立输出测试  |  8 秒后关闭亮块", 17));
        layout.addView(text("目标 nit：0 / 0.1 / 1　·　10 / 100 / 203　·　400 / 600 / 1000\n下方通道顺序：红、绿、蓝。提交成功不代表面板亮度或 HDR210。", 12));
        LinearLayout buttons = new LinearLayout(this);
        plain = button(buttons, "仅 PQ", () -> begin(false));
        metadata = button(buttons, "PQ + 元数据", () -> begin(true));
        stop = button(buttons, "停止", () -> finishSession("已停止"));
        stop.setEnabled(false);
        layout.addView(buttons);
        stage = new FrameLayout(this);
        layout.addView(stage, new LinearLayout.LayoutParams(-1, 0, 3));
        ScrollView log = new ScrollView(this);
        report = text("点击上方按钮开始。会显示小面积亮块；未取得 PQ 能力时不显示图样。\n本地诊断，无视频、无网络。", 13);
        report.setTextIsSelectable(true);
        log.addView(report);
        layout.addView(log, new LinearLayout.LayoutParams(-1, 0, 2));
        setContentView(layout);
        try {
            System.loadLibrary("pqprobe");
        } catch (LinkageError e) {
            report.setText("STOP NATIVE_LIBRARY_UNAVAILABLE");
            plain.setEnabled(false);
            metadata.setEnabled(false);
        }
    }

    private static final class Screen {
        final int id, mode;
        final boolean hdr;
        final String text;
        @SuppressWarnings("deprecation") // before API 34 only the display-wide query is public
        Screen(Display d) {
            Display.Mode m = d.getMode();
            id = d.getDisplayId();
            mode = m.getModeId();
            int[] types = Build.VERSION.SDK_INT >= 34 ? m.getSupportedHdrTypes()
                : d.getHdrCapabilities().getSupportedHdrTypes();
            boolean supports = false;
            for (int type : types) if (type == Display.HdrCapabilities.HDR_TYPE_HDR10) supports = true;
            hdr = supports;
            text = "API " + Build.VERSION.SDK_INT + " · " + m.getPhysicalWidth() + "×" +
                m.getPhysicalHeight() + " · " + (Build.VERSION.SDK_INT >= 34 ? "mode" : "display") +
                " HDR=" + Arrays.toString(types) + " · HDR10=" + hdr;
        }
        boolean matches(Display d) {
            if (d == null || !d.isValid()) return false;
            Screen now = new Screen(d);
            return id == now.id && mode == now.mode && hdr == now.hdr;
        }
    }

    private void begin(boolean wantMetadata) {
        Display d = stage.getDisplay();
        if (active != null) return;
        if (d == null || !d.isValid()) { report.setText("STOP NO_DISPLAY"); return; }
        plain.setEnabled(false);
        metadata.setEnabled(false);
        stop.setEnabled(true);
        stop.requestFocus();
        active = new Session(new Screen(d), wantMetadata);
        active.attach();
    }

    private void finishSession(String why) {
        Session old = active;
        if (old == null) return;
        active = null;
        ui.removeCallbacks(old.timeout);
        old.release();
        stage.removeView(old.view); // remove the child layer, not just the active swapchain
        plain.setEnabled(true);
        metadata.setEnabled(true);
        stop.setEnabled(false);
        plain.requestFocus();
        if (!why.isEmpty()) report.append("\n" + why);
    }

    private final class Session implements SurfaceHolder.Callback {
        final SurfaceView view = new SurfaceView(ProbeActivity.this);
        final Screen screen;
        final boolean withMetadata;
        final Runnable timeout = () -> {
            if (active == this) finishSession("测试窗口已关闭");
        };
        boolean started, closed;
        long handle;
        Session(Screen screen, boolean metadata) { this.screen = screen; withMetadata = metadata; }

        void attach() {
            report.setText(screen.text + "\n正在枚举窗口格式及色彩空间…");
            SurfaceHolder h = view.getHolder();
            h.setFormat(PixelFormat.RGBA_1010102);
            h.addCallback(this);
            ui.postDelayed(timeout, 8000); // also bounds missing surface callbacks
            stage.addView(view, new FrameLayout.LayoutParams(-1, -1));
        }
        @Override public void surfaceCreated(SurfaceHolder holder) {}
        @Override public void surfaceChanged(SurfaceHolder holder, int format, int w, int h) {
            if (active != this) return;
            if (started || !screen.matches(view.getDisplay()) || w <= 0 || h <= 0) {
                ui.post(() -> { if (active == this) finishSession("STOP SURFACE_OR_MODE_CHANGED"); });
                return;
            }
            started = true;
            Surface target = holder.getSurface();
            gpu.execute(() -> render(target));
        }
        private synchronized void render(Surface target) {
            if (closed) return;
            handle = createProbe();
            String result = showProbe(handle, target, screen.hdr, withMetadata);
            ui.post(() -> {
                if (active != this) return;
                if (!screen.matches(view.getDisplay())) {
                    finishSession("STOP DISPLAY_CHANGED"); return;
                }
                report.setText(result + "\n" + screen.text);
                if (!result.startsWith("PQ_PRESENT_SUBMITTED")) { finishSession(""); return; }
                ui.removeCallbacks(timeout);
                ui.postDelayed(timeout, 8000);
            });
        }
        synchronized void release() {
            closed = true;
            if (handle != 0) { freeProbe(handle); handle = 0; }
        }
        @Override public void surfaceDestroyed(SurfaceHolder holder) {
            // Wait out in-flight producer access before returning to SurfaceHolder.
            release();
            ui.post(() -> { if (active == this) finishSession("STOP SURFACE_DESTROYED"); });
        }
    }

    @Override public void onDisplayChanged(int id) {
        if (active != null && !active.screen.matches(stage.getDisplay())) finishSession("STOP DISPLAY_CHANGED");
    }
    @Override public void onDisplayRemoved(int id) {
        if (active != null && active.screen.id == id) finishSession("STOP DISPLAY_REMOVED");
    }
    @Override public void onDisplayAdded(int id) {}
    @Override protected void onResume() {
        super.onResume();
        displays.registerDisplayListener(this, ui);
    }
    @Override protected void onPause() {
        displays.unregisterDisplayListener(this);
        finishSession("测试已暂停");
        super.onPause();
    }
    @Override protected void onDestroy() {
        finishSession("");
        gpu.shutdown();
        super.onDestroy();
    }
}
