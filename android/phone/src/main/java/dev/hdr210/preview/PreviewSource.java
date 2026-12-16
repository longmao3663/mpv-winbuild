package dev.hdr210.preview;

import androidx.annotation.RequiresApi;
import android.content.ContentResolver;
import android.content.Context;
import android.content.res.AssetFileDescriptor;
import android.media.MediaCodecInfo;
import android.media.MediaCodecList;
import android.media.MediaExtractor;
import android.media.MediaFormat;
import android.net.Uri;
import android.os.CancellationSignal;
import android.system.Os;
import android.system.OsConstants;
import android.system.StructStat;

import java.io.IOException;
import java.util.Arrays;

import static dev.hdr210.preview.PreviewPolicy.*;

final class PreviewSource implements AutoCloseable {
    static final String VENDOR_CODEC = "c2.qti.hevc.decoder";
    private static final String HEVC = MediaFormat.MIMETYPE_VIDEO_HEVC;
    @RequiresApi(33)
    private static final int P010 = MediaCodecInfo.CodecCapabilities.COLOR_FormatYUVP010;

    final MediaExtractor extractor;
    final AssetFileDescriptor descriptor;
    final MediaFormat format;
    final int nominalUs;

    private PreviewSource(MediaExtractor extractor, AssetFileDescriptor descriptor, MediaFormat format, int durationUs) {
        this.extractor = extractor;
        this.descriptor = descriptor;
        this.format = format;
        this.nominalUs = durationUs;
    }

    static boolean accepts(Uri uri) {
        return uri != null && ContentResolver.SCHEME_CONTENT.equals(uri.getScheme())
                && uri.getAuthority() != null && !uri.getAuthority().isEmpty();
    }

    @RequiresApi(33)
    static PreviewSource open(Context ctx, Uri uri, CancellationSignal signal) throws Failure {
        if (!accepts(uri)) throw new Failure("FILE_ACCESS");
        MediaExtractor e = null;
        AssetFileDescriptor afd = null;
        try {
            afd = ctx.getContentResolver().openAssetFileDescriptor(uri, "r", signal);
            if (afd == null || afd.getStartOffset() < 0) throw new Failure("FILE_ACCESS");
            StructStat stat = Os.fstat(afd.getFileDescriptor());
            if (!OsConstants.S_ISREG(stat.st_mode) || stat.st_size <= afd.getStartOffset()) {
                throw new Failure("FILE_ACCESS");
            }
            long available = stat.st_size - afd.getStartOffset();
            long length = afd.getDeclaredLength();
            if (length == AssetFileDescriptor.UNKNOWN_LENGTH) length = available;
            if (length <= 0 || length > available) throw new Failure("FILE_ACCESS");
            e = new MediaExtractor();
            e.setDataSource(afd.getFileDescriptor(), afd.getStartOffset(), length);
            if (e.getDrmInitData() != null) throw new Failure("DRM");
            int selected = -1;
            MediaFormat format = null;
            for (int i = 0; i < e.getTrackCount(); i++) {
                MediaFormat candidate = e.getTrackFormat(i);
                String mime = candidate.getString(MediaFormat.KEY_MIME, "");
                if (!mime.startsWith("video/")) continue; // audio and subtitles intentionally not sent to HDR210
                if (!HEVC.equals(mime) || selected >= 0) throw new Failure("UNSUPPORTED_SOURCE");
                selected = i;
                format = candidate;
            }
            if (format == null) throw new Failure("UNSUPPORTED_SOURCE");
            int nominalDurationUs = validate(format);
            e.selectTrack(selected);
            if (e.getSampleTrackIndex() == -1) throw new Failure("EMPTY_VIDEO");
            if ((e.getSampleFlags() & MediaExtractor.SAMPLE_FLAG_ENCRYPTED) != 0) throw new Failure("DRM");
            format.setInteger(MediaFormat.KEY_COLOR_FORMAT, P010);
            return new PreviewSource(e, afd, format, nominalDurationUs);
        } catch (Failure bad) {
            cleanup(e, afd);
            throw bad;
        } catch (IOException | android.system.ErrnoException | RuntimeException bad) {
            cleanup(e, afd);
            throw new Failure(signal.isCanceled() ? "CANCELLED" : "FILE_ACCESS");
        }
    }

