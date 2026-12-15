package dev.hdr210.tvt2;

import android.content.res.AssetFileDescriptor;
import android.content.res.AssetManager;
import android.graphics.ImageFormat;
import android.hardware.HardwareBuffer;
import android.media.Image;
import android.media.ImageReader;
import android.media.MediaCodec;
import android.media.MediaCodecInfo;
import android.media.MediaCodecList;
import android.media.MediaExtractor;
import android.media.MediaFormat;
import android.os.Build;
import android.os.Handler;
import android.os.HandlerThread;
import android.os.SystemClock;
import android.util.Log;
import android.view.Surface;

import java.nio.ByteBuffer;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Comparator;
import java.util.concurrent.atomic.AtomicBoolean;
import java.util.concurrent.atomic.AtomicInteger;
import java.util.concurrent.atomic.AtomicLong;

final class DecoderProbe {
    private static final String TAG = ProbeActivity.TAG;
    private static final String SDR = "fixtures/sdr-avc.mp4";
    private static final int P010 = MediaCodecInfo.CodecCapabilities.COLOR_FormatYUVP010;
    private static final long LIMIT_MS = 20000;
    private static final long IO_TIMEOUT_US = 12000;

    enum Mode {
        SDR_SURFACE("surface-sdr", false, false, false),
        MAIN10_SURFACE("surface-main10", true, false, false),
        DIRECT_P010("direct-p010", true, true, false),
        READER_P010("reader-p010", true, false, true);

        final String id;
        final boolean main10, direct, reader;
        Mode(String id, boolean main10, boolean direct, boolean reader) {
            this.id = id;
            this.main10 = main10;
            this.direct = direct;
            this.reader = reader;
        }

        static Mode find(String value) {
            for (Mode mode : values()) if (mode.id.equals(value)) return mode;
            return null;
        }
    }

    private final AssetManager assets;
    private final Surface display;
    private final AtomicBoolean cancelled;
    private final String preferred;
    private final Mode mode;
    private final AtomicInteger rendered = new AtomicInteger();
    private final AtomicLong lastRenderedPts = new AtomicLong(Long.MIN_VALUE);
    private final AtomicBoolean invalidRenderOrder = new AtomicBoolean();
    private int decoded, checked, readerSubmitted;
    private long firstDecodedPts = Long.MIN_VALUE, lastDecodedPts = Long.MIN_VALUE;
    private boolean eos;

    DecoderProbe(AssetManager assets, Surface display, AtomicBoolean cancelled, String preferred, Mode mode) {
        this.assets = assets;
        this.display = display;
        this.cancelled = cancelled;
        this.preferred = preferred;
        this.mode = mode;
    }

