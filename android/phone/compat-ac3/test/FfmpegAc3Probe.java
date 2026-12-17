// Probe the upstream Media3 FFmpeg decoder wrapper and JNI, not a separate decoder.
package androidx.media3.decoder.ffmpeg;

import android.os.SystemClock;
import androidx.media3.common.C;
import androidx.media3.common.Format;
import androidx.media3.common.MimeTypes;
import androidx.media3.decoder.DecoderInputBuffer;
import androidx.media3.decoder.SimpleDecoderOutputBuffer;
import java.io.File;
import java.nio.ByteBuffer;
import java.nio.file.Files;
import java.security.MessageDigest;

public final class FfmpegAc3Probe {
    private static final int FRAME_BYTES = 1536;
    private static final int SAMPLES = 1536;
    private static final int CHANNELS = 6;
    private static final int RATE = 48_000;
    private static final int PCM_BYTES = SAMPLES * CHANNELS * 2;

    private static void require(boolean condition, String reason) {
        if (!condition) throw new IllegalStateException(reason);
    }

    public static void main(String[] args) throws Exception {
        require(args.length == 1, "Need one 48 kHz 6ch 384 kbps AC-3 fixture");
        require(FfmpegLibrary.isAvailable(), "FFmpeg JNI did not load");
        require(FfmpegLibrary.supportsFormat(MimeTypes.AUDIO_AC3), "No AC3 decoder");
        require(!FfmpegLibrary.supportsFormat(MimeTypes.AUDIO_E_AC3), "Unexpected EAC3 decoder");
        require(!FfmpegLibrary.supportsFormat(MimeTypes.AUDIO_TRUEHD), "Unexpected TrueHD decoder");
        require(!FfmpegLibrary.supportsFormat(MimeTypes.AUDIO_AAC), "Unexpected AAC decoder");
        byte[] fixture = Files.readAllBytes(new File(args[0]).toPath());
        require(fixture.length > 0 && fixture.length % FRAME_BYTES == 0, "Unexpected frame size");
        Format input = new Format.Builder().setSampleMimeType(MimeTypes.AUDIO_AC3)
                .setSampleRate(RATE).setChannelCount(CHANNELS).build();
        FfmpegAudioDecoder decoder = new FfmpegAudioDecoder(input, 4, 4, FRAME_BYTES, false);
        MessageDigest hash = MessageDigest.getInstance("SHA-256");
        boolean nonzero = false;
        boolean issuedEos = false, receivedEos = false;
        int offset = 0, frames = 0;
        long start = SystemClock.elapsedRealtime();
        try {
            while (!receivedEos && SystemClock.elapsedRealtime() - start < 5000) {
                DecoderInputBuffer b = issuedEos ? null : decoder.dequeueInputBuffer();
                if (b != null) {
                    b.timeUs = (offset / FRAME_BYTES) * 32_000L;
                    if (offset >= fixture.length) {
                        b.addFlag(C.BUFFER_FLAG_END_OF_STREAM);
                        issuedEos = true;
                    } else {
                        require((fixture[offset] & 0xff) == 0x0b
                                && (fixture[offset+1] & 0xff) == 0x77, "Bad frame sync");
                        b.ensureSpaceForWrite(FRAME_BYTES);
                        b.data.put(fixture, offset, FRAME_BYTES);
                        b.flip();
                        offset += FRAME_BYTES;
                    }
                    decoder.queueInputBuffer(b);
                }
                SimpleDecoderOutputBuffer out = decoder.dequeueOutputBuffer();
                if (out == null) {
                    Thread.sleep(1);
                    continue;
                }
                try {
                    receivedEos = out.isEndOfStream();
                    if (!receivedEos) {
                        require(out.timeUs == frames * 32_000L, "Unexpected output timestamp");
                        ByteBuffer pcm = out.data;
                        require(pcm != null && pcm.remaining() == PCM_BYTES, "Bad PCM block size");
                        for (int i = pcm.position(); i < pcm.limit(); i++) nonzero |= pcm.get(i) != 0;
                        hash.update(pcm);
                        frames++;
                    }
                } finally {
                    out.release();
                }
            }
            require(decoder.getChannelCount() == CHANNELS, "Unexpected PCM channel count");
            require(decoder.getSampleRate() == RATE, "Unexpected PCM rate");
            require(decoder.getEncoding() == C.ENCODING_PCM_16BIT, "Unexpected PCM encoding");
            require(receivedEos && nonzero && frames == fixture.length / FRAME_BYTES, "Incomplete PCM");
            StringBuilder digest = new StringBuilder();
            for (byte b : hash.digest()) digest.append(String.format("%02x", b & 0xff));
            System.out.printf("%s pass: %d frames, %dch @ %d Hz PCM16, %d bytes, EOS, sha256=%s%n",
                    decoder.getName(), frames, CHANNELS, RATE, frames * PCM_BYTES, digest);
        } finally {
            decoder.release();
        }
    }
}
