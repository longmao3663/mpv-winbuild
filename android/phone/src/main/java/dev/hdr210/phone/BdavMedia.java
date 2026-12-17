package dev.hdr210.phone;

import android.content.Context;
import android.net.Uri;
import android.util.SparseArray;

import androidx.annotation.OptIn;
import androidx.media3.common.C;
import androidx.media3.common.MimeTypes;
import androidx.media3.common.ParserException;
import androidx.media3.common.util.ParsableByteArray;
import androidx.media3.common.util.TimestampAdjuster;
import androidx.media3.common.util.UnstableApi;
import androidx.media3.datasource.DataSource;
import androidx.media3.datasource.DataSpec;
import androidx.media3.datasource.DefaultDataSource;
import androidx.media3.datasource.TransferListener;
import androidx.media3.exoplayer.source.DefaultMediaSourceFactory;
import androidx.media3.extractor.DefaultExtractorsFactory;
import androidx.media3.extractor.Extractor;
import androidx.media3.extractor.ExtractorOutput;
import androidx.media3.extractor.ExtractorsFactory;
import androidx.media3.extractor.text.DefaultSubtitleParserFactory;
import androidx.media3.extractor.text.SubtitleParser;
import androidx.media3.extractor.ts.Ac3Reader;
import androidx.media3.extractor.ts.DefaultTsPayloadReaderFactory;
import androidx.media3.extractor.ts.PesReader;
import androidx.media3.extractor.ts.TsExtractor;
import androidx.media3.extractor.ts.TsPayloadReader;

import java.io.IOException;
import java.util.List;
import java.util.Map;

/** Per-player, per-content-URI adapter. Assets and external subtitles stay on Media3 defaults. */
@OptIn(markerClass = UnstableApi.class)
final class BdavMedia implements DataSource.Factory, ExtractorsFactory {
    private final Uri selected;
    private final DataSource.Factory upstream;
    private final DefaultExtractorsFactory normal = new DefaultExtractorsFactory();
    private volatile Boolean detected;

    private SessionReport report;

    static DefaultMediaSourceFactory create(Context context, Uri uri, SessionReport report) {
        BdavMedia media = new BdavMedia(uri, new DefaultDataSource.Factory(context));
        media.report = report;
        return new DefaultMediaSourceFactory(media, media);
    }

    BdavMedia(Uri selected, DataSource.Factory upstream) {
        this.selected = selected;
        this.upstream = upstream;
    }

    @Override public DataSource createDataSource() {
        return new Source(upstream.createDataSource());
    }

    @Override public Extractor[] createExtractors() { return normal.createExtractors(); }

    @Override public Extractor[] createExtractors(Uri uri, Map<String, List<String>> headers) {
        if (!selected.equals(uri) || !Boolean.TRUE.equals(detected)) {
            return normal.createExtractors(uri, headers);
        }
        // Sparse PCRs on high bitrate discs often exceed Media3's default 600 packets.
        TsExtractor ts = new TsExtractor(TsExtractor.MODE_SINGLE_PMT, 0,
                new DefaultSubtitleParserFactory(), new TimestampAdjuster(0),
                new Payloads(), 8192 * TsExtractor.TS_PACKET_SIZE);
        return new Extractor[]{ts};
    }

    @Override public ExtractorsFactory setSubtitleParserFactory(SubtitleParser.Factory factory) {
        normal.setSubtitleParserFactory(factory);
        return this;
    }

    @Override public ExtractorsFactory experimentalSetTextTrackTranscodingEnabled(boolean enabled) {
        normal.experimentalSetTextTrackTranscodingEnabled(enabled);
        return this;
    }

    @Override public ExtractorsFactory experimentalSetCodecsToParseWithinGopSampleDependencies(int codecs) {
        normal.experimentalSetCodecsToParseWithinGopSampleDependencies(codecs);
        return this;
    }

    private final class Source implements DataSource {
        private final DataSource raw;
        private final BdavStream stream;
        private long remaining;
        private boolean adapted;

        Source(DataSource raw) {
            this.raw = raw;
            stream = new BdavStream(raw::read);
        }