    String run() {
        MediaCodec codec = null;
        MediaExtractor extractor = null;
        ImageReader reader = null;
        HandlerThread callbacks = null;
        boolean started = false;
        String stage = "startup";
        String status = "FAIL";
        String cleanup = "ok";
        String chosen = "none";
        long startedMs = SystemClock.elapsedRealtime();
        Log.i(TAG, "T2_START mode=" + mode.id + " api=" + Build.VERSION.SDK_INT + " abi=" +
            Arrays.toString(Build.SUPPORTED_ABIS));
        try {
            if (mode.direct && Build.VERSION.SDK_INT < 33) throw new GateFailure("UNSUPPORTED_API");
            stage = "fixture";
            P010Oracle oracle = mode.main10 ? P010Oracle.load(assets) : null;
            extractor = new MediaExtractor();
            try (AssetFileDescriptor source = assets.openFd(mode.main10 ? P010Oracle.MAIN10 : SDR)) {
                extractor.setDataSource(source.getFileDescriptor(), source.getStartOffset(), source.getLength());
            }
            MediaFormat format = selectVideo(extractor);
            String mime = format.getString(MediaFormat.KEY_MIME);
            if (!(mode.main10 ? MediaFormat.MIMETYPE_VIDEO_HEVC : MediaFormat.MIMETYPE_VIDEO_AVC).equals(mime)) {
                throw new GateFailure("FIXTURE_MIME");
            }
            Log.i(TAG, "T2_INPUT format=" + format);
            stage = "candidate";
            MediaCodecInfo candidate = choose(format, mime);
            chosen = candidate.getName();
            Log.i(TAG, "T2_SELECTED mode=" + mode.id + " codec=" + chosen + " hardware=" +
                candidate.isHardwareAccelerated() + " software=" + candidate.isSoftwareOnly());
            stage = "surface";
            Surface output = display;
            if (mode.direct) {
                format.setInteger(MediaFormat.KEY_COLOR_FORMAT, P010);
                output = null;
            } else if (mode.reader) {
                reader = ImageReader.newInstance(oracle.width, oracle.height, ImageFormat.YCBCR_P010,
                    3, HardwareBuffer.USAGE_CPU_READ_OFTEN);
                format.setInteger(MediaFormat.KEY_ALLOW_FRAME_DROP, 0);
                output = reader.getSurface();
            } else if (display == null || !display.isValid()) {
                throw new GateFailure("DISPLAY_SURFACE_INVALID");
            }
            stage = "codec_create";
            codec = MediaCodec.createByCodecName(chosen);
            stage = "codec_configure";
            codec.configure(format, output, null, 0);
            if (!mode.direct && !mode.reader) {
                callbacks = new HandlerThread("t2-frame-callback");
                callbacks.start();
                codec.setOnFrameRenderedListener((c, pts, renderNs) -> {
                    if (pts <= lastRenderedPts.getAndSet(pts)) invalidRenderOrder.set(true);
                    int count = rendered.incrementAndGet();
                    if (count <= 3) {
                        Log.i(TAG, "T2_SURFACE_FRAME mode=" + mode.id + " number=" + count +
                            " pts_us=" + pts + " render_ns=" + renderNs);
                    }
                }, new Handler(callbacks.getLooper()));
            }
            stage = "codec_start";
            codec.start();
            started = true;
            stage = "decode";
            decode(codec, extractor, reader, oracle);
            if (cancelled.get()) throw new GateFailure("CANCELLED");
            status = mode.direct || mode.reader ? "P010_ORACLE_PASS" : "SURFACE_PASS";
        } catch (GateFailure e) {
            String detail = e.getMessage();
            status = detail.split(" ", 2)[0];
            Log.w(TAG, "T2_GATE mode=" + mode.id + " stage=" + stage + " detail=" + detail);
        } catch (Exception e) {
            status = e instanceof MediaCodec.CodecException ? "CODEC_ERROR" : "PROBE_ERROR";
            String diagnostic = e instanceof MediaCodec.CodecException
                ? ((MediaCodec.CodecException)e).getDiagnosticInfo() : e.getClass().getSimpleName();
            Log.w(TAG, "T2_GATE mode=" + mode.id + " stage=" + stage + " detail=" + diagnostic);
        } finally {
            if (codec != null) {
                if (started) {
                    try { codec.stop(); } catch (Exception e) { cleanup = failedCleanup(cleanup, "codec_stop", e); }
                }
                try { codec.release(); } catch (Exception e) { cleanup = failedCleanup(cleanup, "codec_release", e); }
            }
            if (extractor != null) {
                try { extractor.release(); } catch (Exception e) { cleanup = failedCleanup(cleanup, "extractor", e); }
            }
            if (reader != null) {
                try { reader.close(); } catch (Exception e) { cleanup = failedCleanup(cleanup, "reader", e); }
            }
            if (callbacks != null) {
                callbacks.quitSafely();
                try {
                    callbacks.join(1200);
                    if (callbacks.isAlive()) cleanup = "failed";
                } catch (InterruptedException e) {
                    Thread.currentThread().interrupt();
                    cleanup = failedCleanup(cleanup, "callbacks", e);
                }
            }
        }

        if (status.equals("SURFACE_PASS") && invalidRenderOrder.get()) status = "SURFACE_PTS_ORDER";
        if (!cleanup.equals("ok") && status.endsWith("_PASS")) status = "CLEANUP_FAILED";
        String summary = "T2_RESULT mode=" + mode.id + " status=" + status + " codec=" + chosen +
            " decoded=" + decoded + " rendered=" + rendered.get() + " checked=" + checked +
            " eos=" + eos + " cleanup=" + cleanup +
            " first_pts_us=" + (firstDecodedPts == Long.MIN_VALUE ? "none" : firstDecodedPts) +
            " last_pts_us=" + (lastDecodedPts == Long.MIN_VALUE ? "none" : lastDecodedPts) +
            " elapsed_ms=" + (SystemClock.elapsedRealtime() - startedMs);
        Log.i(TAG, summary);
        return summary;
    }

