package dev.hdr210.tvt2;

import android.content.res.AssetManager;
import android.graphics.ImageFormat;
import android.graphics.Rect;
import android.media.Image;
import android.util.Log;

import org.json.JSONArray;
import org.json.JSONObject;

import java.io.InputStream;
import java.io.ByteArrayOutputStream;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.charset.StandardCharsets;
import java.security.MessageDigest;
import java.util.Arrays;
import java.util.Locale;

final class P010Oracle {
    static final String MAIN10 = "fixtures/hdr10-main10.mp4";
    static final String ORACLE = "fixtures/p010-oracle.json";

    private final JSONArray records;
    final int width, height, totalFrames;

    private P010Oracle(JSONObject root) throws Exception {
        if (!"hdr210-tv-t2-p010-oracle-v1".equals(root.getString("schema"))) {
            throw new GateFailure("FIXTURE_SCHEMA_ERROR");
        }
        width = root.getInt("width");
        height = root.getInt("height");
        totalFrames = root.getInt("total_frames");
        records = root.getJSONArray("records");
        if (width != 1920 || height != 1080 || totalFrames != 72 || records.length() != 3) {
            throw new GateFailure("FIXTURE_DIMENSION_ERROR");
        }
        for (int i = 0; i < records.length(); i++) {
            JSONObject record = records.getJSONObject(i);
            if (record.getInt("bytes") != 3 * width * height || record.getInt("ordinal") != i + 1) {
                throw new GateFailure("FIXTURE_LENGTH_ERROR");
            }
            if (i > 0 && ptsUs(i) <= ptsUs(i - 1)) {
                throw new GateFailure("FIXTURE_PTS_ORDER_ERROR");
            }
        }
    }

    static P010Oracle load(AssetManager assets) throws Exception {
        JSONObject object;
        try (InputStream source = assets.open(ORACLE);
             ByteArrayOutputStream text = new ByteArrayOutputStream()) {
            byte[] block = new byte[4096];
            for (int n; (n = source.read(block)) != -1;) text.write(block, 0, n);
            object = new JSONObject(text.toString(StandardCharsets.UTF_8.name()));
        }
        P010Oracle oracle = new P010Oracle(object);
        try (InputStream source = assets.open(MAIN10)) {
            MessageDigest sha = MessageDigest.getInstance("SHA-256");
            byte[] block = new byte[65536];
            for (int n; (n = source.read(block)) != -1;) sha.update(block, 0, n);
            if (!hex(sha.digest()).equalsIgnoreCase(object.getString("source_sha256"))) {
                throw new GateFailure("FIXTURE_SHA_ERROR");
            }
        }
        return oracle;
    }

    int frameCount() { return records.length(); }

    long ptsUs(int ordinal) throws Exception { return records.getJSONObject(ordinal).getLong("pts_us_floor"); }

