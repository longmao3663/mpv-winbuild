package dev.hdr210.phone;

import androidx.annotation.OptIn;
import androidx.media3.common.C;
import androidx.media3.common.Format;
import androidx.media3.common.TrackSelectionOverride;
import androidx.media3.common.TrackSelectionParameters;
import androidx.media3.common.Tracks;
import androidx.media3.common.util.UnstableApi;
import androidx.media3.exoplayer.ExoPlayer;

import java.util.Locale;
import java.util.function.IntConsumer;

@OptIn(markerClass = UnstableApi.class)
final class TrackMenu {
    static final int SIDECAR = -3;
    static final String EXTERNAL_LABEL = "外挂字幕";

    /** Ordinals cover all tracks, including unsupported ones. An override belongs to its exact group. */
    static void apply(ExoPlayer player, int type, int choice) {
        if (player == null) return;
        TrackSelectionParameters.Builder changed = player.getTrackSelectionParameters().buildUpon()
                .clearOverridesOfType(type)
                .setTrackTypeDisabled(type, choice == PlaybackPolicy.OFF);
        int ordinal = 0;
        for (Tracks.Group group : player.getCurrentTracks().getGroups()) {
            if (group.getType() != type) continue;
            for (int i = 0; i < group.length; i++, ordinal++) {
                Format format = group.getTrackFormat(i);
                if ((ordinal == choice || (choice == SIDECAR && EXTERNAL_LABEL.equals(format.label)))
                        && group.isTrackSupported(i)) {
                    changed.setOverrideForType(new TrackSelectionOverride(group.getMediaTrackGroup(), i));
                    player.setTrackSelectionParameters(changed.build());
                    return;
                }
            }
        }
        player.setTrackSelectionParameters(changed.build());
    }

    static void open(Ui ui, ExoPlayer player, int type, IntConsumer change, Runnable sidecar) {
        if (player == null) return;
        boolean isText = type == C.TRACK_TYPE_TEXT;
        Ui.Sheet sheet = ui.new Sheet(isText ? "字幕" : "音轨");
        Tracks tracks = player.getCurrentTracks();
        int ordinal = 0;
        if (tracks.containsType(type)) {
            sheet.option("自动选择", null, () -> change.accept(PlaybackPolicy.AUTO));
        }
        for (Tracks.Group group : tracks.getGroups()) {
            if (group.getType() != type) continue;
            for (int i = 0; i < group.length; i++) {
                Format f = group.getTrackFormat(i);
                int target = ordinal++;
                String language = f.language == null || "und".equals(f.language) ? "未标注语言"
                        : Locale.forLanguageTag(f.language).getDisplayLanguage(Locale.SIMPLIFIED_CHINESE);
                if (EXTERNAL_LABEL.equals(f.label)) language = EXTERNAL_LABEL;
                String title = (group.isTrackSelected(i) ? "✓  " : "") + ordinal + "   " + language;
                String detail = PlaybackPolicy.codec(f.sampleMimeType);
                if (f.channelCount > 0) detail += "  ·  " + f.channelCount + " 声道";
                if (f.sampleRate > 0) detail += "  ·  " + f.sampleRate + " Hz";
                if (group.isTrackSupported(i)) sheet.option(title, detail, () -> change.accept(target));
                else sheet.note(title + "   ·   " + detail + "（当前设备不支持）");
            }
        }
        if (ordinal == 0) sheet.note(isText ? "未发现内封字幕。" : "未发现音轨。");
        if (isText) {
            if (ordinal > 0) sheet.option("关闭字幕", null, () -> change.accept(PlaybackPolicy.OFF));
            sheet.option("加载外挂字幕", "SRT / WebVTT · 仅本次播放", sidecar);
        }
        sheet.show();
    }
}
