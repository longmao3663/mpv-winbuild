package dev.hdr210.hardwarebridge;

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
import android.os.Build;
import android.os.Handler;
import android.os.HandlerThread;
import android.os.SystemClock;
import android.util.Log;
import android.view.PixelCopy;
import android.view.Surface;

import java.io.DataInputStream;
import java.io.File;
import java.io.FileInputStream;
import java.nio.ByteBuffer;
import java.util.Arrays;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.atomic.AtomicBoolean;
import java.util.concurrent.atomic.AtomicInteger;

final class Runner {
    private static final String TAG = ProbeActivity.TAG;
    private static final String MIME = MediaFormat.MIMETYPE_VIDEO_HEVC;
    private static final int COLOR = MediaCodecInfo.CodecCapabilities.COLOR_FormatYUVP010;
    private final File assets;
    private final Surface surface;
    private final long epoch;
    private final AtomicBoolean cancelled;
    private final boolean synthetic, forceUnorm;
    private final String preferred;
    private HandlerThread copyThread;
    private Handler pixelHandler;
    private Witness reference;
    private int staged, presented;
    private boolean codecEos;
    private String actualCodec = "none";

    Runner(File assets, Surface surface, long epoch, AtomicBoolean cancelled, boolean synthetic,
           boolean forceUnorm, String preferred) {
        this.assets = assets;
        this.surface = surface;
        this.epoch = epoch;
        this.cancelled = cancelled;
        this.synthetic = synthetic;
        this.forceUnorm = forceUnorm;
        this.preferred = preferred;
    }