    void verify(Image image, long ptsUs, int index) throws Exception {
        JSONObject expected = records.getJSONObject(index);
        if (ptsUs < ptsUs(index) - 1 || ptsUs > ptsUs(index) + 1) {
            throw new GateFailure("PTS_MISMATCH expected_us=" + ptsUs(index) + " got_us=" + ptsUs);
        }
        if (image == null) throw new GateFailure("NULL_OUTPUT_IMAGE");
        if (image.getFormat() != ImageFormat.YCBCR_P010) {
            throw new GateFailure("WRONG_IMAGE_FORMAT format=" + image.getFormat());
        }
        Rect crop = image.getCropRect();
        Image.Plane[] planes = image.getPlanes();
        if (crop == null || crop.width() != width || crop.height() != height || crop.left != 0 || crop.top != 0 ||
            crop.right > image.getWidth() || crop.bottom > image.getHeight() || planes.length != 3) {
            throw new GateFailure("WRONG_IMAGE_LAYOUT");
        }
        Plane y = new Plane(planes[0], 2);
        Plane u = new Plane(planes[1], 4);
        Plane v = new Plane(planes[2], 4);
        y.validate(crop.left, crop.top, width, height);
        u.validate(crop.left / 2, crop.top / 2, width / 2, height / 2);
        v.validate(crop.left / 2, crop.top / 2, width / 2, height / 2);
        if (u.row != v.row) throw new GateFailure("WRONG_CHROMA_STRIDE");
        Log.i(ProbeActivity.TAG, "IMAGE ordinal=" + (index + 1) + " pts_us=" + ptsUs + " format=" +
            image.getFormat() + " extent=" + image.getWidth() + "x" + image.getHeight() +
            " crop=" + crop.flattenToString() + " planes=" + y + "/" + u + "/" + v);

        MessageDigest whole = MessageDigest.getInstance("SHA-256");
        MessageDigest luma = MessageDigest.getInstance("SHA-256");
        MessageDigest chroma = MessageDigest.getInstance("SHA-256");
        byte[] row = new byte[2 * width];
        int[][] histogram = new int[3][4];
        int lowPaddingNonzero = 0;
        for (int r = 0; r < height; r++) {
            for (int x = 0; x < width; x++) {
                int raw = y.raw(crop.left + x, crop.top + r);
                if ((raw & 63) != 0) lowPaddingNonzero++;
                histogram[0][(raw >>> 6) & 3]++;
                writeWord(row, x * 2, raw);
            }
            whole.update(row);
            luma.update(row);
        }
        for (int r = 0; r < height / 2; r++) {
            for (int x = 0; x < width / 2; x++) {
                int cb = u.raw(crop.left / 2 + x, crop.top / 2 + r);
                int cr = v.raw(crop.left / 2 + x, crop.top / 2 + r);
                if ((cb & 63) != 0) lowPaddingNonzero++;
                if ((cr & 63) != 0) lowPaddingNonzero++;
                histogram[1][(cb >>> 6) & 3]++;
                histogram[2][(cr >>> 6) & 3]++;
                writeWord(row, x * 4, cb);
                writeWord(row, x * 4 + 2, cr);
            }
            whole.update(row);
            chroma.update(row);
        }

        String frameSha = hex(whole.digest());
        String ySha = hex(luma.digest());
        String uvSha = hex(chroma.digest());
        Log.i(ProbeActivity.TAG, "P010_COMPARE ordinal=" + (index + 1) + " pts_us=" + ptsUs +
            " sha256=" + frameSha + " y_sha256=" + ySha + " uv_sha256=" + uvSha +
            " low6_nonzero=" + lowPaddingNonzero + " low_two_histogram=" + Arrays.deepToString(histogram));
        if (lowPaddingNonzero != 0) throw new GateFailure("P010_LOW6_NOT_ZERO");
        for (int[] h : histogram) {
            if (h[1] + h[2] + h[3] == 0) throw new GateFailure("P010_PRECISION_LOST");
        }
        if (!frameSha.equalsIgnoreCase(expected.getString("sha256")) ||
            !ySha.equalsIgnoreCase(expected.getString("y_sha256")) ||
            !uvSha.equalsIgnoreCase(expected.getString("uv_sha256"))) {
            throw new GateFailure("P010_ORACLE_MISMATCH");
        }
    }

    private static void writeWord(byte[] dest, int offset, int word) {
        dest[offset] = (byte)word;
        dest[offset + 1] = (byte)(word >>> 8);
    }

    private static String hex(byte[] bytes) {
        StringBuilder result = new StringBuilder();
        for (byte b : bytes) result.append(String.format(Locale.ROOT, "%02x", b & 255));
        return result.toString();
    }

    private static final class Plane {
        final ByteBuffer bytes;
        final int row, pixel, base, limit;

        Plane(Image.Plane plane, int expectedPixel) throws GateFailure {
            bytes = plane.getBuffer().duplicate().order(ByteOrder.LITTLE_ENDIAN);
            row = plane.getRowStride();
            pixel = plane.getPixelStride();
            base = bytes.position();
            limit = bytes.limit();
            if (pixel != expectedPixel || row < pixel || (row & 1) != 0 || base < 0 || limit < base) {
                throw new GateFailure("WRONG_PLANE_STRIDE");
            }
        }

        void validate(int x, int y, int w, int h) throws GateFailure {
            long right = (long)(x + w - 1) * pixel + 2L;
            long end = base + (long)(y + h - 1) * row + right;
            if (right > row || end > limit) throw new GateFailure("PLANE_BOUNDS");
        }

        int raw(int x, int y) { return bytes.getShort(base + y * row + x * pixel) & 65535; }

        @Override public String toString() { return row + ":" + pixel + ":" + base + ":" + limit; }
    }
}
