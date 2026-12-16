package dev.hdr210.phone;

import android.graphics.Color;
import android.graphics.drawable.GradientDrawable;
import android.os.Handler;
import android.os.Looper;
import android.view.GestureDetector;
import android.view.Gravity;
import android.view.MotionEvent;
import android.view.SurfaceView;
import android.view.View;
import android.view.accessibility.AccessibilityManager;
import android.widget.FrameLayout;
import android.graphics.Canvas;
import android.graphics.RectF;
import android.graphics.Paint;
import java.util.Collections;
import java.util.List;
import android.widget.LinearLayout;
import android.widget.SeekBar;
import android.widget.TextView;

import androidx.media3.common.text.Cue;
import androidx.media3.common.text.CueGroup;

import static dev.hdr210.phone.PlaybackPolicy.*;
import static dev.hdr210.phone.Ui.*;

final class PlayerUi {
    interface Actions {
        void home();
        void toggle();
        void skip(int millis);
        void seek(long position);
        void audio();
        void subtitle();
        void speed();
        void landscape();
        void more();
    }

    final FrameLayout root;
    final SurfaceView surface;
    private final Ui ui;
    private final Handler handler = new Handler(Looper.getMainLooper());
    private final Runnable hide = () -> controls(false);
    private final LinearLayout top, middle, bottom;
    private final TextView title, status, play, progressText, durationText, rate, fullscreen, captions, notice;
    private final BitmapSubs captionImage;
    private final SeekBar progress;
    private final AccessibilityManager accessibility;
    private float aspect;
    private long duration = -1;
    private boolean playing, dragging, crop;
    private final Actions actions;

    PlayerUi(android.app.Activity host, Ui ui, Actions actions) {
        this.ui = ui;
        this.actions = actions;
        accessibility = host.getSystemService(AccessibilityManager.class);
        root = new FrameLayout(host);
        root.setBackgroundColor(Color.BLACK);
        surface = new SurfaceView(host);
        root.addView(surface, frame(MATCH, MATCH, Gravity.CENTER));
        root.addOnLayoutChangeListener((v,l,t,r,b,ol,ot,or,ob) -> fit());

        captionImage = new BitmapSubs(host);
        root.addView(captionImage, frame(MATCH, MATCH, Gravity.CENTER));
        captions = ui.text("", 18, WHITE, true);
        captions.setGravity(Gravity.CENTER);
        captions.setShadowLayer(5, 1, 2, Color.BLACK);
        ui.pad(captions, 12, 2);
        root.addView(captions, frame(MATCH, WRAP, Gravity.BOTTOM));

        View touch = new TouchOverlay(host);
        touch.setContentDescription("单击显隐控件，双击左右快退或快进十秒");
        touch.setOnClickListener(v -> controls(!visible()));
        root.addView(touch, frame(MATCH, MATCH, Gravity.CENTER));

        top = ui.row();
        ui.pad(top, 8, 6);
        top.setBackground(new GradientDrawable(GradientDrawable.Orientation.TOP_BOTTOM,
                new int[]{0xea03070b, 0x5303070b}));
        top.addView(ui.button("返回", WHITE, 0, actions::home));
        LinearLayout headings = ui.column();
        title = ui.line("", 15, WHITE, true);
        status = ui.line("正在打开…", 12, MUTED, false);
        headings.addView(title);
        headings.addView(status);
        top.addView(headings, ui.grow());
        top.addView(ui.button("更多", WHITE, 0, actions::more));
        root.addView(top, frame(MATCH, WRAP, Gravity.TOP));

        middle = ui.row();
        middle.setGravity(Gravity.CENTER);
        TextView back = ui.button("−10 秒", WHITE, 0xa52b3646, () -> actions.skip(-10_000));
        back.setContentDescription("快退十秒");
        middle.addView(back);
        play = ui.button("暂停", INK, MINT, actions::toggle);
        play.setTextSize(17);
        LinearLayout.LayoutParams primary = new LinearLayout.LayoutParams(ui.dp(80), ui.dp(60));
        primary.setMargins(ui.dp(12), 0, ui.dp(12), 0);
        middle.addView(play, primary);
        TextView forward = ui.button("+10 秒", WHITE, 0xa52b3646, () -> actions.skip(10_000));
        forward.setContentDescription("快进十秒");
        middle.addView(forward);
        root.addView(middle, frame(MATCH, WRAP, Gravity.CENTER));

        bottom = ui.column();
        ui.pad(bottom, 12, 6);
        bottom.setBackground(new GradientDrawable(GradientDrawable.Orientation.BOTTOM_TOP,
                new int[]{0xf003070b, 0x8603070b}));
        LinearLayout timeline = ui.row();
        progressText = ui.line("00:00", 12, WHITE, false);
        durationText = ui.line("--:--", 12, WHITE, false);
        progress = new SeekBar(host);
        progress.setMax(TICKS);
        progress.setContentDescription("播放进度");
        progress.setMinimumHeight(ui.dp(48));
        progress.setEnabled(false);
        progress.setOnSeekBarChangeListener(new SeekBar.OnSeekBarChangeListener() {
            @Override public void onStartTrackingTouch(SeekBar v) {
                dragging = true;
                handler.removeCallbacks(hide);
            }
            @Override public void onProgressChanged(SeekBar v, int ticks, boolean user) {
                if (!user) return;
                progressText.setText(time(millis(ticks, duration)));
                if (!dragging) actions.seek(millis(ticks, duration));
            }
            @Override public void onStopTrackingTouch(SeekBar v) {
                dragging = false;
                actions.seek(millis(v.getProgress(), duration));
                controls(true);
            }
        });
        timeline.addView(progressText);
        timeline.addView(progress, ui.grow());
        timeline.addView(durationText);
        bottom.addView(timeline);
        LinearLayout tools = ui.row();
        rate = ui.button("1×", WHITE, 0, actions::speed);
        fullscreen = ui.button("横屏", MINT, 0, actions::landscape);
        for (TextView control : new TextView[]{
                ui.button("音轨", WHITE, 0, actions::audio),
                ui.button("字幕", WHITE, 0, actions::subtitle), rate, fullscreen}) {
            ui.pad(control, 2, 2);
            tools.addView(control, ui.grow());
        }
        bottom.addView(tools);
        root.addView(bottom, frame(MATCH, WRAP, Gravity.BOTTOM));

        notice = ui.text("", 15, WHITE, true);
        ui.pad(notice, 18, 12);
        notice.setBackground(ui.shape(0xe4203040, 16));
        notice.setGravity(Gravity.CENTER);
        root.addView(notice, frame(WRAP, WRAP, Gravity.CENTER));
        notice.setVisibility(View.GONE);
        controls(true);
    }

