package dev.hdr210.stream1080;

import android.graphics.Bitmap;
import android.graphics.ColorSpace;
import android.graphics.ImageFormat;
import android.graphics.Rect;
import android.media.Image;
import android.media.MediaCodec;
import android.media.MediaCodecInfo;
import android.media.MediaCodecList;
import android.media.MediaExtractor;
import android.media.MediaFormat;
import android.os.Handler;
import android.os.HandlerThread;
import android.os.PowerManager;
import android.os.SystemClock;
import android.util.Log;
import android.view.PixelCopy;
import android.view.Surface;

import java.io.File;
import java.nio.ByteBuffer;
import java.util.Arrays;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.atomic.AtomicBoolean;
import java.util.concurrent.atomic.AtomicInteger;
import java.util.concurrent.locks.LockSupport;

final class Run1080 {
    static final String TAG = "HDR210G7App";
    static final String VENDOR_CODEC = "c2.qti.hevc.decoder";
    private static final String MIME = MediaFormat.MIMETYPE_VIDEO_HEVC;
    private static final int P010 = MediaCodecInfo.CodecCapabilities.COLOR_FormatYUVP010;
    private static final long TOTAL_NS = 75_000_000_000L, NO_OUTPUT_NS = 3_000_000_000L;
    private final Surface display;
    private final File directory;
    private final long epoch;
    private final AtomicBoolean cancelled;
    private final PowerManager power;
    private final long[] decodeWaitNs = new long[Metrics.COUNT];
    private final int thermalBefore;
    private G7Witness witness;
    private Handler copyHandler;
    private int staged, committed;
    private long anchor;
    private boolean realEos;

    Run1080(Surface display, File directory, long epoch, AtomicBoolean cancelled, PowerManager power) {
        this.display = display;
        this.directory = directory;
        this.epoch = epoch;
        this.cancelled = cancelled;
        this.power = power;
        thermalBefore = thermalStatus();
    }

    String run() {
        MediaExtractor source = null;
        MediaCodec codec = null;
        boolean codecStarted = false, nativeStarted = false;
        HandlerThread copies = null;
        String phase = "fixture", detail = null;
        boolean clean = true;
        Metrics metrics = null;
        try {
            ensureAlive();
            witness = new G7Witness(directory);
            source = new MediaExtractor();
            source.setDataSource(witness.mp4.getAbsolutePath());
            MediaFormat format = select(source);
            checkColor(format, true);
            format.setInteger(MediaFormat.KEY_COLOR_FORMAT, P010);
            phase = "vendor_candidate";
            requireVendor(format);
            phase = "codec_configure";
            codec = MediaCodec.createByCodecName(VENDOR_CODEC);
            if (!VENDOR_CODEC.equals(codec.getName())) throw new GateFailure("VENDOR_CODEC_CHANGED");
            codec.configure(format, null, null, 0); // only Vulkan, not MediaCodec, owns the display
            codec.start();
            codecStarted = true;
            ensureAlive();
            phase = "native_start";
            checkCode("NATIVE_START", NativeBridge.nativeStart(display, directory.getAbsolutePath(), epoch, false));
            nativeStarted = true;
            copies = new HandlerThread("g7-copy-preflight");
            copies.start();
            copyHandler = new Handler(copies.getLooper());
            phase = "continuous_decode";
            decode(codec, source);
            ensureAlive();
            phase = "presentation_feedback";
            metrics = new Metrics(feedback(), decodeWaitNs, anchor);
        } catch (GateFailure e) {
            detail = e.getMessage();
        } catch (Exception | LinkageError e) {
            detail = e instanceof MediaCodec.CodecException
                ? ((MediaCodec.CodecException)e).getDiagnosticInfo() : e.getClass().getSimpleName();
        } finally {
            if (nativeStarted) {
                try {
                    int rc = NativeBridge.nativeStop(epoch);
                    // Native terminal errors may already retire the epoch; don't claim clean on unknown ownership.
                    if (rc != 0) {
                        clean = false;
                        Log.w(TAG, "G7 native stop rc=" + rc);
                    }
                } catch (RuntimeException | LinkageError e) { clean = false; }
            }
            if (codec != null) {
                if (codecStarted) {
                    try { codec.stop(); } catch (RuntimeException e) { clean = false; }
                }
                try { codec.release(); } catch (RuntimeException e) { clean = false; }
            }
            if (source != null) {
                try { source.release(); } catch (RuntimeException e) { clean = false; }
            }
            if (copies != null) {
                copies.quitSafely();
                try {
                    copies.join(900);
                    if (copies.isAlive()) clean = false;
                } catch (InterruptedException e) {
                    Thread.currentThread().interrupt();
                    clean = false;
                }
            }
        }
        if (metrics == null || detail != null || !clean || cancelled.get()) {
            String failure = detail != null ? detail : !clean ? "CLEANUP_FAILED" : "CANCELLED";
            String summary = "G7 未通过 · " + phase + "\n" + failure + "\n暂存 " + staged + "/288，提交 " +
                committed + "/288\n解码 EOS=" + realEos + "，清理=" + (clean ? "正常" : "未确认") +
                "\n未计入成绩；不会自动重试。";
            Log.w(TAG, summary.replace('\n', ' '));
            return summary;
        }
        String summary = metrics.screenshot(VENDOR_CODEC, thermalBefore, thermalStatus());
        Log.i(TAG, summary.replace('\n', ' ') + " " + metrics.detailed());
        return summary;
    }

