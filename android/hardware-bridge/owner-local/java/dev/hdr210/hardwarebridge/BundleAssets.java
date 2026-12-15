package dev.hdr210.hardwarebridge;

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

final class BundleAssets implements AutoCloseable {
    final File directory;

    private BundleAssets(File directory) { this.directory = directory; }

    static BundleAssets open(Context app, AtomicBoolean cancelled) throws Exception {
        AssetManager assets = app.getAssets();
        String[] listed = assets.list("owner-g6");
        Set<String> expected = new HashSet<>(Arrays.asList(OwnerPins.NAMES));
        if (listed == null || listed.length != expected.size() ||
            !expected.equals(new HashSet<>(Arrays.asList(listed)))) {
            throw new Failure("OWNER_ASSET_SET");
        }
        BundleAssets output = new BundleAssets(Files.createTempDirectory(app.getCacheDir().toPath(), "g6-owner-").toFile());
        try {
            for (int i = 0; i < OwnerPins.NAMES.length; i++) {
                if (cancelled.get()) throw new Failure("OWNER_CANCELLED");
                String name = OwnerPins.NAMES[i];
                MessageDigest digest = MessageDigest.getInstance("SHA-256");
                long count = 0;
                try (InputStream in = assets.open("owner-g6/" + name);
                     FileOutputStream out = new FileOutputStream(new File(output.directory, name))) {
                    byte[] data = new byte[16384];
                    for (int n; (n = in.read(data)) != -1;) {
                        if (cancelled.get()) throw new Failure("OWNER_CANCELLED");
                        count += n;
                        if (count > OwnerPins.LENGTHS[i]) throw new Failure("OWNER_ASSET_LENGTH");
                        out.write(data, 0, n);
                        digest.update(data, 0, n);
                    }
                }
                if (count != OwnerPins.LENGTHS[i] || !OwnerPins.SHA[i].equals(Witness.hex(digest.digest()))) {
                    throw new Failure("OWNER_ASSET_MISMATCH " + name);
                }
            }
            return output;
        } catch (Exception e) {
            try { output.close(); } catch (IOException cleanup) { e.addSuppressed(cleanup); }
            throw e;
        }
    }

    @Override public void close() throws IOException {
        IOException failure = null;
        // Only this instance's private, platform-generated cache directory and fixed names.
        for (String name : OwnerPins.NAMES) try {
            Files.deleteIfExists(new File(directory, name).toPath());
        } catch (IOException e) {
            if (failure == null) failure = e; else failure.addSuppressed(e);
        }
        try { Files.deleteIfExists(directory.toPath()); }
        catch (IOException e) { if (failure == null) failure = e; else failure.addSuppressed(e); }
        if (failure != null) throw failure;
    }
}
