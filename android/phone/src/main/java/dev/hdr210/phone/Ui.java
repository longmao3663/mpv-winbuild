package dev.hdr210.phone;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.Context;
import android.content.res.ColorStateList;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.LinearGradient;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.Shader;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.graphics.drawable.RippleDrawable;
import android.text.TextUtils;
import android.view.Gravity;
import android.view.View;
import android.view.Window;
import android.widget.FrameLayout;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

/** Shared mobile chrome. The video surface itself has no texture or color effects. */
final class Ui {
    static final int BG = 0xff090f17, PANEL = 0xff141f2e, PANEL2 = 0xff1e3040;
    static final int WHITE = 0xfff4f8fe, MUTED = 0xffafbed0, MINT = 0xff77e5cf, INK = 0xff0a2b32;
    static final int MATCH = -1, WRAP = -2;
    private final Activity context;
    Ui(Activity context) { this.context = context; }

    int dp(int px) { return Math.round(px * context.getResources().getDisplayMetrics().density); }

    LinearLayout column() {
        LinearLayout result = new LinearLayout(context);
        result.setOrientation(LinearLayout.VERTICAL);
        return result;
    }

    LinearLayout row() {
        LinearLayout result = new LinearLayout(context);
        result.setGravity(Gravity.CENTER_VERTICAL);
        return result;
    }

    LinearLayout.LayoutParams grow() { return new LinearLayout.LayoutParams(0, WRAP, 1f); }

    LinearLayout.LayoutParams block(int gap) {
        LinearLayout.LayoutParams p = new LinearLayout.LayoutParams(MATCH, WRAP);
        p.topMargin = dp(gap);
        return p;
    }

    void pad(View v, int x, int y) { v.setPadding(dp(x), dp(y), dp(x), dp(y)); }

    TextView text(String value, int size, int color, boolean bold) {
        TextView t = new TextView(context);
        t.setText(value);
        t.setTextSize(size);
        t.setTextColor(color);
        t.setTypeface(Typeface.create("sans-serif", bold ? Typeface.BOLD : Typeface.NORMAL));
        t.setLineSpacing(dp(1), 1f);
        return t;
    }

    TextView line(String value, int size, int color, boolean bold) {
        TextView t = text(value, size, color, bold);
        t.setMaxLines(1);
        t.setHorizontallyScrolling(false);
        t.setEllipsize(TextUtils.TruncateAt.END);
        return t;
    }

    GradientDrawable shape(int color, int radius) {
        GradientDrawable result = new GradientDrawable();
        result.setCornerRadius(dp(radius));
        result.setColor(color);
        return result;
    }

    void clickable(View v, int bg, int radius, Runnable action) {
        v.setBackground(new RippleDrawable(ColorStateList.valueOf(0x3a9fe7ff), shape(bg, radius),
                shape(Color.WHITE, radius)));
        v.setFocusable(true);
        v.setMinimumHeight(dp(48));
        v.setOnClickListener(unused -> action.run());
    }

    TextView button(String title, int color, int bg, Runnable action) {
        TextView t = line(title, 14, color, true);
        t.setAccessibilityDelegate(new View.AccessibilityDelegate() {
            @Override public void onInitializeAccessibilityNodeInfo(View host,
                    android.view.accessibility.AccessibilityNodeInfo info) {
                super.onInitializeAccessibilityNodeInfo(host, info);
                info.setClassName("android.widget.Button");
            }
        });
        pad(t, 12, 4);
        t.setGravity(Gravity.CENTER);
        clickable(t, bg, 18, action);
        return t;
    }

    LinearLayout tile(String title, String detail, Runnable action) {
        LinearLayout row = row(), copy = column();
        pad(row, 16, 14);
        copy.addView(line(title, 16, WHITE, true));
        if (detail != null) copy.addView(text(detail, 13, MUTED, false), block(4));
        row.addView(copy, grow());
        TextView chevron = text("›", 26, MINT, false);
        chevron.setImportantForAccessibility(View.IMPORTANT_FOR_ACCESSIBILITY_NO);
        chevron.setPadding(dp(10), 0, 0, 0);
        row.addView(chevron);
        clickable(row, PANEL, 18, action);
        return row;
    }