    private int thermalStatus() {
        return power == null ? -1 : power.getCurrentThermalStatus();
    }

    private static MediaFormat select(MediaExtractor source) throws GateFailure {
        if (source.getTrackCount() != 1 || source.getDrmInitData() != null) {
            throw new GateFailure("INPUT_TRACK_OR_DRM");
        }
        MediaFormat f = source.getTrackFormat(0);
        if (!MIME.equals(f.getString(MediaFormat.KEY_MIME)) ||
            f.getInteger(MediaFormat.KEY_WIDTH) != Metrics.WIDTH ||
            f.getInteger(MediaFormat.KEY_HEIGHT) != Metrics.HEIGHT) throw new GateFailure("INPUT_GEOMETRY");
        source.selectTrack(0);
        return f;
    }

    private static void checkColor(MediaFormat f, boolean require) throws GateFailure {
        expect(f, MediaFormat.KEY_COLOR_STANDARD, MediaFormat.COLOR_STANDARD_BT2020, require);
        expect(f, MediaFormat.KEY_COLOR_TRANSFER, MediaFormat.COLOR_TRANSFER_ST2084, require);
        expect(f, MediaFormat.KEY_COLOR_RANGE, MediaFormat.COLOR_RANGE_LIMITED, require);
        if (!require) expect(f, MediaFormat.KEY_COLOR_FORMAT, P010, false);
    }

    private static void expect(MediaFormat f, String key, int want, boolean require) throws GateFailure {
        if (f.containsKey(key)) {
            if (f.getInteger(key) != want) throw new GateFailure("COLOR_METADATA_CONTRARY " + key);
        } else if (require) {
            throw new GateFailure("COLOR_METADATA_MISSING " + key);
        }
    }

    private static void requireVendor(MediaFormat input) throws GateFailure {
        for (MediaCodecInfo codec : new MediaCodecList(MediaCodecList.REGULAR_CODECS).getCodecInfos()) {
            if (!VENDOR_CODEC.equals(codec.getName()) || codec.isEncoder() || codec.isAlias() ||
                !codec.isVendor() || !codec.isHardwareAccelerated() || codec.isSoftwareOnly()) continue;
            MediaCodecInfo.CodecCapabilities caps;
            try { caps = codec.getCapabilitiesForType(MIME); }
            catch (IllegalArgumentException ignore) { continue; }
            boolean profile = Arrays.stream(caps.profileLevels).anyMatch(p ->
                p.profile == MediaCodecInfo.CodecProfileLevel.HEVCProfileMain10 ||
                p.profile == MediaCodecInfo.CodecProfileLevel.HEVCProfileMain10HDR10 ||
                p.profile == MediaCodecInfo.CodecProfileLevel.HEVCProfileMain10HDR10Plus);
            boolean actualFormat = Arrays.stream(caps.colorFormats).anyMatch(f -> f == P010);
            if (profile && actualFormat && caps.isFormatSupported(input)) return;
        }
        throw new GateFailure("NO_PINNED_VENDOR_MAIN10_P010");
    }

