package dev.hdr210.phone;

import android.os.Build;
import android.view.Display;

import androidx.annotation.OptIn;
import androidx.media3.common.C;
import androidx.media3.common.Format;
import androidx.media3.common.Tracks;
import androidx.media3.common.util.UnstableApi;
import androidx.media3.exoplayer.DecoderCounters;
import androidx.media3.exoplayer.ExoPlayer;

import org.json.JSONException;
import org.json.JSONObject;

import java.util.Locale;

/** Sanitized in-memory diagnostics. No raw exceptions, paths, URIs, titles, text cues or device IDs. */
@OptIn(markerClass = UnstableApi.class)
final class SessionReport {
    private final String kind;
    private final String display;
    private String mime = "unknown", transfer = "未标明", video = "unknown", audio = "unknown";
    volatile boolean bdav;
    private String audioMime = "unknown";
    private String error = "";
    private int width, height, audioTracks, textTracks, rendered, dropped, subtitlesShown;
    private boolean first, ended, audioSelected;
    private float frameRate;

    SessionReport(String source, Display output) {
        kind = PlaybackPolicy.TEST_SDR.equals(source) ? "SDR 双音轨"
                : PlaybackPolicy.TEST_PQ.equals(source) ? "HDR10 灰阶" : "本地影片";
        display = hdr(output);
    }

    static String hdr(Display output) {
        try {
            StringBuilder formats = new StringBuilder();
            for (int type : output.getHdrCapabilities().getSupportedHdrTypes()) {
                String name;
                switch (type) {
                    case Display.HdrCapabilities.HDR_TYPE_HDR10: name = "HDR10"; break;
                    case Display.HdrCapabilities.HDR_TYPE_DOLBY_VISION: name = "DV"; break;
                    case Display.HdrCapabilities.HDR_TYPE_HLG: name = "HLG"; break;
                    case Display.HdrCapabilities.HDR_TYPE_HDR10_PLUS: name = "HDR10+"; break;
                    default: continue;
                }
                if (formats.length() > 0) formats.append(" / ");
                formats.append(name);
            }
            return formats.length() == 0 ? "未声明" : formats.toString();
        } catch (RuntimeException ignored) { return "未知"; }
    }

    void videoDecoder(String name) { video = PlaybackPolicy.token(name); }
    void audioDecoder(String name) { audio = PlaybackPolicy.token(name); }
    void firstFrame() { first = true; }
    void end() { ended = true; }
    void cue() { subtitlesShown++; }
    void fail(String code) { error = PlaybackPolicy.token(code); }

    void input(Format format) {
        mime = PlaybackPolicy.codec(format.sampleMimeType);
        width = Math.max(0, format.width);
        height = Math.max(0, format.height);
        frameRate = Float.isFinite(format.frameRate) && format.frameRate > 0 ? format.frameRate : 0;
        int trc = format.colorInfo == null ? -1 : format.colorInfo.colorTransfer;
        switch (trc) {
            case C.COLOR_TRANSFER_ST2084: transfer = "PQ"; break;
            case C.COLOR_TRANSFER_HLG: transfer = "HLG"; break;
            case C.COLOR_TRANSFER_SDR: transfer = "SDR"; break;
            default: transfer = "未标明";
        }
    }

    void tracks(Tracks tracks) {
        audioTracks = textTracks = 0;
        audioMime = "unknown";
        audioSelected = tracks.isTypeSelected(C.TRACK_TYPE_AUDIO);
        for (Tracks.Group group : tracks.getGroups()) {
            if (group.getType() == C.TRACK_TYPE_AUDIO) {
                audioTracks += group.length;
                for (int i = 0; i < group.length; i++) {
                    if (group.isTrackSelected(i) || (!audioSelected && "unknown".equals(audioMime))) {
                        audioMime = PlaybackPolicy.codec(group.getTrackFormat(i).sampleMimeType);
                    }
                }
            }
            if (group.getType() == C.TRACK_TYPE_TEXT) textTracks += group.length;
        }
    }

    void snapshot(ExoPlayer player) {
        if (player == null) return;
        DecoderCounters counters = player.getVideoDecoderCounters();
        if (counters != null) {
            counters.ensureUpdated();
            rendered = counters.renderedOutputBufferCount;
            dropped = counters.droppedBufferCount;
        }
    }

    String sourceLabel() {
        if (height == 0) return "系统播放";
        return width + " × " + height + "   ·   输入 " + transfer;
    }

    String summary() {
        String rate = frameRate == 0 ? "" : String.format(Locale.ROOT, "   %.2f fps", frameRate);
        return kind + (bdav ? " · M2TS 兼容播放\n" : " · 系统播放\n") + sourceLabel() + rate + "\n"
                + "视频  " + mime + "  /  " + video + "\n"
                + "音频  " + audioMime + "  /  " + audio + "\n"
                + "音轨 " + audioTracks + (audioSelected ? "（已选择）" : "（未选择）")
                + "   ·   字幕轨 " + textTracks + "\n"
                + "首帧 " + yes(first) + "   ·   到片尾 " + yes(ended)
                + "   ·   非空字幕事件 " + subtitlesShown + "\n"
                + "解码器输出 " + rendered + "   ·   丢弃 " + dropped + "\n"
                + "屏幕声明  " + display
                + (error.isEmpty() ? "" : "\n错误  " + error)
                + "\n\n这里只记录输入标签和播放器事件，不能证明面板已进入 HDR，也不是画质或性能验收。";
    }

    String export() {
        try {
            return new JSONObject().put("schema", "phone.playback.v1")
                    .put("api", Build.VERSION.SDK_INT).put("input_kind", kind)
                    .put("path_type", "Media3_SurfaceView").put("hdr210", false)
                    .put("display_hdr_advertised", display).put("display_hdr_active", JSONObject.NULL)
                    .put("video_type", mime).put("video_decoder", video).put("audio_decoder", audio)
                    .put("bdav_packet_conversion", bdav).put("audio_type", audioMime)
                    .put("input_transfer", transfer).put("source_fps", frameRate)
                    .put("width", width).put("height", height).put("first_frame", first)
                    .put("audio_tracks", audioTracks).put("audio_selected", audioSelected)
                    .put("subtitle_tracks", textTracks).put("nonempty_cue_events", subtitlesShown)
                    .put("rendered_buffers", rendered).put("dropped_buffers", dropped)
                    .put("end_event", ended).put("error_code", error).toString(2);
        } catch (JSONException impossible) { throw new AssertionError(impossible); }
    }

    private static String yes(boolean value) { return value ? "有" : "无"; }
}
