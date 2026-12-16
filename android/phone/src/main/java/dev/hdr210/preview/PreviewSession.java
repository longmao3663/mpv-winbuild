package dev.hdr210.preview;

import androidx.annotation.RequiresApi;
import android.content.Context;
import android.graphics.ImageFormat;
import android.graphics.Rect;
import android.media.Image;
import android.media.MediaCodec;
import android.media.MediaExtractor;
import android.net.Uri;
import android.os.CancellationSignal;
import android.os.Handler;
import android.os.Looper;
import android.os.SystemClock;
import android.view.Surface;

import java.nio.ByteBuffer;
import java.util.concurrent.atomic.AtomicBoolean;
import java.util.concurrent.atomic.AtomicLong;

import static dev.hdr210.preview.PreviewPolicy.*;

/** One worker, one Surface, no Android UI reference in native state. A canceled epoch is never reopened. */
final class PreviewSession {
    enum End { EOS, LIMIT, CANCELLED, FAILED }
    static final class Result {
        final End end;
        final String code;
        final int submitted;
        final long ptsUs;
        final boolean cleanup;
        Result(End end, String code, int submitted, long ptsUs, boolean cleanup) {
            this.end = end;
            this.code = code;
            this.submitted = submitted;
            this.ptsUs = ptsUs;
            this.cleanup = cleanup;
        }
    }

    interface Listener {
        void progress(int submitted, long mediaElapsedUs);
        void ended(Result result);
    }

    private static final AtomicLong SEQUENCE = new AtomicLong();
    private static final AtomicBoolean LIVE = new AtomicBoolean();
    private final Handler main = new Handler(Looper.getMainLooper());
    private final AtomicBoolean canceled = new AtomicBoolean();
    private final CancellationSignal signal = new CancellationSignal();
    private final Listener callbacks;
    private final Context context;
    private final Uri uri;
    private final Surface surface;
    private final long epoch = SEQUENCE.incrementAndGet();
    private final long began = SystemClock.elapsedRealtime();
    private final Cadence cadence = new Cadence();
    private int submitted, packets;
    private long prevPts = -1;
    private boolean inputEos;

    private PreviewSession(Context context, Uri uri, Surface surface, Listener callbacks) {
        this.context = context.getApplicationContext();
        this.uri = uri;
        this.surface = surface;
        this.callbacks = callbacks;
    }

    @RequiresApi(33)
    static PreviewSession start(Context context, Uri uri, Surface surface, Listener callback) throws Failure {
        if (surface == null || !surface.isValid()) throw new Failure("SURFACE_LOST");
        if (!LIVE.compareAndSet(false, true)) throw new Failure("ENGINE_BUSY");
        try {
            PreviewSession session = new PreviewSession(context, uri, surface, callback);
            new Thread(session::run, "hdr210-preview").start();
            return session;
        } catch (RuntimeException | Error failure) {
            LIVE.set(false);
            throw failure;
        }
    }

    void cancel() {
        if (!canceled.compareAndSet(false, true)) return;
        // A DocumentsProvider may make cancellation a binder call. Never wait on the UI thread.
        new Thread(() -> { try { signal.cancel(); } catch (RuntimeException ignored) {} },
                "hdr210-preview-cancel").start();
    }

    private void alive() throws Failure {
        if (canceled.get()) throw new Failure("CANCELLED");
        if (!surface.isValid()) throw new Failure("SURFACE_LOST");
        if (SystemClock.elapsedRealtime()-began >= MAX_WALL_MS) throw new Failure("WALL_TIMEOUT");
    }

    @RequiresApi(33)
    private void run() {
        PreviewSource input = null;
        PreviewBundle engine = null;
        MediaCodec decoder = null;
        boolean nativeStarted = false, codecStarted = false, clean = true;
        End end = End.FAILED;
        String code = "ENGINE_FAILURE";
        try {
            alive();
            input = PreviewSource.open(context, uri, signal);
            alive();
            input.requireDecoder();
            engine = PreviewBundle.open(context, canceled);
            try { NativePreview.load(); } catch (LinkageError e) { throw new Failure("NATIVE_LOAD"); }
            decoder = MediaCodec.createByCodecName(PreviewSource.VENDOR_CODEC);
            decoder.configure(input.format, null, null, 0); // Vulkan exclusively owns the display Surface.
            decoder.start();
            codecStarted = true;
            alive();
            rc("START", NativePreview.nativeStart(surface, engine.directory.getAbsolutePath(), epoch));
            nativeStarted = true;
            end = decode(decoder, input);
            code = end.name();
        } catch (Failure bad) {
            code = bad.code;
            if ("CANCELLED".equals(code)) end = End.CANCELLED;
        } catch (java.io.IOException | MediaCodec.CodecException | SecurityException bad) {
            code = "CODEC_FAILURE";
        } catch (RuntimeException | LinkageError bad) {
            code = "ENGINE_FAILURE";
        } finally {
            if (nativeStarted) {
                try { clean = NativePreview.nativeStop(epoch) == 0; }
                catch (RuntimeException | LinkageError e) { clean = false; }
            }
            if (decoder != null) {
                if (codecStarted) try { decoder.stop(); } catch (RuntimeException e) { clean = false; }
                try { decoder.release(); } catch (RuntimeException e) { clean = false; }
            }
            if (input != null) try { input.close(); } catch (Exception e) { clean = false; }
            if (engine != null) try { engine.close(); } catch (Exception e) { clean = false; }
            LIVE.set(false);
            End resultEnd = !clean ? End.FAILED : canceled.get() ? End.CANCELLED : end;
            String resultCode = !clean ? "NATIVE_CLEANUP" : canceled.get() ? "CANCELLED" : code;
            Result result = new Result(resultEnd, resultCode, submitted, elapsedUs(), clean);
            main.post(() -> callbacks.ended(result));
        }
    }

