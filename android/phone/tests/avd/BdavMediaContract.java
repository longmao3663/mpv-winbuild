package dev.hdr210.phone;

import android.net.Uri;
import androidx.media3.common.C;
import androidx.media3.common.DataReader;
import androidx.media3.common.Format;
import androidx.media3.common.MimeTypes;
import androidx.media3.common.util.ParsableByteArray;
import androidx.media3.datasource.DataSource;
import androidx.media3.datasource.DataSpec;
import androidx.media3.datasource.TransferListener;
import androidx.media3.exoplayer.source.BundledExtractorsAdapter;
import androidx.media3.exoplayer.source.UnrecognizedInputFormatException;
import androidx.media3.extractor.*;
import androidx.media3.extractor.ts.TsPayloadReader;
import java.io.*;
import java.security.MessageDigest;
import java.util.*;

/**
 * Runs the APK's actual Media3 adapter on ART with a seekable local input, not a decoder.
 * Input: unencrypted AVC + interleaved TrueHD/AC-3 BDAV, optional SHA256 of demuxed AC-3.
 */
public final class BdavMediaContract {
    private static final Uri URI = Uri.parse("content://sample/no-extension");
    private static void require(boolean pass, String why) {
        if (!pass) throw new AssertionError(why);
    }
    private static String hex(byte[] bytes) {
        StringBuilder sb = new StringBuilder();
        for (byte b : bytes) sb.append(String.format(Locale.ROOT, "%02x", b & 255));
        return sb.toString();
    }
    private static final class Local implements DataSource {
        final String file;
        RandomAccessFile in;
        Local(String path) { file = path; }
        public long open(DataSpec s) throws IOException {
            in = new RandomAccessFile(file, "r");
            in.seek(s.position);
            return in.length() - s.position;
        }
        public Uri getUri() { return URI; }
        public int read(byte[] b, int p, int n) throws IOException { return in.read(b,p,n); }
        public void addTransferListener(TransferListener l) {}
        public void close() throws IOException { if (in != null) in.close(); }
    }

    private static final class Output implements ExtractorOutput {
        SeekMap map;
        final Sink video = new Sink(), audio = new Sink();
        @Override public void endTracks() {}
        @Override public void seekMap(SeekMap m) { map = m; }
        @Override public TrackOutput track(int id, int type) {
            if (type == C.TRACK_TYPE_VIDEO) return video;
            if (type == C.TRACK_TYPE_AUDIO) return audio;
            return new Sink();
        }
    }

    private static final class Sink implements TrackOutput {
        Format format;
        final MessageDigest sha;
        int samples, keys;
        long firstUs, lastUs;
        Sink() {
            try { sha = MessageDigest.getInstance("SHA-256"); }
            catch (Exception e) { throw new AssertionError(e); }
        }
        @Override public void format(Format f) { format = f; }
        @Override public int sampleData(DataReader reader, int n, boolean eof, int part) throws IOException {
            byte[] data = new byte[Math.min(4096,n)];
            int got = reader.read(data, 0, data.length);
            if (got > 0) sha.update(data,0,got);
            return got;
        }
        @Override public void sampleData(ParsableByteArray b, int n, int part) {
            sha.update(b.getData(), b.getPosition(), n);
            b.skipBytes(n);
        }
        @Override public void sampleMetadata(long time, int flags, int n, int offset, CryptoData crypto) {
            if (samples++ == 0) firstUs = time;
            lastUs = time;
            if ((flags & C.BUFFER_FLAG_KEY_FRAME) != 0) keys++;
        }
    }

    static void fragments() throws Exception {
        final ByteArrayOutputStream data = new ByteArrayOutputStream();
        TsPayloadReader sink = new TsPayloadReader() {
            @Override public void init(androidx.media3.common.util.TimestampAdjuster adj, ExtractorOutput output,
                    TrackIdGenerator generator) {}
            @Override public void seek() {}
            @Override public void consume(ParsableByteArray b, int flags) {
                int n = b.bytesLeft();
                data.write(b.getData(), b.getPosition(), n);
                b.skipBytes(n);
            }
        };
        BdavMedia.Companion reader = new BdavMedia.Companion(sink);
        byte[] header = {0, 0, 1, (byte) 0xfd, 6, 11, (byte) 0x84, (byte) 0x81, 8,
                0x21, (byte) 0x93, 0x17, (byte) 0xd7, (byte) 0x81, 1, (byte) 0x81, 0x76, 11, 0x77, 5};
        byte[] lossless = header.clone();
        lossless[16] = 0x72;
        for (int i = 1; i < header.length; i++) {
            data.reset();
            reader.consume(new ParsableByteArray(lossless), 1);
            reader.consume(new ParsableByteArray(Arrays.copyOf(header,i)), 1);
            reader.consume(new ParsableByteArray(Arrays.copyOfRange(header,i,header.length)), 0);
            reader.seek();
            reader.consume(new ParsableByteArray(header), 0);
            require(Arrays.equals(header, data.toByteArray()), "fragment " + i);
        }
        System.out.println("PASS split PES headers, false lossless sync and seek reset");
    }

