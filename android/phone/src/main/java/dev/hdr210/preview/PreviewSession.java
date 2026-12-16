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
import android.os.PowerManager;
import android.os.SystemClock;
import android.view.Surface;
import dev.hdr210.phone.BuildConfig;

import java.nio.ByteBuffer;
import java.util.concurrent.atomic.AtomicBoolean;
import java.util.concurrent.atomic.AtomicLong;

import static dev.hdr210.preview.PreviewPolicy.*;

/** One worker, one Surface, no Android UI reference in native state. A canceled epoch is never reopened. */
final class PreviewSession {
    enum End { EOS, LIMIT, CANCELLED, FAILED }
    static final class Result {
        final PreviewOutput.Mode mode;
        final End end;
        final String code;
        final int submitted;
        final long ptsUs;
        final boolean cleanup;
        final int pauses, thermalBefore, thermalAfter;
        final long wallNs, activeNs, pausedNs, decodeActiveNs, setupNs, firstSubmitNs, commitSpanNs;
        final JavaTiming.Stat[] javaTiming;
        final NativeTiming nativeTiming;
        final HdrOutputDiagnostic hdrDiagnostic;
        final ControllerPhases controllerPhases;
        Result(PreviewOutput.Mode mode, End end, String code, int submitted, long ptsUs, boolean cleanup, int pauses,
                int thermalBefore, int thermalAfter, long wallNs, long activeNs, long pausedNs,
                long decodeActiveNs, long setupNs, long firstSubmitNs, long commitSpanNs,
                JavaTiming.Stat[] javaTiming, NativeTiming nativeTiming) {
            this(mode,end,code,submitted,ptsUs,cleanup,pauses,thermalBefore,thermalAfter,wallNs,activeNs,
                pausedNs,decodeActiveNs,setupNs,firstSubmitNs,commitSpanNs,javaTiming,nativeTiming,
                HdrOutputDiagnostic.unavailable("NOT_STARTED","not_read"));
        }
        Result(PreviewOutput.Mode mode, End end, String code, int submitted, long ptsUs, boolean cleanup, int pauses,
                int thermalBefore, int thermalAfter, long wallNs, long activeNs, long pausedNs,
                long decodeActiveNs, long setupNs, long firstSubmitNs, long commitSpanNs,
                JavaTiming.Stat[] javaTiming, NativeTiming nativeTiming, HdrOutputDiagnostic hdrDiagnostic) {
            this(mode,end,code,submitted,ptsUs,cleanup,pauses,thermalBefore,thermalAfter,wallNs,activeNs,
                pausedNs,decodeActiveNs,setupNs,firstSubmitNs,commitSpanNs,javaTiming,nativeTiming,
                hdrDiagnostic,ControllerPhases.disabled());
        }
        Result(PreviewOutput.Mode mode, End end, String code, int submitted, long ptsUs, boolean cleanup, int pauses,
                int thermalBefore, int thermalAfter, long wallNs, long activeNs, long pausedNs,
                long decodeActiveNs, long setupNs, long firstSubmitNs, long commitSpanNs,
                JavaTiming.Stat[] javaTiming, NativeTiming nativeTiming, HdrOutputDiagnostic hdrDiagnostic,
                ControllerPhases controllerPhases) {
            this.mode = mode;
            this.end = end;
            this.code = code;
            this.submitted = submitted;
            this.ptsUs = ptsUs;
            this.cleanup = cleanup;
            this.pauses = pauses;
            this.thermalBefore = thermalBefore;
            this.thermalAfter = thermalAfter;
            this.wallNs = wallNs;
            this.activeNs = activeNs;
            this.pausedNs = pausedNs;
            this.decodeActiveNs = decodeActiveNs;
            this.setupNs = setupNs;
            this.firstSubmitNs = firstSubmitNs;
            this.commitSpanNs = commitSpanNs;
            this.javaTiming = javaTiming;
            this.nativeTiming = nativeTiming;
            this.hdrDiagnostic = hdrDiagnostic;
            this.controllerPhases = controllerPhases;
        }
    }

    interface Listener {
        void progress(int submitted, long mediaElapsedUs);
        void pauseChanged();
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
    private final PreviewOutput.Lease output;
    private final long epoch = SEQUENCE.incrementAndGet();
    private final PauseGate gate = new PauseGate(SystemClock::elapsedRealtimeNanos, canceled);
    private final Cadence cadence = new Cadence();
    private final JavaTiming timing = new JavaTiming();
    // Reuse arrays but never retain an Image-owned buffer past nativeStage.
    private final ByteBuffer[] buffers = new ByteBuffer[3];
    private final int[] strides = new int[6];
    private int submitted, packets;
    private long firstPts = -1, prevPts = -1;
    private boolean inputEos;
    private String pqOperation="NOT_STARTED";

