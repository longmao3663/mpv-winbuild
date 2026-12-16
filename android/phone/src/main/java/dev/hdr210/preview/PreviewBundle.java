package dev.hdr210.preview;

import android.content.Context;
import android.content.res.AssetManager;
import android.os.Build;
import android.os.Process;

import java.io.BufferedReader;
import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.InputStreamReader;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.security.MessageDigest;
import java.security.NoSuchAlgorithmException;
import java.util.Arrays;
import java.util.LinkedHashMap;
import java.util.Map;
import java.util.concurrent.atomic.AtomicBoolean;

import static dev.hdr210.preview.PreviewPolicy.Failure;

/** The default build contains only expected names/digests; owner-local protected inputs are absent. */
final class PreviewBundle implements AutoCloseable {
    private static final int EXPECTED = 25;
    private static final char[] HEX = "0123456789abcdef".toCharArray();
    final File directory;
    private final Map<String, Pin> pins;

    private static final class Pin {
        final int length;
        final String hash;
        Pin(int length, String hash) { this.length = length; this.hash = hash; }
    }

    private PreviewBundle(File directory, Map<String, Pin> pins) { this.directory = directory; this.pins = pins; }

    static String unavailable(Context ctx, PreviewOutput.Mode mode) {
        try {
            String[] names = ctx.getAssets().list(mode.assets);
            if (names == null || names.length == 0) return "NO_BUNDLE";
            if (names.length != EXPECTED) return "GRAPH_MISSING";
            if (Build.VERSION.SDK_INT < 33 || !Process.is64Bit()
                    || !Arrays.asList(Build.SUPPORTED_64_BIT_ABIS).contains("arm64-v8a")) return "NO_ABI";
            return null;
        } catch (IOException | RuntimeException e) { return "GRAPH_MISSING"; }
    }

    static PreviewBundle open(Context ctx, AtomicBoolean canceled, PreviewOutput.Mode mode) throws Failure {
        String unavailable = unavailable(ctx,mode);
        if (unavailable != null) throw new Failure(unavailable);
        PreviewBundle bundle = null;
        try {
            Map<String, Pin> pins = pins(mode);
            AssetManager manager = ctx.getAssets();
            String[] names = manager.list(mode.assets);
            if (names == null || !pins.keySet().equals(new java.util.HashSet<>(Arrays.asList(names)))) {
                throw new Failure("GRAPH_MISSING");
            }
            bundle = new PreviewBundle(Files.createTempDirectory(ctx.getCacheDir().toPath(), "hdr-preview-" + mode.name().toLowerCase(java.util.Locale.ROOT) + "-").toFile(), pins);
            byte[] buffer = new byte[64 * 1024];
            for (Map.Entry<String, Pin> item : pins.entrySet()) {
                String name = item.getKey();
                Pin pin = item.getValue();
                MessageDigest sha = MessageDigest.getInstance("SHA-256");
                long total = 0;
                try (InputStream in = manager.open(mode.assets + "/" + name);
                     FileOutputStream out = new FileOutputStream(new File(bundle.directory, name))) {
                    for (int n; (n = in.read(buffer)) >= 0;) {
                        if (canceled.get()) throw new Failure("CANCELLED");
                        total += n;
                        if (total > pin.length) throw new Failure("GRAPH_DIGEST");
                        sha.update(buffer, 0, n);
                        out.write(buffer, 0, n);
                    }
                }
                if (total != pin.length || !pin.hash.equals(hex(sha.digest()))) throw new Failure("GRAPH_DIGEST");
            }
            return bundle;
        } catch (IOException | NoSuchAlgorithmException | RuntimeException e) {
            if (bundle != null) bundle.discardAfterFailure();
            throw new Failure("GRAPH_MISSING");
        } catch (Failure bad) {
            if (bundle != null) bundle.discardAfterFailure();
            throw bad;
        }
    }

    private static Map<String, Pin> pins(PreviewOutput.Mode mode) throws IOException, Failure {
        Map<String, Pin> out = new LinkedHashMap<>();
        InputStream stream = PreviewBundle.class.getClassLoader().getResourceAsStream("META-INF/hdr210/" + mode.pins);
        if (stream == null) throw new Failure("GRAPH_MISSING");
        try (BufferedReader lines = new BufferedReader(new InputStreamReader(stream, StandardCharsets.US_ASCII))) {
            for (String line; (line = lines.readLine()) != null;) {
                String[] cols = line.split("\t", -1);
                if (cols.length != 3 || !cols[0].matches("[A-Za-z0-9_]{1,48}\\.(spv|settings|bin)")
                        || !cols[2].matches("[a-f0-9]{64}") || !cols[1].matches("[1-9][0-9]{0,7}")
                        || out.size() >= EXPECTED || out.containsKey(cols[0])) throw new Failure("GRAPH_MISSING");
                int length = Integer.parseInt(cols[1]);
                if (length > 1 << 20) throw new Failure("GRAPH_MISSING");
                out.put(cols[0], new Pin(length, cols[2]));
            }
        }
        String[] required = mode.isPq()
                ? new String[]{"G8_M4.spv","MODE1_TONE_LINEAR_WIDE.spv","PRESENT_LINEAR.spv","PQ_WSI_VERT.spv","PQ_WSI_FRAG.spv"}
                : new String[]{"G8_M4.spv","MODE1_TONE.spv","PRESENT_RECOVERED.spv","LINKED_WINDOW_VERT.spv","LINKED_WINDOW_FRAG.spv"};
        if (out.size() != EXPECTED || !out.keySet().containsAll(Arrays.asList(required))) throw new Failure("GRAPH_MISSING");
        return out;
    }

    private static String hex(byte[] hash) {
        char[] chars = new char[2 * hash.length];
        for (int i = 0; i < hash.length; i++) {
            chars[2*i] = HEX[(hash[i] & 0xff) >>> 4];
            chars[2*i+1] = HEX[hash[i] & 15];
        }
        return new String(chars);
    }

    private void discardAfterFailure() {
        try { close(); } catch (IOException ignored) { /* Android's private cache is reclaimable. */ }
    }

    @Override public void close() throws IOException {
        IOException failure = null;
        for (String name : pins.keySet()) {
            try { Files.deleteIfExists(new File(directory,name).toPath()); }
            catch (IOException e) { if (failure == null) failure = e; }
        }
        try { Files.deleteIfExists(directory.toPath()); }
        catch (IOException e) { if (failure == null) failure = e; }
        if (failure != null) throw failure;
    }
}