    String run() {
        boolean nativeActive = false;
        boolean decoderStarted = false;
        MediaExtractor extractor = null;
        MediaCodec codec = null;
        String status = "FAILED";
        String cleanup = "ok";
        String step = "verify";
        Log.i(TAG, "G6_BEGIN epoch=" + epoch + " origin=" + originName() + " sdk=" + Build.VERSION.SDK_INT);
        try {
            checkLive();
            if (!synthetic && Build.VERSION.SDK_INT < 33) throw new Failure("UNSUPPORTED_API");
            if (synthetic && (Build.SUPPORTED_ABIS.length == 0 ||
                !"x86_64".equals(Build.SUPPORTED_ABIS[0]))) throw new Failure("SYNTHETIC_X86_ONLY");
            reference = new Witness(assets, synthetic);
            if (!synthetic) {
                step = "extractor";
                extractor = new MediaExtractor();
                extractor.setDataSource(reference.input.getAbsolutePath());
                MediaFormat source = selectTrack(extractor);
                checkMetadata(source, true);
                Log.i(TAG, "G6_INPUT epoch=" + epoch + " mime=" + MIME + " visible=1920x640 fps=24000/1001 " +
                    "standard=bt2020 transfer=pq range=limited");
                step = "candidate";
                source.setInteger(MediaFormat.KEY_COLOR_FORMAT, COLOR);
                MediaCodecInfo chosen = chooseCodec(source);
                actualCodec = chosen.getName();
                Log.i(TAG, "G6_CODEC epoch=" + epoch + " selected=" + actualCodec + " hardware=true vendor=true " +
                    "color54=true output_surface=null");
                step = "decoder_configure";
                codec = MediaCodec.createByCodecName(actualCodec);
                if (!codec.getName().equals(actualCodec)) throw new Failure("CODEC_NAME_CHANGED");
                codec.configure(source, null, null, 0);
                step = "decoder_start";
                codec.start();
                decoderStarted = true;
            }
            checkLive();
            step = "native_start";
            int rc = NativeBridge.nativeStart(surface, synthetic ? 2 : 1, assets.getAbsolutePath(), epoch, forceUnorm);
            Log.i(TAG, "G6_NATIVE_START epoch=" + epoch + " origin=" + originName() + " rc=" + rc);
            if (rc != 0) throw new Failure(rc == -77 ? "VULKAN_WSI_UNSUPPORTED" : "NATIVE_START rc=" + rc);
            nativeActive = true;
            copyThread = new HandlerThread("g6-pixelcopy");
            copyThread.start();
            pixelHandler = new Handler(copyThread.getLooper());
            if (synthetic) {
                int stale = NativeBridge.nativeCommit(epoch - 1, 1, false);
                int unpaired = NativeBridge.nativeCommit(epoch, 1, false);
                Log.i(TAG, "G6_GUARDS epoch=" + epoch + " stale=" + stale + " commit_without_stage=" + unpaired);
                if (stale != -3 || unpaired != -4) throw new Failure("NATIVE_GUARD");
                step = "synthetic";
                runSynthetic();
            } else {
                step = "decode";
                runCodec(codec, extractor);
            }
            checkLive();
            if (staged != Witness.N || presented != Witness.N || (!synthetic && !codecEos)) {
                throw new Failure("FINAL_CARDINALITY_OR_EOS");
            }
            status = synthetic ? "SYNTHETIC_JNI_PASS" : "VENDOR_CODEC_SURFACE_PASS";
        } catch (Failure e) {
            status = e.getMessage().split(" ", 2)[0];
            Log.w(TAG, "G6_GATE epoch=" + epoch + " step=" + step + " detail=" + e.getMessage());
        } catch (Exception | LinkageError e) {
            status = e instanceof MediaCodec.CodecException ? "CODEC_ERROR" : "RUNTIME_ERROR";
            String detail = e instanceof MediaCodec.CodecException
                ? ((MediaCodec.CodecException)e).getDiagnosticInfo() : e.getClass().getSimpleName();
            Log.w(TAG, "G6_GATE epoch=" + epoch + " step=" + step + " detail=" + detail);
        } finally {
            if (nativeActive) {
                int stop = NativeBridge.nativeStop(epoch);
                Log.i(TAG, "G6_NATIVE_STOP epoch=" + epoch + " rc=" + stop);
                // -3 can follow the native terminal -5/-6 rejection, which already retired that epoch.
                if (stop != 0 && !(stop == -3 && (status.equals("STAGE_REJECTED") ||
                    status.equals("EOS_REJECTED")))) cleanup = "failed";
            }
            if (codec != null) {
                if (decoderStarted) {
                    try { codec.stop(); } catch (Exception e) { cleanup = cleanupFailure("decoder_stop", e); }
                }
                try { codec.release(); } catch (Exception e) { cleanup = cleanupFailure("decoder_release", e); }
            }
            if (extractor != null) {
                try { extractor.release(); } catch (Exception e) { cleanup = cleanupFailure("extractor", e); }
            }
            if (copyThread != null) {
                copyThread.quitSafely();
                try {
                    copyThread.join(1500);
                    if (copyThread.isAlive()) cleanup = "failed";
                } catch (InterruptedException e) {
                    Thread.currentThread().interrupt();
                    cleanup = cleanupFailure("pixelcopy_thread", e);
                }
            }
        }
        if (!cleanup.equals("ok") && status.endsWith("_PASS")) status = "CLEANUP_FAILED";
        String summary = "G6_RUN_RESULT epoch=" + epoch + " origin=" + originName() + " status=" + status +
            " codec=" + actualCodec + " staged=" + staged + " presented=" + presented +
            " codec_eos=" + codecEos + " cleanup=" + cleanup;
        Log.i(TAG, summary);
        return status;
    }

    private static String cleanupFailure(String at, Exception e) {
        Log.e(TAG, "G6_CLEANUP_FAILURE stage=" + at + " error=" + e.getClass().getSimpleName());
        return "failed";
    }

    private String originName() { return synthetic ? "synthetic_planes" : "vendor_mediacodec"; }

    private static MediaFormat selectTrack(MediaExtractor extractor) throws Failure {
        if (extractor.getTrackCount() != 1) throw new Failure("INPUT_TRACK_COUNT");
        MediaFormat format = extractor.getTrackFormat(0);
        if (!MIME.equals(format.getString(MediaFormat.KEY_MIME)) ||
            format.getInteger(MediaFormat.KEY_WIDTH) != Witness.W ||
            format.getInteger(MediaFormat.KEY_HEIGHT) != Witness.H) throw new Failure("INPUT_FORMAT");
        if (extractor.getDrmInitData() != null) throw new Failure("ENCRYPTED_INPUT");
        extractor.selectTrack(0);
        return format;
    }

