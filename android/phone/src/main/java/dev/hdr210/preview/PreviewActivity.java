package dev.hdr210.preview;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.ActivityNotFoundException;
import android.content.Intent;
import android.content.res.ColorStateList;
import android.graphics.Color;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.graphics.drawable.RippleDrawable;
import android.hardware.display.DisplayManager;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.view.Gravity;
import android.view.SurfaceHolder;
import android.view.SurfaceView;
import android.view.View;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

import java.io.IOException;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;
import java.util.Locale;

import static dev.hdr210.preview.PreviewPolicy.*;
import dev.hdr210.preview.PreviewOutput.Mode;

/** Private launch from the regular player's lab. No privileged files, permissions, or app-to-app URI exposure. */
public final class PreviewActivity extends Activity implements SurfaceHolder.Callback, DisplayManager.DisplayListener {
    public static final int PICK_IN_SYSTEM_PLAYER = RESULT_FIRST_USER;
    private static final int PICK = 1, EXPORT = 2;
    private static final int BG = 0xff090f17, TILE = 0xff172639, FG = 0xffeff7ff;
    private static final int MINT = 0xff77e5cf, MUTED = 0xffadbed0;

    private Uri choice;
    private SurfaceView video;
    private FrameLayout picture;
    private DisplayManager displays;
    private Mode mode=Mode.SDR;
    private NativeHdrPreview.DisplayEpoch displayEpoch;
    private long surfaceGeneration;
    private TextView sdrMode, pqMode, outputStatus;
    private TextView status, clockLine, open, play, cancel, pause, normal, reportButton;
    private PreviewSession run;
    private PreviewReport report;
    private boolean active, fixedSurface;
    private String unavailable, pendingReport;
    private int liveSubmitted;
    private long livePts;
    private final Handler main = new Handler(Looper.getMainLooper());
    private final Runnable ticker = new Runnable() {
        @Override public void run() {
            if (PreviewActivity.this.run != null && active) {
                timeline();
                main.postDelayed(this, 850);
            }
        }
    };

    @Override protected void onCreate(Bundle saved) {
        super.onCreate(saved);
        if (saved != null) {
            Uri last = Uri.parse(saved.getString("choice", ""));
            if (PreviewSource.accepts(last)) choice = last;
        }
        mode = Mode.restore(saved == null ? null : saved.getString("output_mode"));
        displays = getSystemService(DisplayManager.class);
        unavailable = PreviewBundle.unavailable(this,mode);
        setContentView(page());
        controls();
        pendingReport = saved == null ? null : saved.getString("pending_report");
        status(unavailable != null ? readinessReason()
                : choice == null ? "先选择本机 HDR10 文件，再开始预览。"
                : "已选片源。预览只从头开始，不会续跑上次会话。");
    }

