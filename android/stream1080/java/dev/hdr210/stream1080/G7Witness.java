package dev.hdr210.stream1080;

import android.graphics.Bitmap;
import android.graphics.Color;

import org.json.JSONArray;
import org.json.JSONObject;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.InputStream;
import java.nio.charset.StandardCharsets;
import java.security.MessageDigest;
import java.util.HashSet;
import java.util.Set;

final class G7Witness {
    static final String MP4 = "main10-1920x1080-288.mp4";
    static final String P010 = "p010-witness.json";
    static final String DISPLAY = "display-reference.json";
    static final String MP4_SHA = "6774e1354d9bedbfdfc48bb1ea4f5a2d0b13b1bd95c836f081dd50af9d7f3897";
    static final String P010_SHA = "8d61860ada2ce25ae0ba7460e2122fe2675d2f6a821f435df16ab4b183aba7e6";
    static final String DISPLAY_SHA = "b1eb7e033a2a17c84c64a9a70b71af25f21dd4f1407f9b1e602a66f6e2e7f8b0";
    final File mp4;
    final byte[][] digests = new byte[Metrics.PRECHECK][];
    private final int[][][] pixels = new int[Metrics.PRECHECK][36][6];

    G7Witness(File folder) throws Exception {
        mp4 = new File(folder, MP4);
        if (mp4.length() != 4_927_877) throw new GateFailure("FIXTURE_LENGTH");
        try (FileInputStream source = new FileInputStream(mp4)) {
            if (!MP4_SHA.equals(digest(source))) throw new GateFailure("FIXTURE_SHA");
        }
        JSONObject p = json(folder, P010, P010_SHA);
        if (!"hdr210-g7-stream-p010-v1".equals(p.getString("schema")) ||
            !MP4_SHA.equals(p.getString("source_sha256")) || !MP4.equals(p.getString("filename")) ||
            p.getInt("width") != Metrics.WIDTH || p.getInt("height") != Metrics.HEIGHT ||
            p.getInt("total_frames") != Metrics.COUNT || !"24/1".equals(p.getString("fps")) ||
            !"1/24000".equals(p.getString("time_base"))) throw new GateFailure("P010_WITNESS_SCHEMA");
        JSONObject d = json(folder, DISPLAY, DISPLAY_SHA);
        if (!"hdr210-g7-display-reference-v1".equals(d.getString("schema")) ||
            d.getInt("input_width") != Metrics.WIDTH || d.getInt("input_height") != Metrics.HEIGHT ||
            d.getInt("output_width") != Metrics.VIEW_W || d.getInt("output_height") != Metrics.VIEW_H ||
            d.getInt("pixel_limit") != 1) throw new GateFailure("DISPLAY_WITNESS_SCHEMA");
        JSONArray pFrames = p.getJSONArray("records");
        JSONArray dFrames = d.getJSONArray("records");
        if (pFrames.length() != Metrics.PRECHECK || dFrames.length() != Metrics.PRECHECK) {
            throw new GateFailure("WITNESS_COUNT");
        }
        for (int i = 0; i < Metrics.PRECHECK; i++) {
            JSONObject pr = pFrames.getJSONObject(i), dr = dFrames.getJSONObject(i);
            long pts = Metrics.ptsUs(i + 1);
            if (pr.getInt("ordinal") != i + 1 || pr.getLong("pts_us_floor") != pts ||
                pr.getLong("pts_ticks") != i * 1000L || pr.getInt("bytes") != Metrics.WIDTH * Metrics.HEIGHT * 3 ||
                dr.getInt("ordinal") != i + 1 || dr.getLong("pts_us_floor") != pts) throw new GateFailure("WITNESS_PTS");
            digests[i] = unhex(pr.getString("sha256"));
            JSONArray samples = dr.getJSONArray("samples");
            if (samples.length() != pixels[i].length) throw new GateFailure("DISPLAY_SAMPLE_COUNT");
            Set<Integer> locations = new HashSet<>();
            for (int k = 0; k < pixels[i].length; k++) {
                JSONArray sample = samples.getJSONArray(k);
                int[] to = pixels[i][k];
                if (sample.length() != to.length) throw new GateFailure("DISPLAY_SAMPLE_SHAPE");
                for (int j = 0; j < to.length; j++) to[j] = sample.getInt(j);
                if (to[0] < 189 || to[0] > 194 || to[1] < 105 || to[1] > 110 || to[5] != 255 ||
                    !locations.add(to[1] * Metrics.VIEW_W + to[0])) throw new GateFailure("DISPLAY_SAMPLE_LOCATION");
                for (int j = 2; j < 5; j++) if (to[j] < 0 || to[j] > 255) throw new GateFailure("DISPLAY_SAMPLE_RGB");
            }
        }
    }

    void compare(Bitmap bitmap, int ordinal) throws GateFailure {
        if (bitmap.getWidth() != Metrics.VIEW_W || bitmap.getHeight() != Metrics.VIEW_H ||
            bitmap.getColorSpace() == null || !bitmap.getColorSpace().isSrgb()) {
            throw new GateFailure("DISPLAY_PIXEL_FORMAT");
        }
        for (int[] p : pixels[ordinal - 1]) {
            int color = bitmap.getPixel(p[0], p[1]);
            if (Math.abs(Color.red(color) - p[2]) > 1 || Math.abs(Color.green(color) - p[3]) > 1 ||
                Math.abs(Color.blue(color) - p[4]) > 1 || Color.alpha(color) != p[5]) {
                throw new GateFailure("DISPLAY_WITNESS_MISMATCH ordinal=" + ordinal + " coord=" + p[0] + "," + p[1]);
            }
        }
    }

    private static JSONObject json(File folder, String name, String hash) throws Exception {
        File file = new File(folder, name);
        if (file.length() <= 0 || file.length() > 131072) throw new GateFailure("WITNESS_FILE_LENGTH");
        byte[] data;
        try (InputStream input = new FileInputStream(file); ByteArrayOutputStream bytes = new ByteArrayOutputStream()) {
            byte[] chunk = new byte[4096];
            for (int n; (n = input.read(chunk)) != -1;) bytes.write(chunk, 0, n);
            data = bytes.toByteArray();
        }
        if (!hash.equals(hex(MessageDigest.getInstance("SHA-256").digest(data)))) {
            throw new GateFailure("WITNESS_FILE_SHA " + name);
        }
        return new JSONObject(new String(data, StandardCharsets.UTF_8));
    }

    static String digest(InputStream data) throws Exception {
        MessageDigest sum = MessageDigest.getInstance("SHA-256");
        byte[] buf = new byte[65536];
        for (int n; (n = data.read(buf)) != -1;) sum.update(buf, 0, n);
        return hex(sum.digest());
    }

    static String hex(byte[] data) {
        StringBuilder out = new StringBuilder(data.length * 2);
        for (byte b : data) {
            out.append(Character.forDigit((b & 0xff) >>> 4, 16));
            out.append(Character.forDigit(b & 15, 16));
        }
        return out.toString();
    }

    private static byte[] unhex(String s) throws GateFailure {
        if (s.length() != 64) throw new GateFailure("P010_DIGEST_SHAPE");
        byte[] out = new byte[32];
        for (int i = 0; i < out.length; i++) {
            int hi = Character.digit(s.charAt(i * 2), 16), lo = Character.digit(s.charAt(i * 2 + 1), 16);
            if (hi < 0 || lo < 0) throw new GateFailure("P010_DIGEST_ALPHABET");
            out[i] = (byte)(hi * 16 + lo);
        }
        return out;
    }
}
