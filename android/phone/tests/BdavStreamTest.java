package dev.hdr210.phone;

import java.io.*;
import java.nio.file.Files;
import java.security.MessageDigest;
import java.util.*;

public final class BdavStreamTest {
    private static void check(boolean ok) {
        if (!ok) throw new AssertionError();
    }

    private static byte[] consume(BdavStream in, int chunk) throws Exception {
        ByteArrayOutputStream out = new ByteArrayOutputStream();
        byte[] buf = new byte[chunk + 11];
        check(in.read(buf, 2, 0) == 0);
        int n;
        while ((n = in.read(buf, 3, chunk)) != -1) {
            check(n > 0 && n <= chunk);
            out.write(buf, 3, n);
        }
        return out.toByteArray();
    }

    private static void roundtrip(byte[] src, byte[] expected, boolean bdav) throws Exception {
        for (int rawChunk : new int[]{1, 3, 4, 5, 187, 188, 189, 191, 192, 193, 8192, 32768}) {
            ByteArrayInputStream input = new ByteArrayInputStream(src);
            BdavStream in = new BdavStream((d, off, n) -> input.read(d, off, Math.min(rawChunk, n)));
            check(in.probe() == bdav);
            check(Arrays.equals(expected, consume(in, rawChunk + 2)));
        }
    }

    public static void main(String[] args) throws Exception {
        Random r = new Random(1749);
        byte[] raw = new byte[192 * 291 + 7], ts = new byte[188 * 291 + 3];
        r.nextBytes(raw);
        for (int i = 0; i < 291; i++) {
            raw[192 * i + 4] = 0x47;
            raw[192 * i + 7] |= 0x10;
            System.arraycopy(raw, 192 * i + 4, ts, 188 * i, 188);
        }
        System.arraycopy(raw, raw.length - 3, ts, ts.length - 3, 3);
        roundtrip(raw, ts, true);
        roundtrip(ts, ts, false);
        roundtrip(new byte[0], new byte[0], false);
        roundtrip(new byte[]{0x47, 0, 0, 1}, new byte[]{0x47, 0, 0, 1}, false);
        for (int shift = 0; shift < 188; shift++) {
            int pos = 188 * 287 + shift;
            int start = (int) BdavStream.physical(pos);
            BdavStream seek = new BdavStream(new ByteArrayInputStream(raw, start, raw.length-start)::read);
            seek.reset(true, start);
            check(Arrays.equals(Arrays.copyOfRange(ts, pos, ts.length), consume(seek, 19)));
        }
        raw[4 + 192 * 7] = 0;
        roundtrip(raw, raw, false);
        for (int i = 0; i < 1024; i++) {
            long pos = (r.nextLong() & Long.MAX_VALUE) >>> 1;
            check(BdavStream.logical(BdavStream.physical(pos)) == pos);
        }
        try { BdavStream.physical(Long.MAX_VALUE); throw new AssertionError(); }
        catch (IOException expected) { }
        byte[] header = {0, 0, 1, (byte) 0xfd, 6, 11, (byte) 0x84, (byte) 0x81, 8,
                0x21, (byte) 0x93, 0x17, (byte) 0xd7, (byte) 0x81, 1, (byte) 0x81, 0x76, 11, 0x77};
        check(BdavPes.companion(header, header.length));
        for (int i = 0; i < header.length; i++) check(!BdavPes.companion(header, i));
        header[16] = 0x72;
        check(!BdavPes.companion(header, header.length));
        check(BdavPes.registeredAc3(new byte[]{5,4,'A','C','-','3'}));
        check(!BdavPes.registeredAc3(new byte[]{5,4,'A','C','-','3',1}));
        for (int i = 0; i < 10000; i++) {
            byte[] malformed = new byte[r.nextInt(267)];
            r.nextBytes(malformed);
            if (malformed.length > 9) {
                System.arraycopy(header, 0, malformed, 0, 7);
                malformed[8] = (byte) Math.max(0, malformed.length-11);
            }
            BdavPes.registeredAc3(malformed);
            BdavPes.companion(malformed, malformed.length);
        }
        System.out.println("PASS fragmented reads, TS/plain replay, 188 seek residues, large offsets and PES guards");
        if (args.length == 1) {
            File src = new File(args[0]);
            try (InputStream input = Files.newInputStream(src.toPath())) {
                BdavStream in = new BdavStream(input::read);
                check(in.probe());
                MessageDigest sha = MessageDigest.getInstance("SHA-256");
                byte[] buf = new byte[32769];
                long bytes = 0;
                for (int n; (n = in.read(buf, 0, buf.length)) != -1; ) {
                    sha.update(buf, 0, n);
                    bytes += n;
                }
                check(bytes == BdavStream.logical(src.length()));
                System.out.println("Normalized bytes " + bytes + " SHA-256 " + HexFormat.of().formatHex(sha.digest()));
            }
        }
    }
}