    private View page() {
        ScrollView scroll = new ScrollView(this);
        scroll.setFillViewport(true);
        scroll.setBackgroundColor(BG);
        LinearLayout body = new LinearLayout(this);
        body.setOrientation(LinearLayout.VERTICAL);
        body.setPadding(dp(18), dp(12), dp(18), dp(18));
        scroll.addView(body);
        add(body, chip("返回播放器", false, this::finish), 0);
        add(body, text("HDR210 · 实验预览", 26, FG, true), 14);
        add(body, text("选择输出", 15, MINT, true), 8);
        sdrMode=chip("HDR210 → SDR", false, () -> selectMode(Mode.SDR));
        pqMode=chip("HDR210 → HDR PQ", false, () -> selectMode(Mode.PQ));
        add(body,sdrMode,7);
        add(body,pqMode,7);
        outputStatus=text("",14,MUTED,false);
        add(body,outputStatus,8);
        add(body, text("1920×1080 · HEVC Main10 · 23.976/24p · HDR10 PQ\n"
                + "只处理开头约 12 秒。静音、不跳转、不保证实时。",
                14, MUTED, false), 9);

        picture = new FrameLayout(this);
        picture.setBackgroundColor(Color.BLACK);
        LinearLayout.LayoutParams image = new LinearLayout.LayoutParams(-1, dp(180));
        image.topMargin = dp(14);
        body.addView(picture,image);
        picture.addOnLayoutChangeListener((v,l,t,r,b,ol,ot,or,ob)->fitSurface(r-l,b-t));
        picture.setVisibility(View.GONE);
        status = text("", 15, FG, true);
        status.setAccessibilityLiveRegion(View.ACCESSIBILITY_LIVE_REGION_POLITE);
        add(body, status, 14);
        clockLine = text("", 13, MUTED, false);
        add(body, clockLine, 7);
        open = chip("选择本机 HDR10 文件", false, this::pick);
        add(body, open, 12);
        play = chip("从头开始预览", true, this::begin);
        add(body, play, 7);
        pause = chip("暂停预览", true, this::togglePause);
        add(body, pause, 7);
        cancel = chip("停止预览", false, this::cancel);
        add(body, cancel, 7);
        reportButton = chip("查看并保存测试报告", false, this::showReport);
        add(body, reportButton, 7);
        add(body, text("其他输出方式", 15, MINT, true), 15);
        normal = chip("系统播放 · SDR / HDR 由系统决定", false, this::systemPlay);
        add(body, normal, 7);
        add(body, text("沿用系统显示，不经 HDR210；是否进入 HDR 由片源、解码器与屏幕决定。",
                12, MUTED, false), 5);
        add(body, text("HDR 模式不支持时会停止，不会自动以 SDR 代替。实际 HDR 显示要以真机验证为准。",
                13, MUTED, false), 10);
        return scroll;
    }

    private int dp(int x) { return Math.round(x * getResources().getDisplayMetrics().density); }

    private TextView text(String value, int size, int color, boolean bold) {
        TextView t = new TextView(this);
        t.setText(value);
        t.setTextSize(size);
        t.setTextColor(color);
        if (bold) t.setTypeface(Typeface.DEFAULT, Typeface.BOLD);
        return t;
    }

    private TextView chip(String value, boolean primary, Runnable pressed) {
        TextView result = text(value, 15, primary ? BG : FG, true);
        result.setGravity(Gravity.CENTER);
        result.setMinHeight(dp(48));
        result.setPadding(dp(12), dp(6), dp(12), dp(6));
        GradientDrawable shape = new GradientDrawable();
        shape.setColor(primary ? MINT : TILE);
        shape.setCornerRadius(dp(15));
        result.setBackground(new RippleDrawable(ColorStateList.valueOf(0x446baac8), shape, null));
        result.setFocusable(true);
        result.setOnClickListener(v -> pressed.run());
        result.setAccessibilityDelegate(new View.AccessibilityDelegate() {
            @Override public void onInitializeAccessibilityNodeInfo(View host,
                    android.view.accessibility.AccessibilityNodeInfo info) {
                super.onInitializeAccessibilityNodeInfo(host, info);
                info.setClassName("android.widget.Button");
            }
        });
        return result;
    }

    private void add(LinearLayout body, View child, int gap) {
        LinearLayout.LayoutParams p = new LinearLayout.LayoutParams(-1, -2);
        p.topMargin = dp(gap);
        body.addView(child, p);
    }

    private String readinessReason() {
        if (mode.isPq() && "NO_BUNDLE".equals(unavailable))
            return "当前安装包没有本地 PQ 输出引擎。未改走 SDR，可手动选 SDR 或系统播放。";
        return reason(unavailable);
    }

    private void selectMode(Mode next) {
        if (!active || run != null || mode == next) return;
        mode=next;
        unavailable=PreviewBundle.unavailable(this,mode);
        report=null;
        mountNewSurface();
        status(unavailable != null ? readinessReason() : choice == null
                ? "先选择本机 HDR10 文件，再开始预览。" : "已选片源，请从头开始当前模式的预览。");
        controls();
    }

    private void fitSurface(int width,int height) {
        if (video == null || width <= 0 || height <= 0) return;
        FrameLayout.LayoutParams size=(FrameLayout.LayoutParams)video.getLayoutParams();
        int w=Math.min(width,height*16/9), h=Math.min(height,width*9/16);
        if (size.width != w || size.height != h) {
            size.width=w;
            size.height=h;
            video.setLayoutParams(size);
        }
    }