    private static String failedCleanup(String current, String stage, Exception e) {
        Log.w(TAG, "T2_CLEANUP_FAILED stage=" + stage + " error=" + e.getClass().getSimpleName());
        return "failed";
    }

    private static MediaFormat selectVideo(MediaExtractor extractor) throws GateFailure {
        for (int i = 0; i < extractor.getTrackCount(); i++) {
            MediaFormat f = extractor.getTrackFormat(i);
            String mime = f.getString(MediaFormat.KEY_MIME);
            if (mime != null && mime.startsWith("video/")) {
                extractor.selectTrack(i);
                return f;
            }
        }
        throw new GateFailure("FIXTURE_NO_VIDEO");
    }

    private MediaCodecInfo choose(MediaFormat format, String mime) throws GateFailure {
        ArrayList<MediaCodecInfo> available = new ArrayList<>();
        for (MediaCodecInfo info : new MediaCodecList(MediaCodecList.REGULAR_CODECS).getCodecInfos()) {
            if (info.isEncoder() || info.isAlias()) continue;
            try {
                MediaCodecInfo.CodecCapabilities caps = info.getCapabilitiesForType(mime);
                boolean hasMain10 = Arrays.stream(caps.profileLevels).anyMatch(p ->
                    p.profile == MediaCodecInfo.CodecProfileLevel.HEVCProfileMain10 ||
                    p.profile == MediaCodecInfo.CodecProfileLevel.HEVCProfileMain10HDR10 ||
                    p.profile == MediaCodecInfo.CodecProfileLevel.HEVCProfileMain10HDR10Plus);
                boolean hasP010 = Arrays.stream(caps.colorFormats).anyMatch(p -> p == P010);
                boolean formatSupported = caps.isFormatSupported(format);
                boolean vendorHardware = info.isVendor() && info.isHardwareAccelerated() && !info.isSoftwareOnly();
                boolean eligible = (!mode.main10 || (hasMain10 && vendorHardware)) && (!mode.direct || hasP010)
                    && (mode.main10 || formatSupported);
                if (preferred != null && !preferred.equals(info.getName())) eligible = false;
                Log.i(TAG, "T2_CANDIDATE codec=" + info.getName() + " hardware=" + info.isHardwareAccelerated() +
                    " vendor_hardware=" + vendorHardware + " main10=" + hasMain10 + " color54=" + hasP010 + " input_supported=" +
                    formatSupported + " eligible=" + eligible);
                if (eligible) available.add(info);
            } catch (IllegalArgumentException ignored) { /* Decoder does not advertise input MIME. */ }
        }
        if (available.isEmpty()) {
            throw new GateFailure(preferred == null ? "NO_CANDIDATE" : "REQUESTED_CODEC_UNAVAILABLE");
        }
        // Native Main10/target precision probes prefer vendor hardware, while
        // the SDR control is reliable even on a software-decoder-only AVD.
        available.sort(Comparator.comparing((MediaCodecInfo info) ->
            mode.main10 ? !info.isHardwareAccelerated() : !info.isSoftwareOnly()));
        return available.get(0);
    }

