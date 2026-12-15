package dev.hdr210.hardwarebridge;

import android.graphics.Bitmap;
import android.graphics.Color;

import org.json.JSONArray;
import org.json.JSONObject;

import java.io.File;
import java.io.FileInputStream;
import java.io.ByteArrayOutputStream;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.security.MessageDigest;

final class Witness {
    static final int W = 1920, H = 640, OUT_W = 384, OUT_H = 128, FRAME_SIZE = W * H * 3;
    static final int N = 3;
    static final String MP4 = "main10-1920x640.mp4";
    static final String RAW = "oracle.p010";
    private static final String MP4_SHA = "7c0c3375a41187e3ec16bbb8a111bf1a57a4fc8ae25b415701d5b2435fdeb7c6";
    private static final String RAW_SHA = "7bac289ed0fd545b88a700b563e0b5d8d36703a3b5e3c49f45ee08a414eb94ca";
    private static final String JSON_SHA = "88708d61f59950c44ed6545ebea2d1aa2c88d803abd29bab9ef0b3db2bb04e3c";
    private static final String DISPLAY_SHA = "3ff2cec4255f39034e5619af30fc7099baf569dc9cc81ee8b8b7599046a2c686";

    final File input;
    final long[] pts = {0, 41708, 83416};
    final byte[][] frameSha = new byte[N][];
    private final int[][][] samples = new int[N][36][6];

    Witness(File assets, boolean synthetic) throws Exception {
        input = new File(assets, synthetic ? RAW : MP4);
        verifyFile(input, synthetic ? RAW_SHA : MP4_SHA);
        if (synthetic && input.length() != (long) FRAME_SIZE * N) throw new Failure("RAW_SIZE");
        JSONObject oracle = json(assets, "p010-oracle.json", JSON_SHA);
        if (!"hdr210-g6-main10-p010-v1".equals(oracle.getString("schema")) ||
            !MP4_SHA.equals(oracle.getString("source_sha256")) ||
            oracle.getInt("width") != W || oracle.getInt("height") != H ||
            oracle.getInt("total_frames") != N || !"24000/1001".equals(oracle.getString("fps")) ||
            !"tv".equals(oracle.getString("range")) || !"bt2020nc".equals(oracle.getString("matrix")) ||
            !"smpte2084".equals(oracle.getString("transfer")) || !"bt2020".equals(oracle.getString("primaries"))) {
            throw new Failure("ORACLE_METADATA");
        }
        JSONObject display = json(assets, "display-reference.json", DISPLAY_SHA);
        if (!"hdr210-g6-display-reference-v1".equals(display.getString("schema")) ||
            display.getInt("output_width") != OUT_W || display.getInt("output_height") != OUT_H ||
            display.getInt("pixel_limit") != 1) {
            throw new Failure("DISPLAY_METADATA");
        }
        JSONArray records = oracle.getJSONArray("records");
        JSONArray captures = display.getJSONArray("records");
        if (records.length() != N || captures.length() != N) throw new Failure("ORACLE_FRAME_COUNT");
        for (int i = 0; i < N; i++) {
            JSONObject record = records.getJSONObject(i);
            JSONObject capture = captures.getJSONObject(i);
            if (record.getInt("ordinal") != i + 1 || record.getLong("pts_us_floor") != pts[i] ||
                record.getInt("bytes") != FRAME_SIZE || capture.getInt("ordinal") != i + 1 ||
                capture.getLong("pts_us_floor") != pts[i]) {
                throw new Failure("ORACLE_ORDINAL_OR_PTS");
            }
            frameSha[i] = unhex(record.getString("sha256"));
            JSONArray pixels = capture.getJSONArray("samples");
            if (pixels.length() != samples[i].length) throw new Failure("DISPLAY_SAMPLE_COUNT");
            for (int j = 0; j < samples[i].length; j++) {
                JSONArray pixel = pixels.getJSONArray(j);
                if (pixel.length() != 6) throw new Failure("DISPLAY_SAMPLE_SHAPE");
                for (int k = 0; k < 6; k++) samples[i][j][k] = pixel.getInt(k);
                if (samples[i][j][0] < 0 || samples[i][j][0] >= OUT_W ||
                    samples[i][j][1] < 0 || samples[i][j][1] >= OUT_H ||
                    samples[i][j][5] != 255) throw new Failure("DISPLAY_SAMPLE_BOUNDS");
            }
        }
    }

