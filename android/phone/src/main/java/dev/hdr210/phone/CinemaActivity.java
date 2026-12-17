package dev.hdr210.phone;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.ActivityNotFoundException;
import android.content.ComponentName;
import android.content.Intent;
import android.content.pm.ActivityInfo;
import android.content.pm.PackageManager;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.view.KeyEvent;
import android.view.View;
import android.view.WindowInsets;
import android.view.WindowInsetsController;
import android.widget.Toast;

import dev.hdr210.preview.PreviewActivity;

import androidx.annotation.OptIn;
import androidx.media3.common.AudioAttributes;
import androidx.media3.common.C;
import androidx.media3.common.Format;
import androidx.media3.common.MediaItem;
import androidx.media3.common.MimeTypes;
import androidx.media3.common.PlaybackException;
import androidx.media3.common.Player;
import androidx.media3.common.Tracks;
import androidx.media3.common.VideoSize;
import androidx.media3.common.text.CueGroup;
import androidx.media3.common.util.UnstableApi;
import androidx.media3.exoplayer.DecoderReuseEvaluation;
import androidx.media3.exoplayer.DefaultRenderersFactory;
import androidx.media3.exoplayer.ExoPlayer;
import androidx.media3.exoplayer.analytics.AnalyticsListener;

import java.io.IOException;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;
import java.util.Collections;
import java.util.Locale;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;

import static dev.hdr210.phone.PlaybackPolicy.*;

@OptIn(markerClass = UnstableApi.class)
public final class CinemaActivity extends Activity implements PlayerUi.Actions {
    private static final int OPEN = 101, SUBTITLE = 102, EXPORT = 103, PREVIEW = 104;
    private final Handler main = new Handler(Looper.getMainLooper());
    private final ExecutorService io = Executors.newSingleThreadExecutor();
    private Ui ui;
    private PlayerUi video;
    private Library library;
    private ExoPlayer player;
    private SessionReport report;
    private String source, title, subtitleUri, subtitleMime, pendingReport;
    private int pending, audio = AUTO, text = AUTO, generation, ticksSinceSave;
    private boolean foreground, remember, autoPlay, ready, ended, failed, manualLandscape, crop;
    private float speed = 1f;
    private long position, duration = -1;

    private final Runnable ticker = new Runnable() {
        @Override public void run() {
            if (player == null || !foreground) return;
            updateTimeline();
            if (player.isPlaying() && ++ticksSinceSave >= 20) {
                savePosition();
                ticksSinceSave = 0;
            }
            main.postDelayed(this, 400);
        }
    };

    @Override protected void onCreate(Bundle saved) {
        super.onCreate(saved);
        ui = new Ui(this);
        library = new Library(this);
        if (saved != null) {
            source = saved.getString("source");
            title = saved.getString("title", "本地影片");
            position = saved.getLong("position");
            duration = saved.getLong("duration", -1);
            remember = saved.getBoolean("remember");
            autoPlay = saved.getBoolean("play");
            audio = saved.getInt("audio", AUTO);
            text = saved.getInt("text", AUTO);
            speed = saved.getFloat("speed", 1f);
            manualLandscape = saved.getBoolean("landscape");
            crop = saved.getBoolean("crop");
            subtitleUri = saved.getString("sub");
            subtitleMime = saved.getString("mime");
            pending = saved.getInt("pending");
            pendingReport = saved.getString("report");
            if (source != null) {
                showPlayer();
                return;
            }
        }
        if (saved == null && acceptView(getIntent())) return;
        renderHome();
    }

    @Override protected void onNewIntent(Intent intent) {
        super.onNewIntent(intent);
        setIntent(intent);
        acceptView(intent);
    }

    private boolean acceptView(Intent intent) {
        if (!Intent.ACTION_VIEW.equals(intent.getAction())) return false;
        Uri uri = intent.getData();
        if (!Library.content(uri) || (intent.getFlags() & Intent.FLAG_GRANT_READ_URI_PERMISSION) == 0) {
            toast("请在「打开影片」中选择可读取的视频。");
            return false;
        }
        // A one-off VIEW must never request a new lasting grant.
        select(uri.toString(), library.find(uri.toString()) != null);
        return true;
    }

    @Override protected void onStart() {
        super.onStart();
        foreground = true;
        startIfNeeded();
    }