    private static final class BitmapSubs extends View {
        private List<Cue> cues = Collections.emptyList();
        private final RectF box = new RectF();
        private final Paint filter = new Paint(Paint.FILTER_BITMAP_FLAG);
        BitmapSubs(android.content.Context context) { super(context); }
        void setCues(List<Cue> value) { cues = value; invalidate(); }
        @Override protected void onDraw(Canvas c) {
            for (int i = 0; i < cues.size(); i++) {
                Cue cue = cues.get(i);
                if (cue.bitmap == null || cue.bitmap.isRecycled()) continue;
                float width = cue.size == Cue.DIMEN_UNSET
                        ? Math.min(getWidth(), cue.bitmap.getWidth()) : getWidth() * cue.size;
                float height = cue.bitmapHeight == Cue.DIMEN_UNSET
                        ? width * cue.bitmap.getHeight() / cue.bitmap.getWidth() : getHeight() * cue.bitmapHeight;
                float x = cue.position == Cue.DIMEN_UNSET ? (getWidth() - width)/2f
                        : getWidth() * cue.position - offset(width, cue.positionAnchor);
                float y = cue.line == Cue.DIMEN_UNSET || cue.lineType != Cue.LINE_TYPE_FRACTION
                        ? .94f * getHeight() - height : getHeight() * cue.line - offset(height, cue.lineAnchor);
                box.set(x, y, x + width, y + height);
                c.drawBitmap(cue.bitmap, null, box, filter);
            }
        }
        private static float offset(float extent, int anchor) {
            return anchor == Cue.ANCHOR_TYPE_END ? extent
                    : anchor == Cue.ANCHOR_TYPE_MIDDLE ? extent * .5f : 0f;
        }
    }