    @RequiresApi(33)
    private End decode(MediaCodec codec, PreviewSource source) throws Failure {
        MediaCodec.BufferInfo info = new MediaCodec.BufferInfo();
        long lastOutput = SystemClock.elapsedRealtime();
        for (;;) {
            alive();
            if (SystemClock.elapsedRealtime() - lastOutput > STALL_MS) throw new Failure("NO_OUTPUT");
            if (!inputEos) queue(codec, source.extractor);
            int ix = codec.dequeueOutputBuffer(info, 12_000);
            if (ix == MediaCodec.INFO_OUTPUT_FORMAT_CHANGED) {
                PreviewSource.color(codec.getOutputFormat(), false);
                continue;
            }
            if (ix < 0) continue;
            lastOutput = SystemClock.elapsedRealtime();
            boolean eos = (info.flags & MediaCodec.BUFFER_FLAG_END_OF_STREAM) != 0;
            boolean frame = (info.flags & MediaCodec.BUFFER_FLAG_CODEC_CONFIG) == 0 && (!eos || info.size > 0);
            long pts = info.presentationTimeUs;
            long interval = 0;
            boolean limit = false;
            try {
                if (frame) {
                    alive();
                    interval = cadence.append(pts, source.nominalUs);
                    limit = cadence.atLimit(pts);
                    if (!limit) {
                        if (submitted >= MAX_RENDERED) throw new Failure("FRAME_LIMIT");
                        try (Image image = codec.getOutputImage(ix)) { stage(image, submitted+1, pts); }
                    }
                }
            } finally {
                codec.releaseOutputBuffer(ix, false);
            }
            if (limit) return End.LIMIT;
            if (frame) {
                alive();
                rc("COMMIT", NativePreview.nativeCommit(epoch, submitted+1, interval));
                prevPts = pts;
                final int each = ++submitted;
                if (each == 1 || each % 6 == 0) {
                    long elapsed = elapsedUs();
                    main.post(() -> { if (!canceled.get()) callbacks.progress(each, elapsed); });
                }
                // Native execution is not decoder wait time and the preview is deliberately unpaced.
                lastOutput = SystemClock.elapsedRealtime();
            }
            if (eos) {
                alive();
                if (!inputEos || submitted == 0) throw new Failure("EMPTY_VIDEO");
                rc("FINISH", NativePreview.nativeFinish(epoch, submitted));
                return End.EOS;
            }
        }
    }

    @RequiresApi(33)
    private void queue(MediaCodec codec, MediaExtractor extractor) throws Failure {
        int index = codec.dequeueInputBuffer(8_000);
        if (index < 0) return;
        if (extractor.getSampleTrackIndex() < 0) {
            codec.queueInputBuffer(index, 0, 0, 0, MediaCodec.BUFFER_FLAG_END_OF_STREAM);
            inputEos = true;
            return;
        }
        if (++packets > MAX_INPUT_AUS) throw new Failure("SAMPLE_LIMIT");
        int flags = extractor.getSampleFlags();
        if ((flags & MediaExtractor.SAMPLE_FLAG_ENCRYPTED) != 0) throw new Failure("DRM");
        if ((flags & MediaExtractor.SAMPLE_FLAG_PARTIAL_FRAME) != 0) throw new Failure("SAMPLE_LIMIT");
        long size = extractor.getSampleSize();
        long pts = extractor.getSampleTime();
        // Encoded packets may reorder PTS (B frames), so monotonicity is checked on decoder output only.
        firstPts(pts);
        ByteBuffer bytes = codec.getInputBuffer(index);
        if (bytes == null || size <= 0 || size > MAX_SAMPLE || size > bytes.capacity()) throw new Failure("SAMPLE_LIMIT");
        bytes.clear();
        int length = extractor.readSampleData(bytes, 0);
        if (length != size) throw new Failure("SAMPLE_LIMIT");
        codec.queueInputBuffer(index, 0, length, pts, 0);
        extractor.advance();
    }

    @RequiresApi(33)
    private void stage(Image image, int ordinal, long pts) throws Failure {
        if (image == null || image.getFormat() != ImageFormat.YCBCR_P010) throw new Failure("P010_OUTPUT");
        Rect crop = image.getCropRect();
        if (crop == null || crop.left != 0 || crop.top != 0 || crop.width() != WIDTH || crop.height() != HEIGHT
                || crop.right > image.getWidth() || crop.bottom > image.getHeight()) throw new Failure("P010_OUTPUT");
        Image.Plane[] planes = image.getPlanes();
        if (planes == null || planes.length != 3) throw new Failure("P010_PLANES");
        ByteBuffer[] buffers = new ByteBuffer[3];
        int[] stride = new int[6];
        for (int i = 0; i < planes.length; i++) {
            ByteBuffer raw = planes[i].getBuffer();
            int pixel = planes[i].getPixelStride(), row = planes[i].getRowStride();
            if (raw == null || !raw.isDirect() || pixel != (i == 0 ? 2 : 4)) throw new Failure("P010_PLANES");
            plane(row, pixel, i == 0 ? WIDTH : WIDTH/2, i == 0 ? HEIGHT : HEIGHT/2, raw.remaining());
            buffers[i] = raw.slice();
            stride[i*2] = row;
            stride[i*2+1] = pixel;
        }
        rc("STAGE", NativePreview.nativeStage(epoch, ordinal, pts, image.getFormat(), image.getWidth(), image.getHeight(),
                crop.left, crop.top, crop.right, crop.bottom, buffers[0], buffers[1], buffers[2], stride));
    }

    private long elapsedUs() { return cadence.elapsedAt(prevPts); }
}
