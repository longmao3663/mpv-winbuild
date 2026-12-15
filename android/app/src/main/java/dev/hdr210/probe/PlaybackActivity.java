package dev.hdr210.probe;

import android.app.Activity;
import android.content.ActivityNotFoundException;
import android.content.Intent;
import android.graphics.Color;
import android.graphics.Typeface;
import android.media.MediaCodecInfo;
import android.media.MediaCodecList;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.util.Log;
import android.view.Display;
import android.view.Gravity;
import android.view.SurfaceView;
import android.view.ViewGroup;
import android.view.WindowManager;
import android.widget.Button;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.TextView;

import androidx.annotation.Nullable;
import androidx.annotation.OptIn;
import androidx.media3.common.Format;
import androidx.media3.common.MediaItem;
import androidx.media3.common.PlaybackException;
import androidx.media3.common.Player;
import androidx.media3.common.VideoSize;
import androidx.media3.common.util.UnstableApi;
import androidx.media3.exoplayer.DecoderReuseEvaluation;
import androidx.media3.exoplayer.ExoPlayer;
import androidx.media3.exoplayer.analytics.AnalyticsListener;

import java.util.Arrays;

@OptIn(markerClass = UnstableApi.class)
public final class PlaybackActivity extends Activity {
    private static final String TAG = "HDR210SystemProbe";
    private static final int PICK_VIDEO = 1;
    private static final Uri SAMPLE = Uri.parse("asset:///system-baseline.mp4");
    private ExoPlayer player;
    private SurfaceView surface;
    private FrameLayout videoFrame;
    private float videoAspect;
    private TextView status;
    private Button playPause;
    private Button seekForward;
    private Uri selected;
    private long savedPosition;
    private boolean shouldPlay = true;
    private boolean smoke;
    private boolean started;
    private boolean awaitingRestoredReady;

    @Override protected void onCreate(@Nullable Bundle saved) {
        super.onCreate(saved);
        smoke = getIntent().getBooleanExtra("smoke", false);
        if (saved != null) {
            String last = saved.getString("selection");
            if (last != null) selected = Uri.parse(last);
            savedPosition = saved.getLong("position");
            shouldPlay = saved.getBoolean("should_play", true);
            if (selected != null) {
                awaitingRestoredReady = true;
                Log.i(TAG, "RESTORE position_ms=" + savedPosition + " should_play=" + shouldPlay);
            }
        } else if (smoke) {
            selected = SAMPLE;
        }
        setContentView(makeUi());
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        logCapabilities();
    }

    private LinearLayout makeUi() {
        LinearLayout column = new LinearLayout(this);
        column.setOrientation(LinearLayout.VERTICAL);
        column.setBackgroundColor(Color.rgb(16, 20, 24));
        int pad = dp(isTv() ? 28 : 12);
        column.setPadding(pad, pad, pad, pad);
        TextView heading = new TextView(this);
        heading.setText("系统播放 · SurfaceView");
        heading.setTextSize(22f);
        heading.setTypeface(Typeface.DEFAULT, Typeface.BOLD);
        heading.setTextColor(0xffd8fff4);
        column.addView(heading);
        TextView disclosure = new TextView(this);
        disclosure.setText("验证系统解码与显示。HDR210 / madVR 色调映射尚未接入。");
        disclosure.setTextColor(0xffcccccc);
        column.addView(disclosure);
        videoFrame = new FrameLayout(this);
        videoFrame.setBackgroundColor(Color.BLACK);
        surface = new SurfaceView(this);
        surface.setContentDescription("系统视频画面");
        videoFrame.addView(surface, new FrameLayout.LayoutParams(-1, -1, Gravity.CENTER));
        videoFrame.addOnLayoutChangeListener((v, l, t, r, b, ol, ot, or, ob) -> fitSurface());
        column.addView(videoFrame, new LinearLayout.LayoutParams(-1, 0, 1f));
        status = new TextView(this);
        status.setTextColor(Color.WHITE);
        status.setText("选择本地影片，或播放内置 SDR 测试片。");
        column.addView(status);
        LinearLayout row = new LinearLayout(this);
        row.setOrientation(LinearLayout.HORIZONTAL);
        row.setGravity(Gravity.CENTER_VERTICAL);
        Button sample = new Button(this);
        sample.setText("SDR 样片");
        sample.setOnClickListener(v -> load(SAMPLE));
        row.addView(sample, buttonLayout());
        Button pick = new Button(this);
        pick.setText("打开文件");
        pick.setOnClickListener(v -> pickVideo());
        row.addView(pick, buttonLayout());
        playPause = new Button(this);
        playPause.setId(R.id.play_pause);
        playPause.setText("播放");
        playPause.setEnabled(selected != null);
        playPause.setOnClickListener(v -> {
            if (player == null || selected == null) return;
            if (player.getPlayWhenReady() && player.getPlaybackState() != Player.STATE_ENDED) {
                Log.i(TAG, "CONTROL pause position_ms=" + player.getCurrentPosition());
                player.pause();
            } else {
                if (player.getPlaybackState() == Player.STATE_ENDED) player.seekTo(0);
                Log.i(TAG, "CONTROL resume position_ms=" + player.getCurrentPosition());
                player.play();
            }
        });
        row.addView(playPause, buttonLayout());
        seekForward = new Button(this);
        seekForward.setId(R.id.seek_forward);
        seekForward.setText("快进");
        seekForward.setEnabled(false);
        seekForward.setOnClickListener(v -> {
            if (player == null || selected == null || !player.isCurrentMediaItemSeekable()) return;
            long duration = player.getDuration();
            long current = player.getCurrentPosition();
            long position = Math.min(duration - 1, current + 2_000);
            if (position <= current || duration <= 0) return;
            player.seekTo(position);
            Log.i(TAG, "CONTROL seek from_ms=" + current + " to_ms=" + position);
        });
        row.addView(seekForward, buttonLayout());
        column.addView(row);
        sample.requestFocus();
        return column;
    }