    private static void checkMetadata(MediaFormat format, boolean require) throws Failure {
        expect(format, MediaFormat.KEY_COLOR_STANDARD, MediaFormat.COLOR_STANDARD_BT2020, require);
        expect(format, MediaFormat.KEY_COLOR_TRANSFER, MediaFormat.COLOR_TRANSFER_ST2084, require);
        expect(format, MediaFormat.KEY_COLOR_RANGE, MediaFormat.COLOR_RANGE_LIMITED, require);
        if (!require) expect(format, MediaFormat.KEY_COLOR_FORMAT, COLOR, false);
    }

    private static void expect(MediaFormat format, String key, int value, boolean require) throws Failure {
        if (format.containsKey(key)) {
            if (format.getInteger(key) != value) throw new Failure("CONTRARY_COLOR_METADATA key=" + key);
        } else if (require) {
            throw new Failure("MISSING_HDR10_METADATA key=" + key);
        }
    }

    private MediaCodecInfo chooseCodec(MediaFormat format) throws Failure {
        for (MediaCodecInfo info : new MediaCodecList(MediaCodecList.REGULAR_CODECS).getCodecInfos()) {
            if (info.isEncoder() || info.isAlias()) continue;
            MediaCodecInfo.CodecCapabilities caps;
            try { caps = info.getCapabilitiesForType(MIME); }
            catch (IllegalArgumentException noHevc) { continue; }
            boolean vendor = info.isVendor() && info.isHardwareAccelerated() && !info.isSoftwareOnly();
            boolean main10 = Arrays.stream(caps.profileLevels).anyMatch(p ->
                p.profile == MediaCodecInfo.CodecProfileLevel.HEVCProfileMain10 ||
                p.profile == MediaCodecInfo.CodecProfileLevel.HEVCProfileMain10HDR10 ||
                p.profile == MediaCodecInfo.CodecProfileLevel.HEVCProfileMain10HDR10Plus);
            boolean depth = Arrays.stream(caps.colorFormats).anyMatch(value -> value == COLOR);
            boolean supported = caps.isFormatSupported(format);
            boolean selected = vendor && main10 && depth && supported &&
                (preferred == null || preferred.equals(info.getName()));
            Log.i(TAG, "G6_CANDIDATE epoch=" + epoch + " name=" + info.getName() + " vendor_hardware=" + vendor +
                " main10=" + main10 + " color54=" + depth + " format=" + supported + " eligible=" + selected);
            if (selected) return info;
        }
        throw new Failure("NO_VENDOR_MAIN10_P010");
    }

