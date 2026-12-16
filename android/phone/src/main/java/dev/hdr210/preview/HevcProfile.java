package dev.hdr210.preview;

import java.nio.ByteBuffer;

/** Small bounded SPS gate, not a decoder. Requires 10-bit 4:2:0 Main 10 before accepting input. */
final class HevcProfile {
    private static final int MAX_CSD = 128 * 1024;
    private static final int SPS = 33;

    static boolean main10(ByteBuffer header) {
        if (header == null || header.remaining() < 5 || header.remaining() > MAX_CSD) return false;
        byte[] bytes = new byte[header.remaining()];
        header.duplicate().get(bytes);
        try {
            if (bytes[0] == 1) return hvcc(bytes);
            int found = 0;
            for (int offset = prefix(bytes, 0); offset >= 0;) {
                int start = offset + 3;
                int next = prefix(bytes, start);
                if (start + 2 < bytes.length && kind(bytes[start]) == SPS) {
                    if (!sps(bytes, start, next < 0 ? bytes.length : next)) return false;
                    found++;
                }
                offset = next;
            }
            return found != 0;
        } catch (IllegalArgumentException e) { return false; }
    }

    private static int kind(byte first) { return (first & 0x7e) >>> 1; }

    private static int prefix(byte[] a, int begin) {
        for (int i = begin; i + 3 < a.length; i++) {
            if (a[i] == 0 && a[i+1] == 0 && a[i+2] == 1) return i;
        }
        return -1;
    }

    private static boolean hvcc(byte[] a) {
        if (a.length < 23) return false;
        int arrays = a[22] & 0xff, p = 23, found = 0;
        for (int array = 0; array < arrays; array++) {
            if (a.length - p < 3) return false;
            int type = a[p++] & 0x3f;
            int count = be16(a, p); p += 2;
            for (int n = 0; n < count; n++) {
                if (a.length - p < 2) return false;
                int size = be16(a, p); p += 2;
                if (size < 3 || size > a.length - p) return false;
                if (type == SPS) {
                    if (kind(a[p]) != SPS || !sps(a, p, p+size)) return false;
                    found++;
                }
                p += size;
            }
        }
        return p == a.length && found != 0;
    }

    private static int be16(byte[] a, int index) {
        return ((a[index] & 255) << 8) | (a[index+1] & 255);
    }

    // HEVC NAL + profile_tier_level + SPS leading fields, following H.265 sections 7.3.1/7.3.2.
    private static boolean sps(byte[] a, int start, int end) {
        if (end - start < 14 || (a[start] & 0x80) != 0 || (a[start] & 1) != 0
                || (a[start+1] & 0xf8) != 0 || (a[start+1] & 7) == 0) return false;
        byte[] rbsp = new byte[end-start-2];
        int zeros = 0, offset = 0;
        for (int i = start+2; i < end; i++) {
            byte b = a[i];
            if (zeros >= 2 && b == 3 && i+1 < end && (a[i+1] & 255) <= 3) {
                zeros = 0;
                continue;
            }
            rbsp[offset++] = b;
            zeros = b == 0 ? zeros + 1 : 0;
        }
        Bits r = new Bits(rbsp, offset);
        r.skip(4);
        int sublayers = r.get(3); r.skip(1);
        if (sublayers > 6) return false;
        int profileSpace = r.get(2);
        r.skip(1);
        int idc = r.get(5);
        int compatibility = r.get(32);
        if (profileSpace != 0 || (idc != 2 && (compatibility & (1 << 29)) == 0)) return false;
        boolean progressive = r.get(1) == 1, interlaced = r.get(1) == 1;
        if (interlaced && !progressive) return false;
        r.skip(46 + 8); // Same PTL width for all ordinary Main/Main10 profiles, then general_level_idc.
        int[] sub = new int[sublayers];
        for (int i = 0; i < sublayers; i++) sub[i] = r.get(2);
        if (sublayers != 0) r.skip(2 * (8 - sublayers));
        for (int flags : sub) {
            if ((flags & 2) != 0) r.skip(88);
            if ((flags & 1) != 0) r.skip(8);
        }
        r.ue(); // sps_seq_parameter_set_id
        if (r.ue() != 1) return false;
        int w = r.ue(), h = r.ue();
        if (w < 16 || w > 8192 || h < 16 || h > 8192) return false;
        if (r.get(1) != 0) for (int i = 0; i < 4; ++i) r.ue(); // allowed decoder-visible conformance crop
        return r.ue() == 2 && r.ue() == 2;
    }

    private static final class Bits {
        final byte[] data;
        final int end;
        int bit;
        Bits(byte[] data, int bytes) { this.data = data; end = bytes*8; }
        int get(int n) {
            if (n < 0 || n > 32 || bit + n > end) throw new IllegalArgumentException();
            int value = 0;
            for (int i = 0; i < n; i++, bit++) value = (value << 1) | ((data[bit >>> 3] >>> (7-(bit & 7))) & 1);
            return value;
        }
        void skip(int n) {
            if (n < 0 || bit + n > end) throw new IllegalArgumentException();
            bit += n;
        }
        int ue() {
            int zeros = 0;
            while (get(1) == 0) if (++zeros > 16) throw new IllegalArgumentException();
            return ((1 << zeros) - 1) + get(zeros);
        }
    }
}