    private static void open(BundledExtractorsAdapter adapter, DataSource source, Output out, long pos)
            throws Exception {
        long length = source.open(new DataSpec.Builder().setUri(URI).setPosition(pos).build());
        adapter.init(source, URI, Collections.emptyMap(), pos, pos+length, out);
    }

    public static void main(String[] args) throws Exception {
        fragments();
        Local raw = new Local(args[0]);
        BundledExtractorsAdapter baseline = new BundledExtractorsAdapter(new DefaultExtractorsFactory());
        try {
            open(baseline,raw,new Output(),0);
            throw new AssertionError("unexpected raw match");
        } catch (UnrecognizedInputFormatException expected) {
            System.out.println("REPRO raw Media3 default rejected BDAV: " + expected.getClass().getSimpleName());
        } finally { baseline.release(); raw.close(); }

        BdavMedia media = new BdavMedia(URI, () -> new Local(args[0]));
        DataSource source = media.createDataSource();
        Output out = new Output();
        PositionHolder h = new PositionHolder();
        BundledExtractorsAdapter adapter = new BundledExtractorsAdapter(media);
        try {
            open(adapter, source, out, 0);
            for (int i=0;;i++) {
                require(i < 12_000_000, "loop bound");
                int status = adapter.read(h);
                if (status == Extractor.RESULT_END_OF_INPUT) break;
                if (status == Extractor.RESULT_SEEK) {
                    source.close();
                    open(adapter, source, out, h.position);
                }
            }
            Sink a = out.audio, v = out.video;
            String hash = hex(a.sha.digest());
            System.out.println("Video=" + v.format + " samples=" + v.samples + " keyframes=" + v.keys
                    + " PTS=" + v.firstUs + ".." + v.lastUs);
            System.out.println("Audio=" + a.format + " samples=" + a.samples + " PTS=" + a.firstUs + ".."
                    + a.lastUs + " SHA-256=" + hash);
            System.out.println("Seekable=" + out.map.isSeekable() + " durationUs=" + out.map.getDurationUs());
            require(v.samples > 0 && v.keys > 0 && MimeTypes.VIDEO_H264.equals(v.format.sampleMimeType)
                    && v.format.width == 1920 && v.format.height == 1080, "video");
            require(a.samples > 0 && MimeTypes.AUDIO_AC3.equals(a.format.sampleMimeType)
                    && a.format.channelCount == 6 && a.format.sampleRate == 48000, "audio");
            if (args.length > 1) require(hash.equals(args[1]), "AC-3 differs");
            require(out.map.isSeekable() && out.map.getDurationUs() > 0, "duration");
            long time = out.map.getDurationUs() / 2;
            long start = out.map.getSeekPoints(time).first.position;
            adapter.seek(start, time);
            source.close();
            open(adapter, source, out, start);
            int frames = v.samples, audio = a.samples;
            for (int i=0; i < 100_000 && (v.samples == frames || a.samples == audio); i++) {
                int status = adapter.read(h);
                if (status == Extractor.RESULT_END_OF_INPUT) break;
                if (status == Extractor.RESULT_SEEK) {
                    source.close();
                    open(adapter, source, out, h.position);
                }
            }
            System.out.println("Midpoint request=" + time + " video=" + v.lastUs + " audio=" + a.lastUs);
            require(v.samples > frames && a.samples > audio, "midpoint audio/video recovery");
            require(Math.abs(v.lastUs - time) < 2_000_000 && Math.abs(a.lastUs - time) < 2_000_000, "seek tolerance");
            System.out.println("PASS actual Media3 demux and midpoint seek; no decoder or panel claim");
        } finally {
            source.close();
            adapter.release();
        }
    }
}
