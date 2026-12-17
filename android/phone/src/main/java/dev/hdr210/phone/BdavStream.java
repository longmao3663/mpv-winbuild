package dev.hdr210.phone;

import java.io.IOException;

/**
 * A Blu-ray source packet is a four-byte arrival timestamp followed by one MPEG-TS
 * packet. Keep the entire demuxer (including its binary seek) in the 188-byte domain.
 * The prefix probe is replayed; providers backed by a pipe do not have to reopen it.
 */
final class BdavStream {
    interface Input { int read(byte[] dst, int offset, int length) throws IOException; }

    private static final int PHYSICAL = 192, TS = 188, PREFIX = PHYSICAL - TS;
    private static final int PROBE_BYTES = 8 * PHYSICAL;
    private final Input input;
    private final byte[] buffer = new byte[128 * PHYSICAL];
    private int cursor, limit, phase;
    private boolean bdav;

    BdavStream(Input input) { this.input = input; }

    static long physical(long logical) throws IOException {
        if (logical < 0) throw new IOException("Invalid logical position");
        long packet = logical / TS;
        long offset = logical % TS;
        try {
            return Math.addExact(Math.multiplyExact(packet, (long) PHYSICAL),
                    offset == 0 ? 0 : PREFIX + offset);
        } catch (ArithmeticException overflow) {
            throw new IOException("Out of range source position", overflow);
        }
    }

    static long logical(long physical) {
        return physical / PHYSICAL * TS + Math.max(0, physical % PHYSICAL - PREFIX);
    }

    void reset(boolean isBdav, long physicalStart) {
        cursor = limit = 0;
        phase = (int) (physicalStart % PHYSICAL);
        bdav = isBdav;
    }

    boolean probe() throws IOException {
        reset(false, 0);
        while (limit < PROBE_BYTES) {
            int n = input.read(buffer, limit, PROBE_BYTES - limit);
            if (n < 0) return false;
            if (n == 0) throw new IOException("Empty source read");
            limit += n;
        }
        for (int i = PREFIX; i < PROBE_BYTES; i += PHYSICAL) {
            if (buffer[i] != 0x47 || (buffer[i + 3] & 0x30) == 0) return false;
        }
        // Prefer a valid ordinary TS over an ambiguous prefix.
        boolean plainTs = true;
        for (int i = 0; i < 8 * TS; i += TS) plainTs &= buffer[i] == 0x47;
        bdav = !plainTs;
        return bdav;
    }

    int read(byte[] dst, int offset, int length) throws IOException {
        if (length == 0) return 0;
        if (!bdav) {
            if (cursor == limit) return input.read(dst, offset, length);
            int n = Math.min(length, limit - cursor);
            System.arraycopy(buffer, cursor, dst, offset, n);
            cursor += n;
            return n;
        }
        int copied = 0;
        while (copied < length) {
            if (cursor == limit) {
                if (copied > 0) break;
                cursor = limit = 0;
                int n = input.read(buffer, 0, buffer.length);
                if (n < 0) return -1;
                if (n == 0) throw new IOException("Empty source read");
                limit = n;
            }
            if (phase < PREFIX) {
                int skip = Math.min(PREFIX - phase, limit - cursor);
                cursor += skip;
                phase += skip;
                continue;
            }
            int n = Math.min(Math.min(length - copied, PHYSICAL - phase), limit - cursor);
            System.arraycopy(buffer, cursor, dst, offset + copied, n);
            copied += n;
            cursor += n;
            phase = (phase + n) % PHYSICAL;
        }
        return copied;
    }
}