    private void decode(MediaCodec codec, MediaExtractor extractor, ImageReader reader,
                        P010Oracle oracle) throws Exception {
        MediaCodec.BufferInfo info = new MediaCodec.BufferInfo();
        boolean inputEnded = false;
        long deadline = SystemClock.elapsedRealtime() + LIMIT_MS;
        long initialNs = 0;
        long initialPts = Long.MIN_VALUE;
        long lastReaderTimestamp = Long.MIN_VALUE;
        boolean precise = mode.direct || mode.reader;
        while (!eos || (mode.reader && checked < readerSubmitted)) {
            ensureRunning(deadline);
            if (!inputEnded) {
                int in = codec.dequeueInputBuffer(IO_TIMEOUT_US);
                if (in >= 0) {
                    ByteBuffer data = codec.getInputBuffer(in);
                    if (data == null) throw new GateFailure("INPUT_BUFFER_NULL");
                    data.clear();
                    int n = extractor.readSampleData(data, 0);
                    if (n < 0) {
                        codec.queueInputBuffer(in, 0, 0, 0L, MediaCodec.BUFFER_FLAG_END_OF_STREAM);
                        inputEnded = true;
                    } else {
                        long pts = extractor.getSampleTime();
                        codec.queueInputBuffer(in, 0, n, pts, 0);
                        extractor.advance();
                    }
                }
            }

            if (!eos) {
                int out = codec.dequeueOutputBuffer(info, IO_TIMEOUT_US);
                if (out == MediaCodec.INFO_OUTPUT_FORMAT_CHANGED) {
                    Log.i(TAG, "T2_OUTPUT format=" + codec.getOutputFormat());
                } else if (out >= 0) {
                    boolean released = false;
                    try {
                        boolean config = (info.flags & MediaCodec.BUFFER_FLAG_CODEC_CONFIG) != 0;
                        eos = (info.flags & MediaCodec.BUFFER_FLAG_END_OF_STREAM) != 0;
                        // Some Surface codecs publish a zero size for typed frames:
                        // only flag a zero-size EOS as non-frame.
                        boolean frame = !config && (!eos || info.size > 0);
                        if (frame) {
                            decoded++;
                            long pts = info.presentationTimeUs;
                            if (firstDecodedPts == Long.MIN_VALUE) firstDecodedPts = pts;
                            if (pts <= lastDecodedPts) throw new GateFailure("DECODED_PTS_ORDER");
                            lastDecodedPts = pts;
                            if (mode.direct) {
                                try (Image image = codec.getOutputImage(out)) {
                                    oracle.verify(image, pts, checked);
                                    checked++;
                                }
                            } else if (mode.reader) {
                                if (readerSubmitted < oracle.frameCount()) {
                                    released = true;
                                    codec.releaseOutputBuffer(out, true);
                                    readerSubmitted++;
                                }
                            } else {
                                if (initialPts == Long.MIN_VALUE) {
                                    initialNs = System.nanoTime() + 40_000_000L;
                                    initialPts = pts;
                                }
                                long scheduledNs = initialNs + (pts - initialPts) * 1000L;
                                while (scheduledNs - System.nanoTime() > 75_000_000L) {
                                    ensureRunning(deadline);
                                    SystemClock.sleep(6);
                                }
                                released = true;
                                codec.releaseOutputBuffer(out, scheduledNs);
                            }
                        }
                    } finally {
                        if (!released) codec.releaseOutputBuffer(out, false);
                    }
                }
            }

            if (mode.reader) {
                Image image;
                while (checked < oracle.frameCount() && (image = acquireNext(reader)) != null) {
                    try (Image acquired = image) {
                        long nano = acquired.getTimestamp();
                        if (nano <= lastReaderTimestamp) throw new GateFailure("READER_PTS_ORDER");
                        lastReaderTimestamp = nano;
                        oracle.verify(acquired, nano / 1000L, checked);
                        checked++;
                    }
                }
                if (eos && checked < readerSubmitted) SystemClock.sleep(4);
            }
            if (precise && checked == oracle.frameCount()) return;
        }
        if (precise) throw new GateFailure("ORACLE_FRAME_COUNT");
        int expectedFrames = mode.main10 ? oracle.totalFrames : 48;
        if (!eos || decoded != expectedFrames) {
            throw new GateFailure("SURFACE_DECODED_COUNT expected=" + expectedFrames + " found=" + decoded);
        }
        long await = Math.min(deadline, SystemClock.elapsedRealtime() + 1600);
        while (rendered.get() < 3 && SystemClock.elapsedRealtime() < await) SystemClock.sleep(8);
        if (!eos || decoded < 3 || rendered.get() < 3) throw new GateFailure("INSUFFICIENT_SURFACE_CALLBACKS");
        if (invalidRenderOrder.get()) throw new GateFailure("SURFACE_PTS_ORDER");
    }

    private static Image acquireNext(ImageReader reader) throws GateFailure {
        try {
            return reader.acquireNextImage();
        } catch (UnsupportedOperationException e) {
            throw new GateFailure("READER_ACTUAL_FORMAT_UNSUPPORTED");
        }
    }

    private void ensureRunning(long deadline) throws GateFailure {
        if (cancelled.get()) throw new GateFailure("CANCELLED");
        if (SystemClock.elapsedRealtime() > deadline) throw new GateFailure("TIMEOUT");
    }
}