    private void runCodec(MediaCodec codec, MediaExtractor extractor) throws Exception {
        MediaCodec.BufferInfo metadata = new MediaCodec.BufferInfo();
        boolean inputEos = false;
        int inputFrames = 0;
        long deadline = SystemClock.elapsedRealtime() + 20000;
        while (!codecEos) {
            checkLive();
            if (SystemClock.elapsedRealtime() > deadline) {
                throw new Failure(staged == Witness.N ? "DECODER_EOS_TIMEOUT" : "DECODER_OUTPUT_TIMEOUT");
            }
            if (!inputEos) {
                int input = codec.dequeueInputBuffer(10000);
                if (input >= 0) {
                    ByteBuffer buffer = codec.getInputBuffer(input);
                    if (buffer == null) throw new Failure("CODEC_INPUT_NULL");
                    buffer.clear();
                    int bytes = extractor.readSampleData(buffer, 0);
                    if (bytes < 0) {
                        if (inputFrames != Witness.N) throw new Failure("COMPRESSED_FRAME_COUNT");
                        codec.queueInputBuffer(input, 0, 0, 0, MediaCodec.BUFFER_FLAG_END_OF_STREAM);
                        inputEos = true;
                    } else {
                        if ((extractor.getSampleFlags() & MediaExtractor.SAMPLE_FLAG_ENCRYPTED) != 0) {
                            throw new Failure("ENCRYPTED_INPUT");
                        }
                        if (++inputFrames > Witness.N) throw new Failure("COMPRESSED_FRAME_COUNT");
                        codec.queueInputBuffer(input, 0, bytes, extractor.getSampleTime(), 0);
                        extractor.advance();
                    }
                }
            }
            int output = codec.dequeueOutputBuffer(metadata, 10000);
            if (output == MediaCodec.INFO_OUTPUT_FORMAT_CHANGED) {
                MediaFormat actual = codec.getOutputFormat();
                checkMetadata(actual, false);
                Log.i(TAG, "G6_CODEC_OUTPUT epoch=" + epoch + " format=" + actual);
                continue;
            }
            if (output < 0) continue;
            boolean config = (metadata.flags & MediaCodec.BUFFER_FLAG_CODEC_CONFIG) != 0;
            codecEos = (metadata.flags & MediaCodec.BUFFER_FLAG_END_OF_STREAM) != 0;
            boolean sample = !config && (!codecEos || metadata.size > 0);
            try {
                if (sample) {
                    int ordinal = staged + 1;
                    if (ordinal > Witness.N) throw new Failure("EXTRA_DECODED_FRAME");
                    try (Image image = codec.getOutputImage(output)) {
                        stageImage(image, ordinal, metadata.presentationTimeUs);
                    }
                    staged++;
                }
            } finally {
                codec.releaseOutputBuffer(output, false);
            }
            if (sample) {
                Log.i(TAG, "G6_LEASE_RELEASED epoch=" + epoch + " ordinal=" + staged + " source=MediaCodec_Image");
                if (staged < Witness.N) {
                    if (codecEos) throw new Failure("EARLY_DECODER_EOS");
                    commit(staged, false);
                }
            }
        }
        if (!inputEos || staged != Witness.N) throw new Failure("WRONG_DECODER_EOS");
        Log.i(TAG, "G6_CODEC_DRAIN epoch=" + epoch + " exact_frames=" + staged + " eof=1 no_extra=1");
        commit(Witness.N, true);
    }

    private void stageImage(Image image, int ordinal, long pts) throws Exception {
        if (image == null) throw new Failure("NULL_OUTPUT_IMAGE");
        if (image.getFormat() != ImageFormat.YCBCR_P010) throw new Failure("WRONG_OUTPUT_IMAGE_FORMAT");
        Rect crop = image.getCropRect();
        Image.Plane[] planes = image.getPlanes();
        if (crop == null || crop.left != 0 || crop.top != 0 || crop.width() != Witness.W ||
            crop.height() != Witness.H || planes.length != 3) throw new Failure("WRONG_OUTPUT_IMAGE_LAYOUT");
        ByteBuffer[] sliced = new ByteBuffer[3];
        int[] strides = new int[6];
        for (int i = 0; i < sliced.length; i++) {
            ByteBuffer raw = planes[i].getBuffer();
            if (raw == null || !raw.isDirect()) throw new Failure("OUTPUT_PLANE_NOT_DIRECT");
            sliced[i] = raw.slice();
            strides[i * 2] = planes[i].getRowStride();
            strides[i * 2 + 1] = planes[i].getPixelStride();
        }
        stage(ordinal, pts, image.getFormat(), image.getWidth(), image.getHeight(), crop,
            sliced[0], sliced[1], sliced[2], strides);
    }

    private void runSynthetic() throws Exception {
        byte[] raw = new byte[Witness.FRAME_SIZE];
        ByteBuffer scratch = ByteBuffer.allocateDirect(Witness.FRAME_SIZE);
        try (DataInputStream in = new DataInputStream(new FileInputStream(reference.input))) {
            for (int i = 1; i <= Witness.N; i++) {
                checkLive();
                in.readFully(raw);
                scratch.clear();
                scratch.put(raw).flip();
                int endY = Witness.W * Witness.H * 2;
                stage(i, reference.pts[i - 1], ImageFormat.YCBCR_P010, Witness.W, Witness.H,
                    new Rect(0, 0, Witness.W, Witness.H),
                    slice(scratch, 0, endY), slice(scratch, endY, Witness.FRAME_SIZE),
                    slice(scratch, endY + 2, Witness.FRAME_SIZE),
                    new int[] {Witness.W * 2, 2, Witness.W * 2, 4, Witness.W * 2, 4});
                staged++;
                if (i == Witness.N) {
                    if (in.read() != -1) throw new Failure("SYNTHETIC_TRAILING_DATA");
                    Log.i(TAG, "G6_SYNTHETIC_BOUNDARY epoch=" + epoch + " frames=3 not_codec_eos=1");
                }
                commit(i, i == Witness.N);
            }
        }
    }