    private PreviewSession(Context context, Uri uri, Surface surface, PreviewOutput.Lease output, Listener callbacks) {
        this.context = context.getApplicationContext();
        this.uri = uri;
        this.surface = surface;
        this.output = output;
        this.callbacks = callbacks;
    }

    @RequiresApi(33)
    static PreviewSession start(Context context, Uri uri, Surface surface, PreviewOutput.Lease lease, Listener callback) throws Failure {
        if (surface == null || !surface.isValid() || lease == null || !lease.valid()) throw new Failure("SURFACE_LOST");
        if (!LIVE.compareAndSet(false, true)) throw new Failure("ENGINE_BUSY");
        try {
            PreviewSession session = new PreviewSession(context, uri, surface, lease, callback);
            new Thread(session::run, "hdr210-preview").start();
            return session;
        } catch (RuntimeException | Error failure) {
            LIVE.set(false);
            throw failure;
        }
    }

    PauseGate.State pauseState() { return gate.state(); }
    long activeNs() { return gate.activeNs(); }
    long wallNs() { return gate.wallNs(); }
    void togglePause() { gate.toggle(); }

    void cancel() {
        if (!gate.cancel()) return;
        // A DocumentsProvider may make cancellation a binder call. Never wait on the UI thread.
        new Thread(() -> { try { signal.cancel(); } catch (RuntimeException ignored) {} },
                "hdr210-preview-cancel").start();
    }

    void invalidateOutput(String reason) {
        output.invalidate(reason);
        cancel();
    }

    private void alive() throws Failure {
        final String invalid = output.reason();
        if (invalid != null) throw new Failure(invalid);
        if (canceled.get()) throw new Failure("CANCELLED");
        if (!surface.isValid()) throw new Failure("SURFACE_LOST");
        if (gate.activeNs() >= MAX_ACTIVE_MS*1_000_000L) throw new Failure("WALL_TIMEOUT");
    }

    @RequiresApi(33)
    private void run() {
        PreviewSource input = null;
        PreviewBundle engine = null;
        MediaCodec decoder = null;
        boolean nativeStarted = false, codecStarted = false, clean = true;
        End end = End.FAILED;
        String code = "ENGINE_FAILURE";
        int thermalBefore = thermal(), thermalAfter = -1;
        long setupNs = -1, decodeStart = -1, decodeActive = -1;
        NativeTiming nativeTiming = NativeTiming.unavailable("not_read");
        ControllerPhases phases=ControllerPhases.disabled();
        boolean phasesEnabled=false;
        try {
            alive();
            input = PreviewSource.open(context, uri, signal);
            alive();
            input.requireDecoder();
            engine = PreviewBundle.open(context, canceled, output.mode);
            try {
                if (output.mode.isPq()) {
                    if (!NativeHdrPreview.tryLoad()) throw new Failure("NATIVE_LOAD");
                } else NativePreview.load();
            } catch (LinkageError e) { throw new Failure("NATIVE_LOAD"); }
            decoder = MediaCodec.createByCodecName(PreviewSource.VENDOR_CODEC);
            decoder.configure(input.format, null, null, 0); // Vulkan exclusively owns the display Surface.
            decoder.start();
            codecStarted = true;
            alive();
            final String assets = engine.directory.getAbsolutePath();
            if (output.mode.isPq()) pqOperation="START";
            renderRc("START", output.mode.isPq()
                    ? NativeHdrPreview.nativeStart(surface, assets, epoch, output.valid())
                    : NativePreview.nativeStart(surface, assets, epoch));
            nativeStarted = true;
            if (BuildConfig.HDR210_CONTROLLER_PHASES && !output.mode.isPq()) {
                try {
                    phasesEnabled=NativePreview.nativeEnableControllerPhases(epoch);
                    phases=ControllerPhases.unavailable(phasesEnabled?"not_read":"not_armed");
                } catch (RuntimeException | LinkageError ignored) {
                    phases=ControllerPhases.unavailable("unsupported");
                }
            }
            setupNs = gate.wallNs();
            decodeStart = gate.activeNs();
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
            if (decodeStart >= 0) decodeActive = Math.max(0,gate.activeNs()-decodeStart);
            thermalAfter = thermal();
            if (nativeStarted) {
                // A successful prefix limit is measurable but never fabricates nativeFinish/EOS.
                if (output.mode.isPq()) nativeTiming = NativeTiming.unavailable("pq_android_display_feedback_not_measured");
                else if (submitted > 0 && !canceled.get() && surface.isValid()) {
                    nativeTiming = snapshot();
                    if (phasesEnabled && (end==End.EOS || end==End.LIMIT)) phases=phaseSnapshot();
                }
                try {
                    clean = (output.mode.isPq() ? NativeHdrPreview.nativeStop(epoch) : NativePreview.nativeStop(epoch)) == 0;
                }
                catch (RuntimeException | LinkageError e) { clean = false; }
            }
            HdrOutputDiagnostic hdrDiagnostic=HdrOutputDiagnostic.unavailable(pqOperation,"not_read");
            final boolean attemptedPq=output.mode.isPq() && !pqOperation.equals("NOT_STARTED");
            if (attemptedPq) {
                try { hdrDiagnostic=HdrOutputDiagnostic.parse(pqOperation,NativeHdrPreview.nativeOutputDiagnostic(epoch)); }
                catch (UnsatisfiedLinkError old) { hdrDiagnostic=HdrOutputDiagnostic.unavailable(pqOperation,"older_library"); }
                catch (RuntimeException | LinkageError bad) { hdrDiagnostic=HdrOutputDiagnostic.unavailable(pqOperation,"snapshot_failed"); }
                if (!nativeStarted) clean &= hdrDiagnostic.safeCleanup(); // old ABI never proved early native cleanup
            }
            if (decoder != null) {
                if (codecStarted) try { decoder.stop(); } catch (RuntimeException e) { clean = false; }
                try { decoder.release(); } catch (RuntimeException e) { clean = false; }
            }
            if (input != null) try { input.close(); } catch (Exception e) { clean = false; }
            if (engine != null) try { engine.close(); } catch (Exception e) { clean = false; }
            LIVE.set(false);
            final String invalid = output.reason();
            End resultEnd = !clean || invalid != null ? End.FAILED : canceled.get() ? End.CANCELLED : end;
            final boolean keepPqFailure=attemptedPq && end==End.FAILED && !canceled.get();
            String resultCode = !clean && !keepPqFailure ? "NATIVE_CLEANUP"
                    : invalid != null ? invalid : canceled.get() ? "CANCELLED" : code;
            Result result = new Result(output.mode, resultEnd, resultCode, submitted, elapsedUs(), clean, gate.count(),
                    thermalBefore, thermalAfter, gate.wallNs(), gate.activeNs(), gate.pausedNs(),
                    decodeActive, setupNs, timing.firstCommitWallNs(), timing.commitSpanNs(), timing.finish(),
                    nativeTiming,hdrDiagnostic,phases);
            main.post(() -> callbacks.ended(result));
        }
    }