    @Override protected void onSaveInstanceState(Bundle out) {
        savePosition();
        out.putString("source", source);
        out.putString("title", title);
        out.putLong("position", position);
        out.putLong("duration", duration);
        out.putBoolean("remember", remember);
        out.putBoolean("play", autoPlay);
        out.putInt("audio", audio);
        out.putInt("text", text);
        out.putFloat("speed", speed);
        out.putBoolean("landscape", manualLandscape);
        out.putBoolean("crop", crop);
        out.putString("sub", subtitleUri);
        out.putString("mime", subtitleMime);
        out.putInt("pending", pending);
        out.putString("report", pendingReport);
        super.onSaveInstanceState(out);
    }

    @Override protected void onStop() {
        foreground = false;
        release();
        super.onStop();
    }

    @Override protected void onDestroy() {
        main.removeCallbacksAndMessages(null);
        io.shutdown();
        super.onDestroy();
    }

    @Override public void onWindowFocusChanged(boolean focused) {
        super.onWindowFocusChanged(focused);
        if (focused) immersive(source != null);
    }

    @SuppressWarnings("deprecation")
    private void immersive(boolean enabled) {
        if (Build.VERSION.SDK_INT >= 30) {
            WindowInsetsController bars = getWindow().getDecorView().getWindowInsetsController();
            if (bars == null) return;
            bars.setSystemBarsBehavior(WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE);
            if (enabled) bars.hide(WindowInsets.Type.systemBars());
            else bars.show(WindowInsets.Type.systemBars());
        } else {
            getWindow().getDecorView().setSystemUiVisibility(enabled
                    ? View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY | View.SYSTEM_UI_FLAG_HIDE_NAVIGATION
                      | View.SYSTEM_UI_FLAG_FULLSCREEN : View.SYSTEM_UI_FLAG_VISIBLE);
        }
    }

    private void renderHome() {
        setContentView(ui.home(library, () -> pick(OPEN), this::lab, e -> select(e.uri, true),
                e -> confirm("移除这条观看记录？", () -> { library.forget(e); renderHome(); }),
                () -> confirm("清空最近观看？", () -> { library.clear(); renderHome(); })));
        immersive(false); // Install decor before requesting its insets controller (Android 11+).
    }

    private void confirm(String action, Runnable yes) {
        new AlertDialog.Builder(this).setTitle(action)
                .setMessage("会同时释放已保存的读取权限，不会删除原文件。")
                .setNegativeButton("取消", null).setPositiveButton("确认", (d, i) -> yes.run()).show();
    }

    @Override public void home() {
        generation++;
        release();
        source = subtitleUri = subtitleMime = null;
        video = null;
        if (manualLandscape) landscape();
        renderHome();
    }

    @Override public void onBackPressed() {
        if (source == null) super.onBackPressed();
        else if (manualLandscape) landscape();
        else home();
    }