    private static ByteBuffer slice(ByteBuffer buffer, int from, int to) {
        ByteBuffer view = buffer.duplicate();
        view.position(from);
        view.limit(to);
        return view.slice();
    }

    private void stage(int ordinal, long pts, int format, int w, int h, Rect crop,
                       ByteBuffer y, ByteBuffer u, ByteBuffer v, int[] strides) throws Failure {
        checkLive();
        int rc = NativeBridge.nativeStage(epoch, ordinal, pts, format, w, h,
            crop.left, crop.top, crop.right, crop.bottom, y, u, v, strides, reference.frameSha[ordinal - 1]);
        Log.i(TAG, "G6_NATIVE_STAGE epoch=" + epoch + " ordinal=" + ordinal + " pts_us=" + pts +
            " image_format=" + format + " extent=" + w + "x" + h + " rc=" + rc +
            " planes=" + strides[0] + ":" + strides[1] + ":" + y.capacity() + "/" +
            strides[2] + ":" + strides[3] + ":" + u.capacity() + "/" +
            strides[4] + ":" + strides[5] + ":" + v.capacity());
        if (rc != 0) throw new Failure((rc == -5 ? "STAGE_REJECTED" : "NATIVE_STAGE_FAILED") + " rc=" + rc);
    }

    private void commit(int ordinal, boolean eos) throws Exception {
        checkLive();
        int rc = NativeBridge.nativeCommit(epoch, ordinal, eos);
        Log.i(TAG, "G6_NATIVE_COMMIT epoch=" + epoch + " ordinal=" + ordinal + " terminal=" + eos + " rc=" + rc);
        if (rc != 0) throw new Failure((rc == -6 ? "EOS_REJECTED" : "NATIVE_COMMIT_FAILED") + " rc=" + rc);
        presented++;
        capture(ordinal);
    }

    private void capture(int ordinal) throws Exception {
        // GPU commit returns before the compositor necessarily displays the new image.
        SystemClock.sleep(275);
        for (int attempt = 0; attempt < 4; attempt++) {
            checkLive();
            Bitmap bitmap = Bitmap.createBitmap(Witness.OUT_W, Witness.OUT_H, Bitmap.Config.ARGB_8888,
                true, ColorSpace.get(ColorSpace.Named.SRGB));
            CountDownLatch completed = new CountDownLatch(1);
            AtomicInteger result = new AtomicInteger(Integer.MIN_VALUE);
            AtomicBoolean abandoned = new AtomicBoolean();
            try {
                PixelCopy.request(surface, bitmap, status -> {
                    result.set(status);
                    if (abandoned.get()) bitmap.recycle();
                    completed.countDown();
                }, pixelHandler);
            } catch (RuntimeException e) {
                bitmap.recycle();
                throw e;
            }
            if (!completed.await(1400, TimeUnit.MILLISECONDS)) {
                abandoned.set(true);
                if (completed.getCount() == 0) bitmap.recycle();
                throw new Failure("PIXELCOPY_CALLBACK_TIMEOUT");
            }
            try {
                if (result.get() == PixelCopy.SUCCESS) {
                    String match = reference.checkPixels(bitmap, ordinal);
                    Log.i(TAG, "G6_CAPTURE epoch=" + epoch + " ordinal=" + ordinal + " samples=36 " + match);
                    return;
                }
                if (result.get() != PixelCopy.ERROR_SOURCE_NO_DATA && result.get() != PixelCopy.ERROR_TIMEOUT) {
                    throw new Failure("PIXELCOPY_ERROR rc=" + result.get());
                }
            } finally {
                bitmap.recycle();
            }
            SystemClock.sleep(170);
        }
        throw new Failure("PIXELCOPY_NO_STABLE_FRAME");
    }

    private void checkLive() throws Failure {
        if (cancelled.get() || !surface.isValid()) throw new Failure("SURFACE_CANCELLED");
    }
}