    @RequiresApi(33)
    static int validate(MediaFormat f) throws Failure {
        if (f.getInteger(MediaFormat.KEY_WIDTH, 0) != WIDTH || f.getInteger(MediaFormat.KEY_HEIGHT, 0) != HEIGHT
                || f.getInteger(MediaFormat.KEY_ROTATION, 0) != 0) throw new Failure("UNSUPPORTED_SOURCE");
        // The fixed SDR window uses the stored 16:9 sample geometry, no anamorphic transform.
        int sarW = f.getInteger(MediaFormat.KEY_PIXEL_ASPECT_RATIO_WIDTH, 1);
        int sarH = f.getInteger(MediaFormat.KEY_PIXEL_ASPECT_RATIO_HEIGHT, 1);
        if (sarW < 1 || sarW != sarH) throw new Failure("UNSUPPORTED_SOURCE");
        if (!HevcProfile.main10(f.getByteBuffer("csd-0"))) throw new Failure("UNSUPPORTED_PROFILE");
        if (f.containsKey(MediaFormat.KEY_PROFILE) && !main10Profile(f.getInteger(MediaFormat.KEY_PROFILE))) {
            throw new Failure("UNSUPPORTED_PROFILE");
        }
        color(f, true);
        // Timestamp gate remains mandatory when the extractor has no nominal frame-rate field.
        Number rate = f.getNumber(MediaFormat.KEY_FRAME_RATE, 24);
        return nominal(rate == null ? 24 : rate.doubleValue());
    }

    @RequiresApi(33)
    static void color(MediaFormat f, boolean required) throws Failure {
        colorKey(f, MediaFormat.KEY_COLOR_STANDARD, MediaFormat.COLOR_STANDARD_BT2020, required);
        colorKey(f, MediaFormat.KEY_COLOR_TRANSFER, MediaFormat.COLOR_TRANSFER_ST2084, required);
        colorKey(f, MediaFormat.KEY_COLOR_RANGE, MediaFormat.COLOR_RANGE_LIMITED, required);
        if (!required && f.containsKey(MediaFormat.KEY_COLOR_FORMAT)
                && f.getInteger(MediaFormat.KEY_COLOR_FORMAT) != P010) throw new Failure("P010_OUTPUT");
    }

    private static void colorKey(MediaFormat f, String key, int expected, boolean required) throws Failure {
        if (f.containsKey(key) ? f.getInteger(key) != expected : required) throw new Failure("UNSUPPORTED_COLOR");
    }

    @RequiresApi(29)
    private static boolean main10Profile(int profile) {
        return profile == MediaCodecInfo.CodecProfileLevel.HEVCProfileMain10
                || profile == MediaCodecInfo.CodecProfileLevel.HEVCProfileMain10HDR10
                || profile == MediaCodecInfo.CodecProfileLevel.HEVCProfileMain10HDR10Plus;
    }

    @RequiresApi(33)
    void requireDecoder() throws Failure {
        for (MediaCodecInfo c : new MediaCodecList(MediaCodecList.REGULAR_CODECS).getCodecInfos()) {
            if (!VENDOR_CODEC.equals(c.getName()) || c.isAlias() || c.isEncoder() || !c.isVendor()
                    || !c.isHardwareAccelerated() || c.isSoftwareOnly()) continue;
            try {
                MediaCodecInfo.CodecCapabilities caps = c.getCapabilitiesForType(HEVC);
                if (Arrays.stream(caps.profileLevels).anyMatch(p -> main10Profile(p.profile))
                        && Arrays.stream(caps.colorFormats).anyMatch(code -> code == P010)
                        && caps.isFormatSupported(format)) return;
            } catch (IllegalArgumentException ignored) { /* The verified decoder is not eligible. */ }
        }
        throw new Failure("CODEC_UNAVAILABLE");
    }

    private static void cleanup(MediaExtractor e, AssetFileDescriptor afd) {
        if (e != null) try { e.release(); } catch (RuntimeException ignored) {}
        if (afd != null) try { afd.close(); } catch (IOException ignored) {}
    }

    @Override public void close() throws IOException {
        try { extractor.release(); } finally { descriptor.close(); }
    }
}