        @Override public long open(DataSpec spec) throws IOException {
            adapted = selected.equals(spec.uri) && "content".equals(spec.uri.getScheme());
            if (!adapted) return raw.open(spec);
            long physicalStart = 0, available;
            if (detected == null) {
                available = raw.open(spec.buildUpon().setPosition(0).setLength(C.LENGTH_UNSET).build());
                detected = stream.probe();
                if (report != null) report.bdav = detected;
                if (spec.position == 0) return remaining = size(spec, 0, available);
                raw.close();
            }
            if (Boolean.TRUE.equals(detected)) physicalStart = BdavStream.physical(spec.position);
            else physicalStart = spec.position;
            stream.reset(Boolean.TRUE.equals(detected), physicalStart);
            available = raw.open(spec.buildUpon().setPosition(physicalStart).setLength(C.LENGTH_UNSET).build());
            return remaining = size(spec, physicalStart, available);
        }

        private long size(DataSpec spec, long start, long available) throws IOException {
            if (spec.length != C.LENGTH_UNSET) return spec.length;
            if (!Boolean.TRUE.equals(detected) || available == C.LENGTH_UNSET) return available;
            if (available > Long.MAX_VALUE - start) throw new IOException("Invalid content size");
            return BdavStream.logical(start + available) - spec.position;
        }

        @Override public int read(byte[] dst, int offset, int length) throws IOException {
            if (!adapted) return raw.read(dst, offset, length);
            if (length == 0) return 0;
            if (remaining == 0) return C.RESULT_END_OF_INPUT;
            int n = stream.read(dst, offset, remaining == C.LENGTH_UNSET
                    ? length : (int) Math.min(length, remaining));
            if (n > 0 && remaining != C.LENGTH_UNSET) remaining -= n;
            return n;
        }

        @Override public void addTransferListener(TransferListener listener) { raw.addTransferListener(listener); }
        @Override public Uri getUri() { return raw.getUri(); }
        @Override public Map<String, List<String>> getResponseHeaders() { return raw.getResponseHeaders(); }
        @Override public void close() throws IOException { raw.close(); }
    }

    static final class Payloads implements TsPayloadReader.Factory {
        private final DefaultTsPayloadReaderFactory normal = new DefaultTsPayloadReaderFactory();

        @Override public SparseArray<TsPayloadReader> createInitialPayloadReaders() {
            return normal.createInitialPayloadReaders();
        }

        @Override public TsPayloadReader createPayloadReader(int type, TsPayloadReader.EsInfo info) {
            if (type == 0x83 && BdavPes.registeredAc3(info.descriptorBytes)) {
                return new Companion(new PesReader(new Ac3Reader(
                        info.language, info.getRoleFlags(), MimeTypes.VIDEO_MP2T)));
            }
            return normal.createPayloadReader(type, info);
        }
    }

    // A TrueHD PID interleaves 0x72 (lossless) and 0x76 (AC-3) PES. Keep the original
    // PES header/PTS and all AC-3 continuation packets. Never hand 0x72 data to Ac3Reader.
    static final class Companion implements TsPayloadReader {
        private final TsPayloadReader ac3;
        private final byte[] prefix = new byte[BdavPes.MAX_PREFIX];
        private final ParsableByteArray replay = new ParsableByteArray(prefix);
        private int filled, startFlags;
        private boolean pending, forward;

        Companion(TsPayloadReader ac3) { this.ac3 = ac3; }

        @Override public void init(TimestampAdjuster adjuster, ExtractorOutput out, TrackIdGenerator ids) {
            ac3.init(adjuster, out, ids);
        }

        @Override public void seek() {
            pending = forward = false;
            filled = 0;
            ac3.seek();
        }

        @Override public void consume(ParsableByteArray data, int flags) throws ParserException {
            if ((flags & FLAG_PAYLOAD_UNIT_START_INDICATOR) != 0) {
                pending = true;
                forward = false;
                startFlags = flags;
                filled = 0;
            }
            while (pending && data.bytesLeft() > 0) {
                int needed = filled < 9 ? 9 : BdavPes.prefixLength(prefix);
                int count = Math.min(data.bytesLeft(), needed - filled);
                data.readBytes(prefix, filled, count);
                filled += count;
                if (filled < 9 || filled < BdavPes.prefixLength(prefix)) continue;
                pending = false;
                forward = BdavPes.companion(prefix, filled);
                if (forward) {
                    replay.reset(prefix, filled);
                    ac3.consume(replay, startFlags);
                }
            }
            if (forward && data.bytesLeft() > 0) {
                ac3.consume(data, flags & ~FLAG_PAYLOAD_UNIT_START_INDICATOR);
            } else {
                data.setPosition(data.limit());
            }
        }
    }
}