    private void pick(int request) {
        Intent intent = new Intent(Intent.ACTION_OPEN_DOCUMENT)
                .addCategory(Intent.CATEGORY_OPENABLE)
                .setType("*/*").addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION);
        if (request == OPEN) {
            intent.addFlags(Intent.FLAG_GRANT_PERSISTABLE_URI_PERMISSION);
            intent.putExtra(Intent.EXTRA_MIME_TYPES,
                    new String[]{"video/*", "application/x-matroska", "application/octet-stream",
                            "application/x-mpegts", "application/x-m2ts"});
        }
        launchPicker(request, intent);
    }

    private void launchPicker(int request, Intent intent) {
        pending = request;
        try {
            startActivityForResult(intent, request);
        } catch (ActivityNotFoundException | SecurityException noProvider) {
            pending = 0;
            pendingReport = null;
            toast("系统文件选择器不可用，可从文件管理器选择「用映潮打开」。");
        }
    }

    @Override protected void onActivityResult(int request, int result, Intent data) {
        super.onActivityResult(request, result, data);
        if (request != pending) return;
        pending = 0;
        if (request == PREVIEW && result == PreviewActivity.PICK_IN_SYSTEM_PLAYER) {
            pick(OPEN);
            return;
        }
        Uri uri = data == null ? null : data.getData();
        if (result == RESULT_OK && Library.content(uri)) {
            if (request == OPEN) {
                boolean allowed = library.persist(uri, data.getFlags());
                select(uri.toString(), allowed);
                if (!allowed) toast("文件提供方仅授予临时访问，本次不保存观看记录。");
            } else if (request == SUBTITLE && source != null) {
                loadSubtitle(uri);
            } else if (request == EXPORT && pendingReport != null) {
                writeReport(uri, pendingReport);
            } else if (request == PREVIEW) {
                select(uri.toString(), library.find(uri.toString()) != null);
            }
        } else if (result == RESULT_OK) toast("无法访问该文件，请重新选择。");
        pendingReport = null;
        startIfNeeded();
    }

    private void loadSubtitle(Uri uri) {
        int request = generation;
        io.execute(() -> {
            String name = library.title(uri).toLowerCase(Locale.ROOT);
            String mime = name.endsWith(".srt") ? MimeTypes.APPLICATION_SUBRIP
                    : name.endsWith(".vtt") ? MimeTypes.TEXT_VTT : null;
            main.post(() -> {
                if (request != generation || isDestroyed() || source == null) return;
                if (mime == null) { toast("请选择 .srt 或 .vtt 字幕文件。"); return; }
                release();
                subtitleUri = uri.toString();
                subtitleMime = mime;
                text = TrackMenu.SIDECAR;
                failed = false;
                startIfNeeded();
            });
        });
    }

    private void select(String selected, boolean persist) {
        release();
        int current = ++generation;
        source = selected;
        remember = persist && !test(source);
        Library.Entry recent = library.find(source);
        position = recent != null ? recent.position : 0;
        duration = recent != null ? recent.duration : -1;
        title = test(source) ? testName(source) : recent != null ? recent.title : "本地影片";
        subtitleUri = subtitleMime = null;
        speed = 1f;
        crop = false;
        text = audio = TEST_SDR.equals(source) ? 0 : AUTO;
        failed = ended = ready = false;
        autoPlay = true;
        if (remember) saveEntry(); // Also enables removal of an unreadable or rejected selection.
        showPlayer();
        if (!test(source)) {
            io.execute(() -> {
                String filename = library.title(Uri.parse(selected));
                main.post(() -> {
                    if (current == generation && !isDestroyed() && source != null) {
                        title = filename;
                        video.setTitle(title);
                        if (remember) saveEntry();
                    }
                });
            });
        }
        startIfNeeded();
        if (position > 0) toast("从 " + time(position) + " 继续播放，可在「更多」中从头播放。");
    }

    private void showPlayer() {
        if (video == null) {
            video = new PlayerUi(this, ui, this);
            setContentView(video.root);
        }
        immersive(true);
        video.restart(title, speed, manualLandscape, crop);
    }

    private void saveEntry() {
        library.record(new Library.Entry(source, title, resume(position, duration, ended), duration));
    }

    private void savePosition() {
        if (source == null || player == null) return;
        if (!failed) {
            if (ready) position = ended ? 0 : Math.max(0, player.getCurrentPosition());
            if (player.getDuration() > 0) duration = player.getDuration();
            autoPlay = player.getPlayWhenReady() && !ended;
        }
        if (remember) saveEntry();
    }

    private void release() {
        main.removeCallbacks(ticker);
        if (video != null) video.stop();
        if (player != null) {
            savePosition();
            report.snapshot(player);
            ExoPlayer old = player;
            player = null;
            old.clearVideoSurfaceView(video.surface);
            old.release();
        }
    }

    private void startIfNeeded() {
        if (!foreground || source == null || player != null || failed || pending != 0) return;
        ready = ended = false;
        ticksSinceSave = 0;
        video.restart(title, speed, manualLandscape, crop);
        report = new SessionReport(source, getWindowManager().getDefaultDisplay());
        try {
            DefaultRenderersFactory renderers = new DefaultRenderersFactory(this).setEnableDecoderFallback(true);
            if (BuildConfig.BDAV_AC3) {
                // Keep platform decoding first. The optional extension only has an AC-3 decoder.
                renderers.setExtensionRendererMode(DefaultRenderersFactory.EXTENSION_RENDERER_MODE_ON);
            }
            ExoPlayer p = new ExoPlayer.Builder(this, renderers)
                    .setMediaSourceFactory(BdavMedia.create(this, Uri.parse(source), report)).build();
            player = p;
            p.setAudioAttributes(new AudioAttributes.Builder().setUsage(C.USAGE_MEDIA)
                    .setContentType(C.AUDIO_CONTENT_TYPE_MOVIE).build(), true);
            p.setHandleAudioBecomingNoisy(true);
            p.setVideoSurfaceView(video.surface);
            p.setPlaybackSpeed(speed);
            p.setTrackSelectionParameters(p.getTrackSelectionParameters().buildUpon()
                    .setPreferredTextLanguages("zh", "zh-Hans", "zh-CN").build());
            listen(p, report);
            MediaItem.Builder item = new MediaItem.Builder().setUri(Uri.parse(source));
            if (subtitleUri != null) {
                item.setSubtitleConfigurations(Collections.singletonList(
                        new MediaItem.SubtitleConfiguration.Builder(Uri.parse(subtitleUri))
                                .setMimeType(subtitleMime).setLabel(TrackMenu.EXTERNAL_LABEL)
                                .setSelectionFlags(C.SELECTION_FLAG_DEFAULT).build()));
            }
            p.setMediaItem(item.build(), position);
            p.setPlayWhenReady(autoPlay);
            p.prepare();
            main.post(ticker);
        } catch (RuntimeException startup) {
            failure("PLAYER_START_FAILED", "无法启动系统播放器。请关闭其他正在播放的应用后重试。");
        }
    }

    private void listen(ExoPlayer p, SessionReport session) {
        p.addAnalyticsListener(new AnalyticsListener() {
            @Override public void onVideoDecoderInitialized(EventTime event, String name, long at, long ms) {
                session.videoDecoder(name);
            }
            @Override public void onAudioDecoderInitialized(EventTime event, String name, long at, long ms) {
                session.audioDecoder(name);
            }
            @Override public void onVideoInputFormatChanged(EventTime event, Format f, DecoderReuseEvaluation reuse) {
                session.input(f);
                if (player == p) video.status(session.sourceLabel());
            }
            @Override public void onRenderedFirstFrame(EventTime event, Object output, long at) {
                session.firstFrame();
            }
        });
        p.addListener(new Player.Listener() {
            @Override public void onVideoSizeChanged(VideoSize size) {
                if (player == p && size.height > 0) video.aspect(size.width * size.pixelWidthHeightRatio / size.height);
            }
            @Override public void onCues(CueGroup cues) {
                if (player != p) return;
                video.cues(cues);
                if (!cues.cues.isEmpty()) session.cue();
            }
            @Override public void onTracksChanged(Tracks tracks) { if (!tracks.isEmpty()) session.tracks(tracks); }
            @Override public void onPlayerError(PlaybackException error) {
                if (player != p) return;
                String code = error.getErrorCodeName();
                String hint = code.contains("IO_") ? "文件不可用或读取权限已失效，请重新选择。"
                        : "系统无法播放该视频。请检查容器、音视频编码和文件完整性。";
                failure(code, hint);
            }
            @Override public void onEvents(Player ignored, Player.Events events) {
                if (player != p || failed) return;
                int state = p.getPlaybackState();
                if (state == Player.STATE_READY && !ready) {
                    ready = true;
                    Tracks tracks = p.getCurrentTracks();
                    if (!tracks.isTypeSelected(C.TRACK_TYPE_VIDEO)) {
                        failure("NO_VIDEO_DECODER", "没有可播放的视频轨道，设备可能不支持这种编码。");
                        return;
                    }
                    if (tracks.containsType(C.TRACK_TYPE_AUDIO) && !tracks.isTypeSelected(C.TRACK_TYPE_AUDIO)) {
                        toast(session.bdav ? "当前设备未提供可用的音轨解码器。请查看「音轨」或播放报告。"
                                : "当前音轨无法解码，请尝试切换其他音轨。");
                    }
                    if (audio != AUTO) TrackMenu.apply(p, C.TRACK_TYPE_AUDIO, audio);
                    if (text != AUTO) TrackMenu.apply(p, C.TRACK_TYPE_TEXT, text);
                }
                ended = state == Player.STATE_ENDED;
                if (ended) {
                    session.end();
                    session.snapshot(p);
                    savePosition();
                }
                video.root.setKeepScreenOn(p.isPlaying() || (p.getPlayWhenReady() && state == Player.STATE_BUFFERING));
                video.playback(p.isPlaying(), p.getPlayWhenReady(), ended, null);
                video.status(state == Player.STATE_BUFFERING ? "正在缓冲…" : ended ? "播放结束" : session.sourceLabel());
                updateTimeline();
            }
        });
    }

    private void failure(String code, String hint) {
        if (failed) return;
        failed = true;
        report.fail(code);
        if (player != null) player.pause();
        video.stop();
        video.playback(false, false, false, "无法播放 · 点击「更多」查看报告");
        video.status(code);
        Ui.Sheet sheet = ui.new Sheet("无法播放");
        sheet.note(hint + "\n" + code);
        if (subtitleUri != null) sheet.option("移除外挂字幕并重试", null, () -> {
            subtitleUri = subtitleMime = null;
            text = AUTO;
            retry();
        });
        sheet.option("重试", null, this::retry);
        sheet.option("选择其他影片", null, () -> pick(OPEN));
        sheet.option("返回首页", null, this::home);
        sheet.show();
    }

    private void retry() {
        release();
        failed = false;
        autoPlay = true;
        startIfNeeded();
    }

    private void updateTimeline() {
        if (player == null) return;
        long length = player.getDuration();
        video.progress(player.getCurrentPosition(), length, player.getBufferedPosition(),
                player.isCurrentMediaItemSeekable());
    }

    @Override public void toggle() {
        if (failed) { retry(); return; }
        if (player == null) return;
        if (ended) {
            player.seekTo(0);
            player.play();
        } else if (player.getPlayWhenReady()) player.pause();
        else player.play();
        video.controls(true);
    }

    @Override public void skip(int delta) {
        if (player == null || player.getDuration() <= 0 || !player.isCurrentMediaItemSeekable()) {
            toast("当前文件不支持跳转。");
            return;
        }
        seek(PlaybackPolicy.seek(player.getCurrentPosition(), player.getDuration(), delta));
    }

    @Override public void seek(long target) {
        if (player != null && player.isCurrentMediaItemSeekable()) {
            player.seekTo(target);
            video.controls(true);
        }
    }

    @Override public boolean onKeyDown(int key, KeyEvent event) {
        if (source != null) {
            switch (key) {
                case KeyEvent.KEYCODE_MEDIA_PLAY_PAUSE:
                case KeyEvent.KEYCODE_SPACE: toggle(); return true;
                case KeyEvent.KEYCODE_MEDIA_REWIND: skip(-10_000); return true;
                case KeyEvent.KEYCODE_MEDIA_FAST_FORWARD: skip(10_000); return true;
            }
        }
        return super.onKeyDown(key, event);
    }

    @Override public void audio() {
        TrackMenu.open(ui, player, C.TRACK_TYPE_AUDIO, which -> {
            audio = which;
            TrackMenu.apply(player, C.TRACK_TYPE_AUDIO, which);
        }, null);
    }

    @Override public void subtitle() {
        TrackMenu.open(ui, player, C.TRACK_TYPE_TEXT, which -> {
            text = which;
            TrackMenu.apply(player, C.TRACK_TYPE_TEXT, which);
        }, () -> pick(SUBTITLE));
    }

    @Override public void speed() {
        Ui.Sheet sheet = ui.new Sheet("播放速度");
        for (float choice : SPEEDS) sheet.option((speed == choice ? "✓   " : "")
                + PlaybackPolicy.speed(choice), null, () -> {
                    speed = choice;
                    video.speedLabel(choice);
                    if (player != null) player.setPlaybackSpeed(choice);
                });
        sheet.show();
    }

    @Override public void landscape() {
        manualLandscape = !manualLandscape;
        if (video != null) video.landscape(manualLandscape);
        setRequestedOrientation(manualLandscape ? ActivityInfo.SCREEN_ORIENTATION_SENSOR_LANDSCAPE
                : ActivityInfo.SCREEN_ORIENTATION_UNSPECIFIED);
    }

    @Override public void more() {
        Ui.Sheet sheet = ui.new Sheet("播放设置");
        if (report != null) sheet.option("本次播放报告", report.sourceLabel(), this::showReport);
        if (failed) sheet.option("重新加载", null, this::retry);
        else {
            sheet.option(crop ? "完整显示" : "铺满屏幕", crop ? "保留整个画面" : "保持比例，边缘可能裁切", () -> {
                crop = !crop;
                video.crop(crop);
            });
            if (player != null && player.isCurrentMediaItemSeekable()) {
                sheet.option("从头播放", null, () -> { seek(0); if (player != null) player.play(); });
            }
        }
        sheet.option("打开其他影片", null, () -> pick(OPEN));
        sheet.option("播放实验室", "内置样片、诊断与外部测试", this::lab);
        sheet.note("当前影片使用 Media3 和系统显示链路，不经过 HDR210 色调映射。");
        sheet.show();
    }

    private void lab() {
        Ui.Sheet sheet = ui.new Sheet("播放实验室");
        sheet.note("屏幕声明：" + SessionReport.hdr(getWindowManager().getDefaultDisplay())
                + "。样片使用与本地影片相同的系统播放链路。");
        if (report != null) sheet.option("查看并导出上次报告", "不含文件名、路径或设备标识", this::showReport);
        sheet.option("01   双音轨与字幕", "16 秒 · SDR / AVC / AAC。切换音轨应听到不同音高，片中有 3 段字幕。",
                () -> select(TEST_SDR, false));
        sheet.option("02   HDR10 灰阶", "6 秒 · HEVC Main10 / BT.2020 / PQ，无声。用于解码检查，不做亮度校准。",
                () -> select(TEST_PQ, false));
        sheet.option("03   自选片源 · HDR210 实验预览", "仅 1080p 23.976/24p HDR10 → 可选 384×216 SDR 或 HDR PQ 预览，无声、可退出",
                () -> launchPicker(PREVIEW, new Intent(this, PreviewActivity.class)));
        sheet.note("下列工具需单独安装，仅使用其自带的 1080p 测试片。不会发送当前影片。");
        external(sheet, "G7", "dev.hdr210.stream1080");
        external(sheet, "G8", "dev.hdr210.g8motion");
        sheet.show();
    }

    private void external(Ui.Sheet sheet, String name, String pkg) {
        ComponentName target = new ComponentName(pkg, "dev.hdr210.stream1080.BenchmarkActivity");
        boolean available;
        try {
            ActivityInfo info = getPackageManager().getActivityInfo(target, 0);
            available = info.enabled && info.exported && info.applicationInfo.enabled;
        } catch (PackageManager.NameNotFoundException | SecurityException missing) { available = false; }
        if (!available) {
            sheet.note(name + " · 外部 HDR210 测试未安装或不可用");
            return;
        }
        sheet.option(name + " · 打开外部测试", "独立应用 · 固定片源 / SDR 预览", () -> {
            try { startActivity(new Intent(Intent.ACTION_MAIN).setComponent(target)); }
            catch (ActivityNotFoundException | SecurityException gone) { toast("测试应用不可用。"); }
        });
    }

    private void showReport() {
        if (report == null) return;
        report.snapshot(player);
        Ui.Sheet sheet = ui.new Sheet("播放报告");
        sheet.note(report.summary());
        String json = report.export();
        sheet.option("保存 JSON 报告", "仅包含播放参数与计数，无文件名、路径或账号。", () -> {
            pendingReport = json;
            launchPicker(EXPORT, new Intent(Intent.ACTION_CREATE_DOCUMENT)
                    .addCategory(Intent.CATEGORY_OPENABLE).setType("application/json")
                    .putExtra(Intent.EXTRA_TITLE, "cinema-playback.json"));
        });
        sheet.show();
    }

    private void writeReport(Uri uri, String json) {
        io.execute(() -> {
            try (OutputStream output = getContentResolver().openOutputStream(uri, "wt")) {
                if (output == null) throw new IOException("null descriptor");
                output.write(json.getBytes(StandardCharsets.UTF_8));
            } catch (IOException | RuntimeException error) {
                main.post(() -> toast("报告保存失败，请选择其他位置。"));
                return;
            }
            main.post(() -> toast("已保存播放报告。"));
        });
    }

    private void toast(String message) {
        if (!isDestroyed()) Toast.makeText(this, message, Toast.LENGTH_SHORT).show();
    }
}