    private void mountNewSurface() {
        // Never reuse the old mode's Surface, even when Android recycles the view hierarchy.
        fixedSurface=false;
        displayEpoch=null;
        if (video != null) {
            SurfaceView old=video;
            video=null;
            old.getHolder().removeCallback(this);
            old.setKeepScreenOn(false);
            picture.removeView(old);
        }
        surfaceGeneration++;
        boolean ready=unavailable == null;
        picture.setVisibility(ready ? View.VISIBLE : View.GONE);
        if (!ready) return;
        video=new SurfaceView(this);
        video.setImportantForAccessibility(View.IMPORTANT_FOR_ACCESSIBILITY_NO);
        if (mode.isPq()) NativeHdrPreview.configureNewView(video);
        else video.getHolder().setFixedSize(VIEW_W,VIEW_H);
        video.getHolder().addCallback(this);
        picture.addView(video,new FrameLayout.LayoutParams(-1,-1,Gravity.CENTER));
        fitSurface(picture.getWidth(),picture.getHeight());
    }

    @Override protected void onStart() {
        super.onStart();
        active = true;
        if (displays != null) displays.registerDisplayListener(this,main);
        if (run == null) mountNewSurface();
        controls();
    }

    @Override protected void onSaveInstanceState(Bundle out) {
        if (choice != null) out.putString("choice", choice.toString());
        out.putString("pending_report", pendingReport);
        out.putString("output_mode",mode.name());
        super.onSaveInstanceState(out);
    }

    @Override protected void onStop() {
        active = false;
        if (displays != null) displays.unregisterDisplayListener(this);
        main.removeCallbacks(ticker);
        if (run != null) run.cancel();
        else if (video != null) video.setKeepScreenOn(false);
        super.onStop();
    }

    @Override protected void onDestroy() {
        main.removeCallbacksAndMessages(null);
        super.onDestroy();
    }

    private boolean current(SurfaceHolder h) { return video != null && video.getHolder() == h; }

    @Override public void surfaceCreated(SurfaceHolder h) {
        if (!current(h)) return;
        surfaceGeneration++;
        fixedSurface=false;
        displayEpoch=null;
        if (run != null && active) run.invalidateOutput(mode.isPq() ? "HDR_DISPLAY_CHANGED" : "SURFACE_LOST");
    }

    @Override public void surfaceChanged(SurfaceHolder h, int format, int w, int height) {
        if (!current(h)) return;
        fixedSurface = w == VIEW_W && height == VIEW_H && h.getSurface().isValid();
        if (run != null && active) {
            if (mode.isPq() || !fixedSurface) run.invalidateOutput(mode.isPq() ? "HDR_DISPLAY_CHANGED" : "SURFACE_LOST");
        } else if (mode.isPq() && fixedSurface) displayEpoch=NativeHdrPreview.DisplayEpoch.capture(video,surfaceGeneration);
        controls();
    }

    @Override public void surfaceDestroyed(SurfaceHolder h) {
        if (!current(h)) return;
        surfaceGeneration++;
        fixedSurface=false;
        displayEpoch=null;
        if (run != null) {
            if (active) run.invalidateOutput(mode.isPq() ? "HDR_DISPLAY_CHANGED" : "SURFACE_LOST");
            else run.cancel();
        }
        controls();
    }

    @Override public void onDisplayAdded(int id) { displayChanged(); }
    @Override public void onDisplayChanged(int id) { displayChanged(); }
    @Override public void onDisplayRemoved(int id) { displayChanged(); }

    private void displayChanged() {
        if (!active || !mode.isPq() || video == null || !fixedSurface) return;
        if (run != null) {
            if (!displayReady()) run.invalidateOutput("HDR_DISPLAY_CHANGED");
        } else displayEpoch=NativeHdrPreview.DisplayEpoch.capture(video,surfaceGeneration);
        controls();
    }

    private boolean displayReady() {
        return !mode.isPq() || (video != null && displayEpoch != null && displayEpoch.isCurrent(video,surfaceGeneration));
    }