    @RequiresApi(33)
    private End decode(MediaCodec codec, PreviewSource source) throws Failure {
        MediaCodec.BufferInfo info = new MediaCodec.BufferInfo();
        long lastOutput = gate.activeNs();
        for (;;) {
            gate.boundary(() -> output.valid() && surface.isValid(), () -> main.post(callbacks::pauseChanged));
            alive();
            if (gate.activeNs() - lastOutput > STALL_MS*1_000_000L) throw new Failure("NO_OUTPUT");
            if (!inputEos) queue(codec, source.extractor);
            long pollAt = SystemClock.elapsedRealtimeNanos();
            int ix = codec.dequeueOutputBuffer(info, 12_000);
            timing.add(JavaTiming.OUTPUT_WAIT, SystemClock.elapsedRealtimeNanos()-pollAt);
            if (ix == MediaCodec.INFO_OUTPUT_FORMAT_CHANGED) {
                PreviewSource.color(codec.getOutputFormat(), false);
                continue;
            }
            if (ix < 0) continue;
            lastOutput = gate.activeNs();
            boolean eos = (info.flags & MediaCodec.BUFFER_FLAG_END_OF_STREAM) != 0;
            boolean frame = (info.flags & MediaCodec.BUFFER_FLAG_CODEC_CONFIG) == 0 && (!eos || info.size > 0);
            long pts = info.presentationTimeUs;
            long interval = 0;
            boolean limit = false;
            long stageAt = SystemClock.elapsedRealtimeNanos();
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
                long commitAt = SystemClock.elapsedRealtimeNanos();
                timing.add(JavaTiming.STAGE, commitAt-stageAt);
                alive();
                if (output.mode.isPq()) pqOperation="COMMIT";
                renderRc("COMMIT", output.mode.isPq()
                        ? NativeHdrPreview.nativeCommit(epoch, submitted+1, interval, output.valid())
                        : NativePreview.nativeCommit(epoch, submitted+1, interval));
                timing.add(JavaTiming.COMMIT, SystemClock.elapsedRealtimeNanos()-commitAt);
                prevPts = pts;
                if (submitted == 0) firstPts = pts;
                final int each = ++submitted;
                timing.committed(each,gate.wallNs(),gate.activeNs());
                if (each == 1 || each % 6 == 0) {
                    long elapsed = elapsedUs();
                    main.post(() -> { if (!canceled.get()) callbacks.progress(each, elapsed); });
                }
                // Native execution is not decoder wait time and the preview is deliberately unpaced.
                lastOutput = gate.activeNs();
            }
            if (eos) {
                alive();
                if (!inputEos || submitted == 0) throw new Failure("EMPTY_VIDEO");
                if (output.mode.isPq()) pqOperation="FINISH";
                renderRc("FINISH", output.mode.isPq() ? NativeHdrPreview.nativeFinish(epoch, submitted)
                        : NativePreview.nativeFinish(epoch, submitted));
                return End.EOS;
            }
        }
    }

