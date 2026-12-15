package dev.hdr210.stream1080;

import android.content.Context;
import android.content.res.AssetManager;

import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.nio.file.Files;
import java.security.MessageDigest;
import java.util.Arrays;
import java.util.HashSet;
import java.util.Set;
import java.util.concurrent.atomic.AtomicBoolean;

/** Compile-time frozen package entries, never Intent paths or inputs from public storage. */
final class LocalBundle implements AutoCloseable {
    final File directory;

    private LocalBundle(File directory) { this.directory = directory; }

    static LocalBundle open(Context context, AtomicBoolean cancel) throws Exception {
        if (!BundlePins.APPROVED_LOCAL_BUNDLE) throw new GateFailure("OWNER_BUNDLE_NOT_ENABLED");
        AssetManager manager = context.getAssets();
        String[] actual = manager.list("owner-g7");
        Set<String> names = new HashSet<>(Arrays.asList(BundlePins.NAMES));
        if (actual == null || actual.length != names.size() || names.size() != BundlePins.NAMES.length ||
            BundlePins.LENGTHS.length != names.size() || BundlePins.SHA.length != names.size() ||
            !names.equals(new HashSet<>(Arrays.asList(actual)))) throw new GateFailure("OWNER_BUNDLE_NAMES");
        for (String name : names) {
            if (!name.matches("[a-zA-Z0-9_.-]+") || name.equals(".") || name.equals("..") || name.endsWith(".p010")) {
                throw new GateFailure("OWNER_BUNDLE_ENTRY");
            }
        }
        LocalBundle bundle = new LocalBundle(Files.createTempDirectory(context.getCacheDir().toPath(), "owner-g7-").toFile());
        try {
            byte[] buffer = new byte[65536];
            for (int i = 0; i < BundlePins.NAMES.length; i++) {
                String name = BundlePins.NAMES[i];
                long copied = 0;
                MessageDigest sha = MessageDigest.getInstance("SHA-256");
                try (InputStream in = manager.open("owner-g7/" + name);
                     FileOutputStream out = new FileOutputStream(new File(bundle.directory, name))) {
                    for (int n; (n = in.read(buffer)) != -1;) {
                        if (cancel.get()) throw new GateFailure("CANCELLED_BEFORE_RUN");
                        copied += n;
                        if (copied > BundlePins.LENGTHS[i]) throw new GateFailure("OWNER_BUNDLE_LENGTH");
                        sha.update(buffer, 0, n);
                        out.write(buffer, 0, n);
                    }
                }
                if (copied != BundlePins.LENGTHS[i] || !BundlePins.SHA[i].equals(G7Witness.hex(sha.digest()))) {
                    throw new GateFailure("OWNER_BUNDLE_DIGEST " + name);
                }
            }
            return bundle;
        } catch (Exception e) {
            try { bundle.close(); } catch (IOException suppressed) { e.addSuppressed(suppressed); }
            throw e;
        }
    }

    @Override public void close() throws IOException {
        IOException failure = null;
        for (String file : BundlePins.NAMES) {
            try { Files.deleteIfExists(new File(directory, file).toPath()); }
            catch (IOException e) { if (failure == null) failure = e; else failure.addSuppressed(e); }
        }
        try { Files.deleteIfExists(directory.toPath()); }
        catch (IOException e) { if (failure == null) failure = e; else failure.addSuppressed(e); }
        if (failure != null) throw failure;
    }
}
