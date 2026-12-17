import android.media.AudioFormat;
import android.media.MediaCodec;
import android.media.MediaCodecInfo;
import android.media.MediaCodecList;
import android.media.MediaFormat;
import android.os.SystemClock;
import java.io.FileInputStream;
import java.nio.ByteBuffer;

public final class PlatformAc3Probe {
    private static final String AC3 = "audio/ac3";
    // This 48 kHz / 384 kbit/s fixture has 1536-byte frames, each 32 ms.
    private static final int FRAME_BYTES = 1536;
    public static void main(String[] args) throws Exception {
        MediaFormat f = MediaFormat.createAudioFormat(AC3, 48_000, 6);
        MediaCodecList codecs = new MediaCodecList(MediaCodecList.ALL_CODECS);
        String decoder = null;
        int possible = 0, controls = 0;
        for (MediaCodecInfo info : codecs.getCodecInfos()) {
            if (info.isEncoder()) continue;
            for (String mime : info.getSupportedTypes()) {
                if (mime.equalsIgnoreCase("audio/mp4a-latm")) {
                    controls++;
                    System.out.println("aac-control=" + info.getName());
                }
                if (!mime.equalsIgnoreCase(AC3)) continue;
                possible++;
                try {
                    var caps = info.getCapabilitiesForType(mime);
                    System.out.printf("%s ac3 supported=%s hw=%s vendor=%s\n",
                            info.getName(), caps.isFormatSupported(f),
                            info.isHardwareAccelerated(), info.isVendor());
                    if (caps.isFormatSupported(f) && decoder == null) decoder = info.getName();
                } catch (Exception e) {
                    System.out.println("capability query failed " + e.getClass().getSimpleName());
                }
            }
        }
        System.out.printf("aac-control-count=%d ac3-codec-count=%d%n", controls, possible);
        if (controls == 0) throw new IllegalStateException("MediaCodecList not ready: no AAC control");
        if (decoder == null || args.length != 1) return;
        try (FileInputStream in = new FileInputStream(args[0])) {
            byte[] compressed = in.readAllBytes();
            if (compressed.length == 0 || compressed.length % FRAME_BYTES != 0)
                throw new IllegalArgumentException("fixture frame length");
            MediaCodec codec = MediaCodec.createByCodecName(decoder);
            try {
                codec.configure(f, null, null, 0);
                codec.start();
                MediaCodec.BufferInfo out = new MediaCodec.BufferInfo();
                int offset = 0, blocks = 0, bytes = 0, channels = 0, rate = 0;
                boolean inputEos = false, outputEos = false, nonzero = false;
                long last = -1;
                final long deadline = SystemClock.elapsedRealtime() + 5000;
                while (!outputEos && SystemClock.elapsedRealtime() < deadline) {
                    if (!inputEos) {
                        if (offset < compressed.length && ((compressed[offset] & 0xff) != 0x0b
                                || (compressed[offset + 1] & 0xff) != 0x77)) {
                            throw new IllegalArgumentException("fixture frame sync");
                        }
                        int idx = codec.dequeueInputBuffer(1000);
                        if (idx >= 0) {
                            ByteBuffer input = codec.getInputBuffer(idx);
                            input.clear();
                            final long pts = (offset / FRAME_BYTES) * 32_000L;
                            if (offset == compressed.length) {
                                codec.queueInputBuffer(idx, 0, 0, pts, MediaCodec.BUFFER_FLAG_END_OF_STREAM);
                                inputEos = true;
                            } else {
                                input.put(compressed, offset, FRAME_BYTES);
                                codec.queueInputBuffer(idx, 0, FRAME_BYTES, pts, 0);
                                offset += FRAME_BYTES;
                            }
                        }
                    }
                    int idx = codec.dequeueOutputBuffer(out, 1000);
                    if (idx == MediaCodec.INFO_OUTPUT_FORMAT_CHANGED) {
                        MediaFormat fmt = codec.getOutputFormat();
                        channels = fmt.getInteger(MediaFormat.KEY_CHANNEL_COUNT);
                        rate = fmt.getInteger(MediaFormat.KEY_SAMPLE_RATE);
                        System.out.printf("format=%s, %dch @ %d Hz pcm_encoding=%d\n",
                                fmt.getString(MediaFormat.KEY_MIME), channels, rate,
                                fmt.getInteger(MediaFormat.KEY_PCM_ENCODING, AudioFormat.ENCODING_PCM_16BIT));
                    } else if (idx >= 0) {
                        if (out.size > 0) {
                            if (last > out.presentationTimeUs) throw new IllegalStateException("PTS reversed");
                            last = out.presentationTimeUs;
                            ByteBuffer pcm = codec.getOutputBuffer(idx);
                            for (int i = out.offset; i < out.offset + out.size && !nonzero; i++) {
                                nonzero = pcm.get(i) != 0;
                            }
                            bytes += out.size;
                            blocks++;
                        }
                        outputEos = (out.flags & MediaCodec.BUFFER_FLAG_END_OF_STREAM) != 0;
                        codec.releaseOutputBuffer(idx, false);
                    }
                }
                System.out.printf("in-frames=%d out-blocks=%d pcm-bytes=%d nonzero=%s eos=%s\n",
                        offset / FRAME_BYTES, blocks, bytes, nonzero, outputEos);
                if (!outputEos || !nonzero || channels == 0 || rate != 48000)
                    throw new IllegalStateException("AC3 decode not proved");
            } finally {
                codec.release();
            }
        }
    }
}