    private void decode(MediaCodec codec, MediaExtractor extractor) throws Exception {
        MediaCodec.BufferInfo info = new MediaCodec.BufferInfo();
        int inputCount = 0;
        boolean inputEos = false;
        long lastOutput = NativeBridge.nativeNowNs();
        long end = Math.addExact(lastOutput, TOTAL_NS);
        while (!realEos) {
            ensureAlive();
            long now = NativeBridge.nativeNowNs();
            if (now > end) throw new GateFailure("RUN_DEADLINE");
            if (now - lastOutput > NO_OUTPUT_NS) throw new GateFailure(staged == Metrics.COUNT ?
                "NO_DECODER_EOS" : "DECODER_OUTPUT_TIMEOUT");
            if (anchor > 0 && staged < Metrics.COUNT) pace(Metrics.startNs(anchor, staged + 1));
            int next = staged + 1;
            if (!inputEos) {
                long enter = System.nanoTime();
                int index = codec.dequeueInputBuffer(8000);
                addDecodeWait(next, enter);
                if (index >= 0) {
                    ByteBuffer bytes = codec.getInputBuffer(index);
                    if (bytes == null) throw new GateFailure("CODEC_INPUT_NULL");
                    bytes.clear();
                    int n = extractor.readSampleData(bytes, 0);
                    if (n < 0) {
                        if (inputCount != Metrics.COUNT) throw new GateFailure("COMPRESSED_COUNT");
                        codec.queueInputBuffer(index, 0, 0, 0, MediaCodec.BUFFER_FLAG_END_OF_STREAM);
                        inputEos = true;
                    } else {
                        if (++inputCount > Metrics.COUNT ||
                            (extractor.getSampleFlags() & MediaExtractor.SAMPLE_FLAG_ENCRYPTED) != 0) {
                            throw new GateFailure("COMPRESSED_OVERFLOW_OR_DRM");
                        }
                        Metrics.validPts(inputCount, extractor.getSampleTime());
                        codec.queueInputBuffer(index, 0, n, extractor.getSampleTime(), 0);
                        extractor.advance();
                    }
                }
            }
            long enter = System.nanoTime();
            int index = codec.dequeueOutputBuffer(info, 12000);
            addDecodeWait(next, enter);
            if (index == MediaCodec.INFO_OUTPUT_FORMAT_CHANGED) {
                checkColor(codec.getOutputFormat(), false);
                continue;
            }
            if (index < 0) continue;
            lastOutput = NativeBridge.nativeNowNs();
            realEos = (info.flags & MediaCodec.BUFFER_FLAG_END_OF_STREAM) != 0;
            boolean frame = (info.flags & MediaCodec.BUFFER_FLAG_CODEC_CONFIG) == 0 && (!realEos || info.size > 0);
            try {
                if (frame) {
                    if (next > Metrics.COUNT) throw new GateFailure("EXTRA_DECODED_FRAME");
                    Metrics.validPts(next, info.presentationTimeUs);
                    try (Image image = codec.getOutputImage(index)) {
                        stage(image, next, info.presentationTimeUs);
                    }
                    staged = next;
                }
            } finally {
                codec.releaseOutputBuffer(index, false);
            }
            if (frame && staged < Metrics.COUNT) {
                if (realEos) throw new GateFailure("EARLY_DECODER_EOS");
                commit(staged, false);
                lastOutput = NativeBridge.nativeNowNs();
            }
        }
        if (!inputEos || inputCount != Metrics.COUNT || staged != Metrics.COUNT) {
            throw new GateFailure("DECODED_EOS_COUNT");
        }
        commit(Metrics.COUNT, true);
        if (committed != Metrics.COUNT || anchor <= 0) throw new GateFailure("PRESENTED_COUNT");
    }

    private void addDecodeWait(int ordinal, long enter) {
        if (ordinal <= Metrics.COUNT) decodeWaitNs[ordinal - 1] += Math.max(0, System.nanoTime() - enter);
    }

    private void stage(Image image, int ordinal, long pts) throws GateFailure {
        if (image == null) throw new GateFailure("OUTPUT_IMAGE_NULL");
        if (image.getFormat() != ImageFormat.YCBCR_P010) throw new GateFailure("OUTPUT_IMAGE_NOT_P010");
        Rect crop = image.getCropRect();
        Image.Plane[] plane = image.getPlanes();
        if (crop == null || crop.left != 0 || crop.top != 0 || crop.width() != Metrics.WIDTH ||
            crop.height() != Metrics.HEIGHT || plane.length != 3) throw new GateFailure("OUTPUT_P010_LAYOUT");
        ByteBuffer[] buffers = new ByteBuffer[3];
        int[] strides = new int[6];
        for (int i = 0; i < plane.length; i++) {
            ByteBuffer raw = plane[i].getBuffer();
            if (raw == null || !raw.isDirect()) throw new GateFailure("OUTPUT_P010_BUFFER");
            buffers[i] = raw.slice();
            strides[i * 2] = plane[i].getRowStride();
            strides[i * 2 + 1] = plane[i].getPixelStride();
        }
        byte[] expected = ordinal <= Metrics.PRECHECK ? witness.digests[ordinal - 1] : null;
        checkCode("NATIVE_STAGE", NativeBridge.nativeStage(epoch, ordinal, pts, image.getFormat(),
            image.getWidth(), image.getHeight(), crop.left, crop.top, crop.right, crop.bottom,
            buffers[0], buffers[1], buffers[2], strides, expected));
    }

