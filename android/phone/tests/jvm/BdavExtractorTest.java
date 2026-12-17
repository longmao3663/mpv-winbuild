package dev.hdr210.phone;

import static org.junit.Assert.*;
import static org.junit.Assume.assumeTrue;
import android.net.Uri;
import androidx.media3.common.C;
import androidx.media3.datasource.ByteArrayDataSource;
import androidx.media3.datasource.DataSource;
import androidx.media3.datasource.DataSpec;
import androidx.media3.extractor.Extractor;
import androidx.media3.extractor.ts.TsExtractor;
import org.junit.Test;
import org.junit.runner.RunWith;
import org.robolectric.RobolectricTestRunner;
import org.robolectric.annotation.Config;
import java.io.*;
import java.util.*;

@RunWith(RobolectricTestRunner.class)
@Config(sdk=35)
public class BdavExtractorTest {
    private static final Uri MAIN = Uri.parse("content://test/film");
    private static final Uri SIDE = Uri.parse("content://test/sub.srt");

    @Test public void fragmentedPes() throws Exception { BdavMediaContract.fragments(); }

    @Test public void ordinaryAndSidecarsAreBytePreserving() throws Exception {
        byte[] video = new byte[192 * 30];
        new Random(1).nextBytes(video);
        BdavMedia media = new BdavMedia(MAIN, () -> new ByteArrayDataSource(video));
        assertArrayEquals(video, read(media, MAIN, 0, C.LENGTH_UNSET));
        assertTrue(media.createExtractors(MAIN, Collections.emptyMap()).length > 1);
        assertArrayEquals(Arrays.copyOfRange(video, 1023, 1074), read(media, MAIN, 1023, 51));

        byte[] bdav = new byte[192 * 30], ts = new byte[188 * 30];
        new Random(2).nextBytes(bdav);
        for (int i = 0; i < 30; i++) {
            bdav[192*i + 4] = 0x47;
            bdav[192*i + 7] = 0x10;
            System.arraycopy(bdav, 192*i+4, ts, 188*i, 188);
        }
        BdavMedia disc = new BdavMedia(MAIN, () -> new ByteArrayDataSource(bdav));
        // The first open itself is at a non-packet boundary. A separate object serves the sidecar.
        assertArrayEquals(Arrays.copyOfRange(ts, 457, 978), read(disc, MAIN, 457, 521));
        Extractor[] extractors = disc.createExtractors(MAIN, Collections.emptyMap());
        assertEquals(1, extractors.length);
        assertTrue(extractors[0] instanceof TsExtractor);
        assertArrayEquals(bdav, read(disc, SIDE, 0, C.LENGTH_UNSET));
        assertTrue(disc.createExtractors(SIDE, Collections.emptyMap()).length > 1);
        assertArrayEquals(ts, read(disc, MAIN, 0, C.LENGTH_UNSET));
        assertArrayEquals(Arrays.copyOfRange(ts, ts.length-1, ts.length),
                read(disc, MAIN, ts.length-1, C.LENGTH_UNSET));
    }

    private static byte[] read(BdavMedia media, Uri uri, int pos, int length) throws IOException {
        DataSource in = media.createDataSource();
        try {
            long available = in.open(new DataSpec.Builder().setUri(uri)
                    .setPosition(pos).setLength(length).build());
            ByteArrayOutputStream output = new ByteArrayOutputStream();
            byte[] b = new byte[173];
            int count;
            while ((count = in.read(b, 0, b.length)) != C.RESULT_END_OF_INPUT) {
                assertTrue(count > 0);
                output.write(b,0,count);
            }
            assertEquals(available, output.size());
            return output.toByteArray();
        } finally {
            in.close();
        }
    }

    @Test public void suppliedLocalFixture() throws Exception {
        String media = System.getenv("BDAV_SAMPLE");
        assumeTrue("optional local sample not supplied", media != null && !media.isEmpty());
        String sha = System.getenv("BDAV_AC3_SHA256");
        assertTrue("supply AC-3 reference SHA-256", sha != null && sha.matches("[a-f0-9]{64}"));
        BdavMediaContract.main(new String[] {media, sha});
    }
}