    private void fitSurface() {
        int w = videoFrame.getWidth();
        int h = videoFrame.getHeight();
        if (w < 1 || h < 1 || !(videoAspect > 0)) return;
        int scaledW = Math.min(w, Math.max(1, Math.round(h * videoAspect)));
        int scaledH = Math.min(h, Math.max(1, Math.round(w / videoAspect)));
        FrameLayout.LayoutParams params = (FrameLayout.LayoutParams) surface.getLayoutParams();
        if (params.width != scaledW || params.height != scaledH) {
            params.width = scaledW;
            params.height = scaledH;
            surface.setLayoutParams(params);
        }
    }

    private LinearLayout.LayoutParams buttonLayout() {
        LinearLayout.LayoutParams p = new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f);
        p.setMarginEnd(dp(4));
        return p;
    }

    private boolean isTv() { return getPackageName().endsWith(".tv"); }
    private int dp(int value) { return Math.round(value * getResources().getDisplayMetrics().density); }

    private void pickVideo() {
        Intent i = new Intent(Intent.ACTION_OPEN_DOCUMENT);
        i.addCategory(Intent.CATEGORY_OPENABLE);
        i.setType("video/*");
        i.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION | Intent.FLAG_GRANT_PERSISTABLE_URI_PERMISSION);
        try {
            startActivityForResult(i, PICK_VIDEO);
        } catch (ActivityNotFoundException e) {
            status.setText("系统没有文件选择器，可使用内置 SDR 测试片。");
        }
    }

    @Override protected void onActivityResult(int request, int result, @Nullable Intent data) {
        super.onActivityResult(request, result, data);
        if (request != PICK_VIDEO || result != RESULT_OK || data == null || data.getData() == null) return;
        Uri uri = data.getData();
        if ((data.getFlags() & Intent.FLAG_GRANT_READ_URI_PERMISSION) != 0) {
            try {
                getContentResolver().takePersistableUriPermission(uri, Intent.FLAG_GRANT_READ_URI_PERMISSION);
            } catch (SecurityException ignored) { /* Some TV picker providers give only a temporary grant. */ }
        }
        load(uri);
    }

    @Override protected void onStart() {
        super.onStart();
        started = true;
        preparePlayer();
        if (selected != null) prepareSelection();
    }

    @Override protected void onStop() {
        started = false;
        snapshotPlayback();
        if (player != null) {
            player.clearVideoSurfaceView(surface);
            player.release();
            player = null;
        }
        super.onStop();
    }

    @Override protected void onSaveInstanceState(Bundle out) {
        super.onSaveInstanceState(out);
        snapshotPlayback();
        if (selected != null) out.putString("selection", selected.toString());
        out.putLong("position", savedPosition);
        out.putBoolean("should_play", shouldPlay);
    }

    private void snapshotPlayback() {
        if (player != null && selected != null) {
            savedPosition = player.getPlaybackState() == Player.STATE_ENDED ? 0 : player.getCurrentPosition();
            shouldPlay = player.getPlayWhenReady() && player.getPlaybackState() != Player.STATE_ENDED;
        }
    }

    private void preparePlayer() {
        if (player != null) return;
        player = new ExoPlayer.Builder(this).build();
        player.setVideoSurfaceView(surface);
        player.addAnalyticsListener(new AnalyticsListener() {
            @Override public void onVideoDecoderInitialized(EventTime at, String name, long timestamp, long duration) {
                Log.i(TAG, "DECODER name=" + name + " init_ms=" + duration);
            }
            @Override public void onVideoInputFormatChanged(EventTime at, Format f, @Nullable DecoderReuseEvaluation reuse) {
                Log.i(TAG, "FORMAT mime=" + f.sampleMimeType + " codecs=" + f.codecs
                    + " size=" + f.width + "x" + f.height + " fps=" + f.frameRate + " color=" + f.colorInfo);
            }
            @Override public void onRenderedFirstFrame(EventTime at, Object output, long time) {
                Log.i(TAG, "FIRST_FRAME flavor=" + (isTv() ? "tv" : "mobile") + " renderer=surfaceview");
            }
            @Override public void onDroppedVideoFrames(EventTime at, int dropped, long elapsedMs) {
                Log.i(TAG, "DROPPED count=" + dropped + " elapsed_ms=" + elapsedMs);
            }
        });
        player.addListener(new Player.Listener() {
            @Override public void onVideoSizeChanged(VideoSize size) {
                videoAspect = size.height > 0 ? (size.width * size.pixelWidthHeightRatio) / size.height : 0f;
                fitSurface();
            }
            @Override public void onIsPlayingChanged(boolean playing) {
                playPause.setText(playing ? "暂停" : "播放");
            }
            @Override public void onPlaybackStateChanged(int state) {
                if (state == Player.STATE_BUFFERING) status.setText("缓冲中 · 系统解码");
                if (state == Player.STATE_READY) seekForward.setEnabled(player.isCurrentMediaItemSeekable());
                if (state == Player.STATE_ENDED || state == Player.STATE_IDLE) seekForward.setEnabled(false);
                if (state == Player.STATE_READY) {
                    status.setText("就绪 · 系统解码");
                    Log.i(TAG, (awaitingRestoredReady ? "RESTORED_READY" : "PLAYBACK_READY")
                        + " position_ms=" + player.getCurrentPosition() + " should_play=" + player.getPlayWhenReady());
                    awaitingRestoredReady = false;
                }
                if (state == Player.STATE_ENDED) {
                    status.setText("播放完成 · 未使用 HDR210");
                    Log.i(TAG, "PLAYBACK_ENDED smoke=" + smoke);
                }
            }
            @Override public void onPositionDiscontinuity(Player.PositionInfo past, Player.PositionInfo next, int reason) {
                if (reason == Player.DISCONTINUITY_REASON_SEEK) {
                    Log.i(TAG, "SEEK_APPLIED position_ms=" + next.positionMs);
                }
            }
            @Override public void onPlayerError(PlaybackException error) {
                status.setText("系统播放失败：" + error.getErrorCodeName());
                Log.e(TAG, "PLAYBACK_ERROR code=" + error.getErrorCodeName());
            }
        });
    }

    private void load(Uri source) {
        selected = source;
        savedPosition = 0;
        shouldPlay = true;
        if (started) {
            preparePlayer();
            prepareSelection();
        }
    }

    private void prepareSelection() {
        playPause.setEnabled(true);
        player.setMediaItem(MediaItem.fromUri(selected), savedPosition);
        player.setPlayWhenReady(shouldPlay);
        player.prepare();
    }

    private void logCapabilities() {
        Display display = getWindowManager().getDefaultDisplay();
        Display.Mode mode = display.getMode();
        Log.i(TAG, "CAPS model=" + Build.MODEL + " sdk=" + Build.VERSION.SDK_INT + " abi="
            + Arrays.toString(Build.SUPPORTED_ABIS) + " mode=" + mode.getPhysicalWidth() + "x"
            + mode.getPhysicalHeight() + "@" + mode.getRefreshRate() + " hdr="
            + Arrays.toString(display.getHdrCapabilities().getSupportedHdrTypes()));
        MediaCodecInfo[] codecs;
        try {
            codecs = new MediaCodecList(MediaCodecList.REGULAR_CODECS).getCodecInfos();
        } catch (RuntimeException e) {
            Log.w(TAG, "CAPS codec_inventory_error=" + e.getClass().getSimpleName());
            return;
        }
        for (MediaCodecInfo codec : codecs) {
            if (codec.isEncoder()) continue;
            for (String type : codec.getSupportedTypes()) {
                if (!type.equalsIgnoreCase("video/hevc") && !type.equalsIgnoreCase("video/dolby-vision")) continue;
                try {
                    String hardware = Build.VERSION.SDK_INT >= 29 ? String.valueOf(codec.isHardwareAccelerated()) : "unknown";
                    MediaCodecInfo.CodecCapabilities caps = codec.getCapabilitiesForType(type);
                    StringBuilder profiles = new StringBuilder();
                    for (MediaCodecInfo.CodecProfileLevel p : caps.profileLevels) {
                        if (profiles.length() != 0) profiles.append(',');
                        profiles.append(p.profile).append(':').append(p.level);
                    }
                    MediaCodecInfo.VideoCapabilities video = caps.getVideoCapabilities();
                    String rates = video == null ? "unknown" :
                        video.areSizeAndRateSupported(3840, 2160, 24) + "/" +
                        video.areSizeAndRateSupported(3840, 2160, 30) + "/" +
                        video.areSizeAndRateSupported(3840, 2160, 60);
                    Log.i(TAG, "CODEC mime=" + type + " name=" + codec.getName() + " hardware=" + hardware
                        + " advertised_profile_level=" + profiles + " color_formats="
                        + Arrays.toString(caps.colorFormats) + " advertised_uhd24_30_60=" + rates);
                } catch (RuntimeException e) {
                    Log.w(TAG, "CODEC inventory_error=" + e.getClass().getSimpleName()
                        + " mime=" + type + " name=" + codec.getName());
                }
            }
        }
    }
}