    ScrollView home(Library library, Runnable open, Runnable lab,
                    java.util.function.Consumer<Library.Entry> resume,
                    java.util.function.Consumer<Library.Entry> forget, Runnable clear) {
        ScrollView scroll = new ScrollView(context);
        scroll.setBackgroundColor(BG);
        scroll.setFillViewport(true);
        LinearLayout page = column();
        pad(page, 20, 24);
        scroll.addView(page);
        LinearLayout masthead = row();
        ImageView logo = new ImageView(context);
        logo.setImageResource(R.drawable.ic_cinema);
        logo.setImportantForAccessibility(View.IMPORTANT_FOR_ACCESSIBILITY_NO);
        masthead.addView(logo, dp(42), dp(42));
        TextView brand = text("  映潮", 22, WHITE, true);
        brand.setLetterSpacing(0.08f);
        masthead.addView(brand, grow());
        masthead.addView(button("播放实验室", MINT, PANEL, lab));
        page.addView(masthead);
        FrameLayout hero = new FrameLayout(context);
        clickable(hero, INK, 24, open);
        hero.setClipToOutline(true);
        hero.addView(new Tide(context), new FrameLayout.LayoutParams(MATCH, MATCH));
        LinearLayout copy = column();
        pad(copy, 22, 26);
        TextView eyebrow = text("本 地 影 院    /    LOCAL", 12, MINT, true);
        copy.addView(eyebrow);
        copy.addView(text("打开影片", 30, WHITE, true), block(12));
        copy.addView(text("从系统文件中选择视频", 14, 0xffd3e6ec, false), block(4));
        TextView choose = text("选择文件   ›", 15, INK, true);
        choose.setGravity(Gravity.CENTER);
        pad(choose, 17, 10);
        choose.setBackground(shape(MINT, 24));
        LinearLayout.LayoutParams p = new LinearLayout.LayoutParams(WRAP, WRAP);
        p.topMargin = dp(24);
        copy.addView(choose, p);
        hero.addView(copy, new FrameLayout.LayoutParams(MATCH, WRAP));
        hero.setContentDescription("打开影片，选择文件");
        page.addView(hero, block(24));

        LinearLayout heading = row();
        heading.addView(text("最近观看", 18, WHITE, true), grow());
        if (!library.recent().isEmpty()) heading.addView(button("清空", MUTED, 0, clear));
        else heading.setMinimumHeight(dp(48));
        page.addView(heading, block(18));
        for (Library.Entry entry : library.recent()) {
            String subtitle = entry.position > 0 ? "继续  " + PlaybackPolicy.time(entry.position)
                    + (entry.duration > 0 ? "   /   " + PlaybackPolicy.time(entry.duration) : "")
                    : "从头播放";
            LinearLayout tile = tile(entry.title, subtitle, () -> resume.accept(entry));
            tile.setOnLongClickListener(v -> { forget.accept(entry); return true; });
            page.addView(tile, block(8));
        }
        if (library.recent().isEmpty()) {
            TextView empty = text("还没有观看记录。\n打开影片后，可在这里接着看。", 15, MUTED, false);
            empty.setBackground(shape(PANEL, 18));
            empty.setGravity(Gravity.CENTER);
            pad(empty, 16, 30);
            page.addView(empty, block(8));
        }
        page.addView(text(library.recent().isEmpty() ? "仅访问你选择的文件，记录保存在本机。"
                : "长按移除记录，不会删除原文件。", 12, MUTED, false), block(16));
        return scroll;
    }

    /** Scrollable bottom sheet with an accessible, explicit close button. */
    final class Sheet {
        private final LinearLayout items = column();
        private final AlertDialog dialog;

        Sheet(String title) {
            ScrollView scroll = new ScrollView(context);
            scroll.addView(items);
            items.setPadding(dp(18), dp(12), dp(18), dp(24));
            dialog = new AlertDialog.Builder(context).setView(scroll).create();
            LinearLayout top = row();
            top.addView(text(title, 20, WHITE, true), grow());
            top.addView(button("关闭", MINT, 0, dialog::dismiss));
            items.addView(top);
        }

        void note(String text) { items.addView(text(text, 14, MUTED, false), block(10)); }

        void option(String title, String detail, Runnable action) {
            items.addView(tile(title, detail, () -> {
                dialog.dismiss();
                action.run();
            }), block(8));
        }

        void show() {
            dialog.show();
            Window w = dialog.getWindow();
            if (w != null) {
                w.setGravity(Gravity.BOTTOM);
                w.setBackgroundDrawable(shape(BG, 20));
                w.setLayout(Math.min(context.getResources().getDisplayMetrics().widthPixels, dp(580)), WRAP);
            }
        }
    }

    /** Original static layered wave artwork, clipped by the hero. */
    private static final class Tide extends View {
        private final Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final Path[] waves = {new Path(), new Path(), new Path()};
        private final int[] colors = {0x337ed6e2, 0x6650c5cc, 0x88316693};
        private Shader gradient;
        private final Path outline = new Path();
        Tide(Context context) { super(context); }
        @Override protected void onMeasure(int w, int h) {
            // Match the measured copy height, never the ScrollView's unconstrained viewport.
            setMeasuredDimension(MeasureSpec.getSize(w), MeasureSpec.getMode(h) == MeasureSpec.EXACTLY
                    ? MeasureSpec.getSize(h) : 0);
        }
        @Override protected void onSizeChanged(int w, int h, int oldW, int oldH) {
            float radius = 24 * getResources().getDisplayMetrics().density;
            outline.reset();
            outline.addRoundRect(0, 0, w, h, radius, radius, Path.Direction.CW);
            gradient = new LinearGradient(0, 0, w, h, 0xff142b3d, 0xff134752, Shader.TileMode.CLAMP);
            for (int i = 0; i < waves.length; i++) {
                Path wave = waves[i];
                wave.reset();
                float y = h * (0.48f + i * 0.13f);
                wave.moveTo(w * 0.12f, h);
                wave.cubicTo(w * 0.6f, h * 0.95f, w * 0.62f, y - h * 0.3f, w, y);
                wave.lineTo(w, h);
                wave.close();
            }
        }
        @Override protected void onDraw(Canvas canvas) {
            int w = getWidth(), h = getHeight();
            canvas.clipPath(outline);
            paint.setShader(gradient);
            canvas.drawPaint(paint);
            paint.setShader(null);
            paint.setColor(0x316ce8cc);
            canvas.drawCircle(w * 0.83f, h * 0.37f, Math.min(w, h) * 0.18f, paint);
            for (int i = 0; i < waves.length; i++) {
                paint.setColor(colors[i]);
                canvas.drawPath(waves[i], paint);
            }
        }
    }
}
