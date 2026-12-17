package dev.hdr210.phone;

/** Only accept registered HDMV AC-3 companion PES, never scan lossless bytes for syncwords. */
final class BdavPes {
    static final int MAX_PREFIX = 9 + 255 + 2;

    static boolean registeredAc3(byte[] descriptors) {
        int pos = 0;
        boolean ac3 = false;
        while (pos + 2 <= descriptors.length) {
            int tag = descriptors[pos++] & 255;
            int length = descriptors[pos++] & 255;
            if (length > descriptors.length - pos) return false;
            if (tag == 5 && length >= 4 && descriptors[pos] == 'A' && descriptors[pos+1] == 'C'
                    && descriptors[pos+2] == '-' && descriptors[pos+3] == '3') ac3 = true;
            pos += length;
        }
        return ac3 && pos == descriptors.length;
    }

    /** Size to collect includes the first two payload bytes. */
    static int prefixLength(byte[] b) { return 11 + (b[8] & 255); }

    static boolean companion(byte[] b, int size) {
        if (size < 11 || size > b.length || size < prefixLength(b)) return false;
        int end = prefixLength(b) - 2;
        if (b[0] != 0 || b[1] != 0 || b[2] != 1 || (b[3] & 255) != 0xfd
                || (b[6] & 0xf0) != 0x80 || (b[7] & 1) == 0
                || b[end] != 0x0b || b[end + 1] != 0x77) return false;
        int pesLength = (b[4] & 255) * 256 + (b[5] & 255);
        if (pesLength < end + 2 - 6) return false;
        int flags = b[7] & 255;
        int timestamps = flags >>> 6;
        if (timestamps < 2) return false;
        int p = 9 + (timestamps == 3 ? 10 : 5);
        if ((flags & 32) != 0) p += 6;
        if ((flags & 16) != 0) p += 3;
        if ((flags & 8) != 0) p++;
        if ((flags & 4) != 0) p++;
        if ((flags & 2) != 0) p += 2;
        if (p >= end) return false;
        int ext = b[p++] & 255;
        if ((ext & 1) == 0) return false;
        if ((ext & 128) != 0) p += 16;
        if ((ext & 64) != 0) {
            if (p >= end) return false;
            p += 1 + (b[p] & 255);
        }
        if ((ext & 32) != 0) p += 2;
        if ((ext & 16) != 0) p += 2;
        if (p >= end) return false;
        int field = b[p++] & 255;
        int count = field & 127;
        return (field & 128) != 0 && count >= 1 && count <= end - p && b[p] == 0x76;
    }

    private BdavPes() {}
}
