package dev.hdr210.preview;

import android.app.Activity;
import android.content.ActivityNotFoundException;
import android.content.Intent;
import android.content.res.ColorStateList;
import android.graphics.Color;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.graphics.drawable.RippleDrawable;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.view.Gravity;
import android.view.SurfaceHolder;
import android.view.SurfaceView;
import android.view.View;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

import java.util.Locale;

import static dev.hdr210.preview.PreviewPolicy.*;

/** Private launch from the regular player's lab. No privileged files, permissions, or app-to-app URI exposure. */
public final class PreviewActivity extends Activity implements SurfaceHolder.Callback {
    private static final int PICK = 1;
    private static final int BG = 0xff090f17, TILE = 0xff172639, FG = 0xffeff7ff;
    private static final int MINT = 0xff77e5cf, MUTED = 0xffadbed0;

    private Uri choice;
    private SurfaceView video;
    private TextView status, open, play, cancel, normal;
    private PreviewSession run;
    private boolean active, fixedSurface;
    private String unavailable;

    @Override protected void onCreate(Bundle saved) {
        super.onCreate(saved);
        if (saved != null) {
            Uri last = Uri.parse(saved.getString("choice", ""));
            if (PreviewSource.accepts(last)) choice = last;
        }
        unavailable = PreviewBundle.unavailable(this);
        setContentView(page());
        controls();
        status(unavailable != null ? reason(unavailable)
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
        add(body, text("自选片源 · G8 M4 优化路径", 15, MINT, true), 6);
        add(body, text("1920×1080 · HEVC Main10 · 23.976/24p · HDR10 PQ\n"
                + "只处理开头约 12 秒，输出 384×216 SDR 预览。无声、不跳转、不保证实时，也不代表面板 HDR。",
                14, MUTED, false), 9);

        FrameLayout picture = new FrameLayout(this);
        picture.setBackgroundColor(Color.BLACK);
        LinearLayout.LayoutParams image = new LinearLayout.LayoutParams(-1, dp(180));
        image.topMargin = dp(14);
        body.addView(picture, image);
        if (unavailable == null) {
            video = new SurfaceView(this);
            video.setImportantForAccessibility(View.IMPORTANT_FOR_ACCESSIBILITY_NO);
            video.getHolder().setFixedSize(VIEW_W, VIEW_H);
            video.getHolder().addCallback(this);
            FrameLayout.LayoutParams size = new FrameLayout.LayoutParams(-1, -1, Gravity.CENTER);
            picture.addView(video, size);
            picture.addOnLayoutChangeListener((v, l, t, r, b, ol, ot, or, ob) -> {
                int width = r-l, height = b-t;
                if (width <= 0 || height <= 0) return;
                int w = Math.min(width, height * 16/9);
                int h = Math.min(height, width * 9/16);
                if (size.width != w || size.height != h) {
                    size.width = w;
                    size.height = h;
                    video.setLayoutParams(size);
                }
            });
        }
        status = text("", 15, FG, true);
        status.setAccessibilityLiveRegion(View.ACCESSIBILITY_LIVE_REGION_POLITE);
        add(body, status, 14);
        open = chip("选择本机 HDR10 文件", false, this::pick);
        add(body, open, 12);
        play = chip("从头开始预览", true, this::begin);
        add(body, play, 7);
        cancel = chip("停止预览", false, this::cancel);
        add(body, cancel, 7);
        normal = chip("用系统播放器打开此文件", false, this::systemPlay);
        add(body, normal, 7);
        add(body, text("普通播放器保持独立。外部 G7/G8 固定测试片不会加载这里的文件。", 12, MUTED, false), 14);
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

    @Override protected void onStart() {
        super.onStart();
        active = true;
        controls();
    }

    @Override protected void onSaveInstanceState(Bundle out) {
        if (choice != null) out.putString("choice", choice.toString());
        super.onSaveInstanceState(out);
    }

    @Override protected void onStop() {
        active = false;
        if (run != null) run.cancel();
        super.onStop();
    }

    @Override public void surfaceCreated(SurfaceHolder h) { fixedSurface = false; }
    @Override public void surfaceChanged(SurfaceHolder h, int format, int w, int height) {
        fixedSurface = w == VIEW_W && height == VIEW_H && h.getSurface().isValid();
        if (!fixedSurface && run != null) run.cancel();
        controls();
    }

    @Override public void surfaceDestroyed(SurfaceHolder h) {
        fixedSurface = false;
        if (run != null) run.cancel(); // no cross-thread JNI stop and no UI-thread wait
        controls();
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
        if (request != PICK || result != RESULT_OK || run != null) return;
        if (intent == null || !PreviewSource.accepts(intent.getData())) { status(reason("FILE_ACCESS")); return; }
        choice = intent.getData();
        status("已选片源。点「从头开始预览」检查 HDR10 并启动。");
        controls();
    }

    private void begin() {
        if (Build.VERSION.SDK_INT < 33 || unavailable != null || run != null
                || choice == null || !active || !fixedSurface) return;
        try {
            run = PreviewSession.start(this, choice, video.getHolder().getSurface(), new PreviewSession.Listener() {
                @Override public void progress(int submitted, long elapsedUs) {
                    if (isFinishing() || isDestroyed() || !active) return;
                    status(String.format(Locale.ROOT, "HDR210 运行中 · 已提交 %d 帧 · 片源 %.2f 秒%s",
                            submitted, elapsedUs / 1_000_000.0, "\n非实时 / 静音 SDR 预览"));
                }

                @Override public void ended(PreviewSession.Result result) {
                    run = null;
                    if (isFinishing() || isDestroyed()) return;
                    if (video != null) video.setKeepScreenOn(false);
                    String stats = String.format(Locale.ROOT, "\n提交 %d 帧 · 片源 %.2f 秒",
                            result.submitted, result.ptsUs / 1_000_000.0);
                    switch (result.end) {
                        case EOS: status("预览结束 · 已到解码片尾" + stats); break;
                        case LIMIT: status("预览结束 · 到达约 12 秒上限，非片尾" + stats); break;
                        case CANCELLED: status("预览已停止。可重新从头开始或改走系统播放。" + stats); break;
                        default: status(reason(result.code) + "\n" + result.code + stats);
                    }
                    controls();
                }
            });
            video.setKeepScreenOn(true);
            status("正在检查片源、硬件解码和 Vulkan…");
            controls();
        } catch (Failure fail) { status(reason(fail.code)); }
    }

    private void cancel() {
        if (run != null) {
            run.cancel();
            status("正在停止预览…");
        }
    }

    private void systemPlay() {
        if (run != null || choice == null) return;
        // Return only the explicit selection to the private in-app caller, never to G7/G8.
        setResult(RESULT_OK, new Intent().setData(choice).addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION));
        finish();
    }

    private void status(String value) { status.setText(value); }
    private void controls() {
        if (status == null) return;
        boolean ready = unavailable == null;
        open.setVisibility(ready && run == null ? View.VISIBLE : View.GONE);
        play.setVisibility(ready && choice != null && run == null ? View.VISIBLE : View.GONE);
        play.setEnabled(active && fixedSurface);
        play.setAlpha(play.isEnabled() ? 1f : .5f);
        cancel.setVisibility(run != null ? View.VISIBLE : View.GONE);
        normal.setVisibility(choice != null && run == null ? View.VISIBLE : View.GONE);
    }
}