    String checkPixels(Bitmap bitmap, int ordinal) throws Exception {
        if (bitmap.getWidth() != OUT_W || bitmap.getHeight() != OUT_H ||
            bitmap.getColorSpace() == null || !bitmap.getColorSpace().isSrgb()) {
            throw new Failure("PIXELCOPY_FORMAT");
        }
        int maxRgb = 0;
        for (int[] pixel : samples[ordinal - 1]) {
            int color = bitmap.getPixel(pixel[0], pixel[1]);
            int diff = Math.max(Math.abs(Color.red(color) - pixel[2]),
                Math.max(Math.abs(Color.green(color) - pixel[3]), Math.abs(Color.blue(color) - pixel[4])));
            if (diff > 1 || Color.alpha(color) != pixel[5]) {
                throw new Failure("PIXELCOPY_WITNESS ordinal=" + ordinal + " coord=" + pixel[0] + "," + pixel[1]
                    + " got=" + Color.red(color) + "," + Color.green(color) + "," + Color.blue(color) + "," +
                    Color.alpha(color) + " expected=" + pixel[2] + "," + pixel[3] + "," + pixel[4] + "," + pixel[5]);
            }
            maxRgb = Math.max(diff, maxRgb);
        }
        int[] pixels = new int[OUT_W * OUT_H];
        bitmap.getPixels(pixels, 0, OUT_W, 0, 0, OUT_W, OUT_H);
        MessageDigest digest = MessageDigest.getInstance("SHA-256");
        byte[] row = new byte[OUT_W * 4];
        for (int y = 0; y < OUT_H; y++) {
            for (int x = 0; x < OUT_W; x++) {
                int color = pixels[y * OUT_W + x];
                row[4 * x] = (byte)Color.red(color);
                row[4 * x + 1] = (byte)Color.green(color);
                row[4 * x + 2] = (byte)Color.blue(color);
                row[4 * x + 3] = (byte)Color.alpha(color);
            }
            digest.update(row);
        }
        return "max_rgb=" + maxRgb + " rgba_sha256=" + hex(digest.digest());
    }

    private static JSONObject json(File root, String name, String sha) throws Exception {
        File file = new File(root, name);
        verifyFile(file, sha);
        if (file.length() > 131072) throw new Failure("JSON_SIZE");
        try (FileInputStream in = new FileInputStream(file); ByteArrayOutputStream out = new ByteArrayOutputStream()) {
            byte[] buf = new byte[4096];
            for (int len; (len = in.read(buf)) != -1;) out.write(buf, 0, len);
            return new JSONObject(out.toString(StandardCharsets.UTF_8.name()));
        }
    }

    private static void verifyFile(File file, String want) throws Exception {
        if (file.length() <= 0 || file.length() > 32L * 1024 * 1024) throw new Failure("WITNESS_FILE_SIZE " + file.getName());
        MessageDigest digest = MessageDigest.getInstance("SHA-256");
        try (FileInputStream input = new FileInputStream(file)) {
            byte[] buf = new byte[65536];
            for (int len; (len = input.read(buf)) != -1;) digest.update(buf, 0, len);
        } catch (IOException e) {
            throw new Failure("WITNESS_FILE_IO " + file.getName());
        }
        if (!want.equals(hex(digest.digest()))) throw new Failure("WITNESS_FILE_SHA " + file.getName());
    }

    static String hex(byte[] bytes) {
        final char[] digits = "0123456789abcdef".toCharArray();
        char[] out = new char[bytes.length * 2];
        for (int i = 0; i < bytes.length; i++) {
            out[i * 2] = digits[(bytes[i] & 255) >>> 4];
            out[i * 2 + 1] = digits[bytes[i] & 15];
        }
        return new String(out);
    }

    private static byte[] unhex(String text) throws Failure {
        if (text.length() != 64) throw new Failure("ORACLE_DIGEST_SHAPE");
        byte[] out = new byte[32];
        for (int i = 0; i < 32; i++) {
            int hi = Character.digit(text.charAt(i * 2), 16), lo = Character.digit(text.charAt(i * 2 + 1), 16);
            if (hi < 0 || lo < 0) throw new Failure("ORACLE_DIGEST_SHAPE");
            out[i] = (byte)((hi << 4) | lo);
        }
        return out;
    }
}