    @SuppressWarnings("deprecation")
    private void pick() {
        if (!active || unavailable != null || run != null) return;
        Intent intent = new Intent(Intent.ACTION_OPEN_DOCUMENT).setType("video/*")
                .addCategory(Intent.CATEGORY_OPENABLE).addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION);
        try { startActivityForResult(intent, PICK); }
        catch (ActivityNotFoundException | SecurityException e) { status("系统文件选择器不可用。"); }
    }

    @Override protected void onActivityResult(int request, int result, Intent intent) {
        super.onActivityResult(request, result, intent);
        if (request == EXPORT) {
            String json = pendingReport;
            pendingReport = null;
            if (result == RESULT_OK && json != null && intent != null && PreviewSource.accepts(intent.getData())) {
                saveReport(intent.getData(),json);
            }
            return;
        }
        if (request != PICK || result != RESULT_OK || run != null) return;
        if (intent == null || !PreviewSource.accepts(intent.getData())) { status(reason("FILE_ACCESS")); return; }
        choice = intent.getData();
        report = null;
        status("已选片源。点「从头开始预览」检查 HDR10 并启动。");
        controls();
    }

    private void begin() {
        if (Build.VERSION.SDK_INT < 33 || unavailable != null || run != null
                || choice == null || !active || !fixedSurface) return;
        if (!displayReady()) { status(reason("HDR_DISPLAY_UNAVAILABLE")); return; }
        try {
            liveSubmitted = 0;
            livePts = 0;
            PreviewOutput.Lease output=new PreviewOutput.Lease(mode,surfaceGeneration);
            run = PreviewSession.start(this, choice, video.getHolder().getSurface(), output, new PreviewSession.Listener() {
                @Override public void progress(int submitted, long elapsedUs) {
                    if (isFinishing() || isDestroyed() || !active || run == null) return;
                    liveSubmitted = submitted;
                    livePts = elapsedUs;
                    timeline();
                }

                @Override public void pauseChanged() {
                    if (isFinishing() || isDestroyed() || !active || run == null) return;
                    timeline();
                }

                @Override public void ended(PreviewSession.Result result) {
                    run = null;
                    if (isFinishing() || isDestroyed()) return;
                    main.removeCallbacks(ticker);
                    if (video != null) video.setKeepScreenOn(false);
                    report = new PreviewReport(result);
                    // No old swapchain tags, cached pixels or display epoch in a later PQ run.
                    if (active && (result.mode.isPq() || !fixedSurface)) mountNewSurface();
                    String detail = result.end == PreviewSession.End.FAILED
                            ? "\n" + reason(result.code) + "\n" + result.code : "";
                    status(report.summary() + detail);
                    controls();
                }
            });
            report = null;
            video.setKeepScreenOn(true);
            main.post(ticker);
            timeline();
        } catch (Failure fail) { status(reason(fail.code)); }
    }

    private void timeline() {
        if (run == null) return;
        PauseGate.State phase = run.pauseState();
        switch (phase) {
            case PAUSING: status("正在暂停…完成当前帧后停下。"); break;
            case PAUSED: status("已暂停 · 保留运动历史与进度"); break;
            case RESUMING: status("正在继续…"); break;
            case STOPPING: status("正在停止并释放本次预览…"); break;
            default: status(liveSubmitted == 0 ? "正在检查片源、硬件解码和 Vulkan…"
                    : mode.isPq() ? "HDR210 → HDR PQ · 已提交到 10 位 PQ 窗口（未测面板 HDR）"
                    : "HDR210 → SDR 预览中 · 非实时 / 静音");
        }
        if (video != null) video.setKeepScreenOn(phase != PauseGate.State.PAUSED);
        clockLine.setText(String.format(Locale.ROOT, "已提交 %d 帧 · 片源 %.2f 秒\n真实用时 %.1f 秒 · 活动 %.1f 秒",
                liveSubmitted, livePts/1e6, run.wallNs()/1e9, run.activeNs()/1e9));
        controls();
    }

    private void togglePause() {
        if (run != null) {
            run.togglePause();
            timeline();
        }
    }

    private void cancel() {
        if (run != null) {
            run.cancel();
            timeline();
        }
    }

    private void systemPlay() {
        if (run != null) return;
        if (choice == null) setResult(PICK_IN_SYSTEM_PLAYER);
        else setResult(RESULT_OK, new Intent().setData(choice).addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION));
        finish();
    }

    private void showReport() {
        if (run != null || report == null) return;
        ScrollView scroll = new ScrollView(this);
        TextView body = text(report.detail(), 14, FG, false);
        body.setPadding(dp(16),dp(8),dp(16),dp(12));
        scroll.addView(body);
        String json = report.json();
        new AlertDialog.Builder(this).setTitle("HDR210 预览测试报告").setView(scroll)
                .setNegativeButton("关闭",null)
                .setPositiveButton("保存 JSON", (d,i)->export(json)).show();
    }

    @SuppressWarnings("deprecation")
    private void export(String json) {
        pendingReport = json;
        Intent intent = new Intent(Intent.ACTION_CREATE_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE)
                .setType("application/json").putExtra(Intent.EXTRA_TITLE, "hdr210-preview-timing.json");
        try { startActivityForResult(intent,EXPORT); }
        catch (ActivityNotFoundException | SecurityException e) {
            pendingReport = null;
            status("系统文件选择器不可用。");
        }
    }

    private void saveReport(Uri destination, String json) {
        android.content.ContentResolver resolver = getContentResolver();
        new Thread(() -> {
            boolean ok = false;
            try (OutputStream stream = resolver.openOutputStream(destination,"wt")) {
                if (stream == null) throw new IOException("no output");
                stream.write(json.getBytes(StandardCharsets.UTF_8));
                stream.flush();
                ok = true;
            } catch (IOException | RuntimeException ignored) { ok = false; }
            final boolean success = ok;
            main.post(() -> {
                if (!isFinishing() && !isDestroyed()) {
                    android.widget.Toast.makeText(this, success ? "报告已保存" : "无法保存报告，请换位置",
                            android.widget.Toast.LENGTH_SHORT).show();
                }
            });
        }, "hdr210-report").start();
    }

    private void status(String value) {
        if (!value.contentEquals(status.getText())) status.setText(value);
    }
    private void controls() {
        if (status == null) return;
        boolean ready = unavailable == null;
        open.setVisibility(ready && run == null ? View.VISIBLE : View.GONE);
        play.setVisibility(ready && choice != null && run == null ? View.VISIBLE : View.GONE);
        play.setEnabled(active && fixedSurface && displayReady());
        sdrMode.setEnabled(run == null);
        pqMode.setEnabled(run == null);
        sdrMode.setSelected(mode == Mode.SDR);
        pqMode.setSelected(mode == Mode.PQ);
        sdrMode.setAlpha(mode == Mode.SDR ? 1f : .72f);
        pqMode.setAlpha(mode == Mode.PQ ? 1f : .72f);
        outputStatus.setText(mode.isPq()
                ? "当前选择：HDR PQ · 384×216 BT.2020/PQ 预览\n1080p 处理 · 400 nit 试验参考，不等于面板亮度"
                    + (ready && !displayReady() ? "\n尚未确认当前 HDR10 显示模式" : "")
                : "当前选择：SDR · 384×216 SDR 预览 · G8 M4 优化路径");
        play.setAlpha(play.isEnabled() ? 1f : .5f);
        PauseGate.State phase = run == null ? null : run.pauseState();
        cancel.setVisibility(run != null && phase != PauseGate.State.STOPPING ? View.VISIBLE : View.GONE);
        pause.setVisibility(run != null && liveSubmitted > 0 && phase != PauseGate.State.STOPPING
                ? View.VISIBLE : View.GONE);
        pause.setText(phase == PauseGate.State.PAUSING ? "取消暂停请求"
                : phase == PauseGate.State.PAUSED || phase == PauseGate.State.RESUMING ? "继续预览" : "暂停预览");
        pause.setEnabled(phase != PauseGate.State.RESUMING);
        clockLine.setVisibility(run == null ? View.GONE : View.VISIBLE);
        reportButton.setVisibility(run == null && report != null ? View.VISIBLE : View.GONE);
        normal.setText(choice != null ? "用系统播放器打开此文件" : "系统播放 · SDR / HDR 由系统决定");
        normal.setEnabled(run == null);
        normal.setAlpha(normal.isEnabled() ? 1f : .5f);
    }
}