    private void commit(int ordinal, boolean exactEos) throws Exception {
        ensureAlive();
        long deadline = ordinal <= Metrics.PRECHECK ? 0 : Metrics.dueNs(anchor, ordinal);
        checkCode("NATIVE_COMMIT", NativeBridge.nativeCommit(epoch, ordinal, exactEos, deadline));
        committed++;
        if (ordinal <= Metrics.PRECHECK) {
            captureOnce(ordinal);
            if (ordinal == Metrics.PRECHECK) anchor = Math.addExact(NativeBridge.nativeNowNs(), 16_666_667L);
        }
    }

    private void pace(long next) throws GateFailure {
        while (true) {
            ensureAlive();
            long remaining = next - NativeBridge.nativeNowNs();
            if (remaining <= 0) return;
            // No dropping/ord rebase when late; this only paces between consecutive pictures.
            LockSupport.parkNanos(Math.min(6_000_000L, remaining));
        }
    }

    private void captureOnce(int ordinal) throws Exception {
        SystemClock.sleep(275); // settlement is outside the measured region
        ensureAlive();
        Bitmap picture = Bitmap.createBitmap(Metrics.VIEW_W, Metrics.VIEW_H, Bitmap.Config.ARGB_8888,
            true, ColorSpace.get(ColorSpace.Named.SRGB));
        CountDownLatch callback = new CountDownLatch(1);
        AtomicInteger owner = new AtomicInteger();
        AtomicInteger status = new AtomicInteger(Integer.MIN_VALUE);
        try {
            PixelCopy.request(display, picture, value -> {
                status.set(value);
                if (owner.getAndSet(1) == 2) picture.recycle();
                callback.countDown();
            }, copyHandler);
        } catch (RuntimeException e) {
            picture.recycle();
            throw e;
        }
        boolean done;
        try {
            done = callback.await(1500, TimeUnit.MILLISECONDS);
        } catch (InterruptedException interrupted) {
            if (owner.getAndSet(2) == 1) picture.recycle();
            Thread.currentThread().interrupt();
            throw interrupted;
        }
        if (!done) {
            if (owner.getAndSet(2) == 1) picture.recycle();
            throw new GateFailure("PIXELCOPY_TIMEOUT");
        }
        try {
            if (status.get() != PixelCopy.SUCCESS) throw new GateFailure("PIXELCOPY_STATUS " + status.get());
            witness.compare(picture, ordinal);
        } finally {
            picture.recycle();
        }
    }

    private long[] feedback() throws GateFailure {
        ensureAlive();
        long limit = Math.addExact(NativeBridge.nativeNowNs(), 200_000_000L);
        long[] stats;
        do {
            stats = NativeBridge.nativeStats(epoch);
            if (stats == null || stats.length < 8 || stats[4] == 0 || stats[5] == Metrics.COUNT) break;
            ensureAlive();
            if (NativeBridge.nativeNowNs() >= limit) break;
            SystemClock.sleep(10);
        } while (true);
        return stats;
    }

    private void ensureAlive() throws GateFailure {
        if (cancelled.get() || Thread.currentThread().isInterrupted() || !display.isValid()) {
            throw new GateFailure("SURFACE_CANCELLED");
        }
    }

    private static void checkCode(String phase, int code) throws GateFailure {
        if (code != 0) {
            String reason = code == -77 ? "VULKAN_UNSUPPORTED" : code == -5 ? "P010_OR_PTS_REJECTED" :
                code == -6 ? "EOS_REJECTED" : code == -4 ? "ORDINAL_REJECTED" :
                code == -3 ? "STALE_EPOCH" : "NATIVE_FAILED";
            throw new GateFailure(phase + " " + reason + " rc=" + code);
        }
    }
}