    private final class TouchOverlay extends View {
        private final GestureDetector gestures;
        TouchOverlay(android.content.Context host) {
            super(host);
            gestures = new GestureDetector(host, new GestureDetector.SimpleOnGestureListener() {
                @Override public boolean onDown(MotionEvent e) { return true; }
                @Override public boolean onSingleTapConfirmed(MotionEvent e) { return isAttachedToWindow() && performClick(); }
                @Override public boolean onDoubleTap(MotionEvent e) {
                    float x = e.getX() / Math.max(1, getWidth());
                    if (x < 0.35f) actions.skip(-10_000);
                    else if (x > 0.65f) actions.skip(10_000);
                    else actions.toggle();
                    controls(true);
                    return true;
                }
            });
        }
        // performClick is deliberately deferred until onSingleTapConfirmed to disambiguate double taps.
        @android.annotation.SuppressLint("ClickableViewAccessibility")
        @Override public boolean onTouchEvent(MotionEvent e) { return gestures.onTouchEvent(e); }
        @Override public boolean performClick() { return super.performClick(); }
    }

    private static FrameLayout.LayoutParams frame(int width, int height, int gravity) {
        return new FrameLayout.LayoutParams(width, height, gravity);
    }

    void restart(String label, float currentSpeed, boolean manualLandscape, boolean fill) {
        title.setText(label);
        status.setText("正在打开…");
        play.setText("暂停");
        rate.setText(speed(currentSpeed));
        rate.setContentDescription("播放速度 " + speed(currentSpeed));
        fullscreen.setText(manualLandscape ? "自动" : "横屏");
        crop = fill;
        aspect = 0;
        captions.setText("");
        captionImage.setCues(Collections.emptyList());
        dragging = false;
        playing = false;
        progress(0, -1, 0, false);
        fit();
        controls(true);
    }

    void setTitle(String label) { title.setText(label); }
    void status(String label) { status.setText(label); }
    void landscape(boolean locked) { fullscreen.setText(locked ? "自动" : "横屏"); }

    void speedLabel(float value) {
        rate.setText(speed(value));
        rate.setContentDescription("播放速度 " + speed(value));
    }

    void progress(long pos, long total, long buffer, boolean seekable) {
        if (dragging) return;
        duration = total;
        progressText.setText(time(pos));
        durationText.setText(time(total));
        progress.setEnabled(seekable && total > 0);
        progress.setProgress(ticks(pos, total));
        progress.setSecondaryProgress(ticks(buffer, total));
    }

    void playback(boolean running, boolean wantsToPlay, boolean ended, String message) {
        playing = running;
        play.setText(ended ? "重播" : wantsToPlay ? "暂停" : "播放");
        notice.setText(message);
        notice.setVisibility(message == null ? View.GONE : View.VISIBLE);
        if (!running || visible()) controls(true);
    }

    void controls(boolean show) {
        handler.removeCallbacks(hide);
        int visibility = show ? View.VISIBLE : View.GONE;
        top.setVisibility(visibility);
        middle.setVisibility(visibility);
        bottom.setVisibility(visibility);
        FrameLayout.LayoutParams p = (FrameLayout.LayoutParams) captions.getLayoutParams();
        p.bottomMargin = ui.dp(show ? 116 : 22);
        captions.setLayoutParams(p);
        if (show && playing && !dragging && (accessibility == null || !accessibility.isTouchExplorationEnabled())) {
            handler.postDelayed(hide, 3700);
        }
    }

    boolean visible() { return top.getVisibility() == View.VISIBLE; }
    void stop() { handler.removeCallbacks(hide); root.setKeepScreenOn(false); }

    void cues(CueGroup group) {
        StringBuilder text = new StringBuilder();
        captionImage.setCues(group.cues);
        for (Cue cue : group.cues) {
            if (cue.text != null) {
                if (text.length() > 0) text.append('\n');
                text.append(cue.text);
            }
        }
        captions.setText(text.toString());
    }

    void aspect(float value) { aspect = value; fit(); }
    void crop(boolean value) { crop = value; fit(); }

    private void fit() {
        int w = root.getWidth(), h = root.getHeight();
        if (w < 1 || h < 1) return;
        int[] size = PlaybackPolicy.fit(w, h, aspect, crop);
        FrameLayout.LayoutParams p = (FrameLayout.LayoutParams) surface.getLayoutParams();
        if (p.width != size[0] || p.height != size[1]) {
            p.width = size[0];
            p.height = size[1];
            surface.setLayoutParams(p);
        }

        // Keep bitmapped cues in the video area rather than stretching a small glyph to full-screen.
        FrameLayout.LayoutParams img = (FrameLayout.LayoutParams) captionImage.getLayoutParams();
        if (img.width != size[0] || img.height != size[1]) {
            img.width = size[0];
            img.height = size[1];
            captionImage.setLayoutParams(img);
        }
    }
}