    @RequiresApi(33)
    private void queue(MediaCodec codec, MediaExtractor extractor) throws Failure {
        long pollAt = SystemClock.elapsedRealtimeNanos();
        int index = codec.dequeueInputBuffer(8_000);
        timing.add(JavaTiming.INPUT_WAIT,SystemClock.elapsedRealtimeNanos()-pollAt);
        if (index < 0) return;
        long readAt = SystemClock.elapsedRealtimeNanos();
        if (extractor.getSampleTrackIndex() < 0) {
            codec.queueInputBuffer(index, 0, 0, 0, MediaCodec.BUFFER_FLAG_END_OF_STREAM);
            inputEos = true;
            timing.add(JavaTiming.READ_QUEUE,SystemClock.elapsedRealtimeNanos()-readAt);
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
        timing.add(JavaTiming.READ_QUEUE,SystemClock.elapsedRealtimeNanos()-readAt);
    }

    @RequiresApi(33)
    private void stage(Image image, int ordinal, long pts) throws Failure {
        if (image == null || image.getFormat() != ImageFormat.YCBCR_P010) throw new Failure("P010_OUTPUT");
        Rect crop = image.getCropRect();
        if (crop == null || crop.left != 0 || crop.top != 0 || crop.width() != WIDTH || crop.height() != HEIGHT
                || crop.right > image.getWidth() || crop.bottom > image.getHeight()) throw new Failure("P010_OUTPUT");
        Image.Plane[] planes = image.getPlanes();
        if (planes == null || planes.length != 3) throw new Failure("P010_PLANES");
        try {
            for (int i = 0; i < planes.length; i++) {
                ByteBuffer raw = planes[i].getBuffer();
                int pixel = planes[i].getPixelStride(), row = planes[i].getRowStride();
                if (raw == null || !raw.isDirect() || pixel != (i == 0 ? 2 : 4)) throw new Failure("P010_PLANES");
                plane(row, pixel, i == 0 ? WIDTH : WIDTH/2, i == 0 ? HEIGHT : HEIGHT/2, raw.remaining());
                buffers[i] = raw.slice();
                strides[i*2] = row;
                strides[i*2+1] = pixel;
            }
            if (output.mode.isPq()) pqOperation="STAGE";
            final int rc = output.mode.isPq()
                    ? NativeHdrPreview.nativeStage(epoch, ordinal, pts, image.getFormat(), image.getWidth(),
                        image.getHeight(), crop.left, crop.top, crop.right, crop.bottom, buffers[0], buffers[1], buffers[2], strides)
                    : NativePreview.nativeStage(epoch, ordinal, pts, image.getFormat(), image.getWidth(),
                        image.getHeight(), crop.left, crop.top, crop.right, crop.bottom, buffers[0], buffers[1], buffers[2], strides);
            renderRc("STAGE",rc);
        } finally {
            java.util.Arrays.fill(buffers, null);
        }
    }

    private void renderRc(String phase, int value) throws Failure {
        if (output.mode.isPq() && value == NativeHdrPreview.UNSUPPORTED) throw new Failure("HDR_OUTPUT_UNSUPPORTED");
        PreviewPolicy.rc(phase,value);
    }

    private NativeTiming snapshot() {
        try { return NativeTiming.from(NativePreview.nativeMetrics(epoch),submitted,firstPts,prevPts); }
        catch (UnsatisfiedLinkError absent) { return NativeTiming.unavailable("older_library"); }
        catch (RuntimeException | LinkageError bad) { return NativeTiming.unavailable("snapshot_failed"); }
    }

    private ControllerPhases phaseSnapshot() {
        try { return ControllerPhases.from(NativePreview.nativeControllerPhases(epoch),submitted,firstPts,prevPts); }
        catch (RuntimeException | LinkageError unavailable) { return ControllerPhases.unavailable("snapshot_failed"); }
    }

    @RequiresApi(29)
    private int thermal() {
        try {
            PowerManager manager = context.getSystemService(PowerManager.class);
            return manager != null ? manager.getCurrentThermalStatus() : -1;
        } catch (RuntimeException absent) { return -1; }
    }

    private long elapsedUs() { return cadence.elapsedAt(prevPts); }
}
