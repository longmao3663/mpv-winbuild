package dev.hdr210.preview;

import java.nio.ByteBuffer;
import java.nio.file.Files;
import java.nio.file.Path;

import static dev.hdr210.preview.PreviewPolicy.*;

public final class PreviewPolicyTest {
    interface Checked { void run() throws Exception; }
    static int checked;
    static void pass(boolean ok,String name) {
        checked++;
        if (!ok) throw new AssertionError(name);
    }
    static void reject(String expected, Checked work) throws Exception {
        checked++;
        try { work.run(); }
        catch (Failure f) {
            if (!expected.equals(f.code)) throw new AssertionError("Expected "+expected+" got "+f.code);
            return;
        }
        throw new AssertionError("Should reject "+expected);
    }
    static boolean profile(Path file) throws Exception {
        byte[] data=Files.readAllBytes(file);
        ByteBuffer offset=ByteBuffer.allocate(data.length+8);
        offset.position(4);
        offset.put(data);
        offset.limit(offset.position());
        offset.position(4);
        return HevcProfile.main10(offset);
    }

    private static void cadence(long[] times, int nominalUs) throws Exception {
        Cadence actual = new Cadence();
        for (int i=0;i<times.length;i++) {
            long expected=i==0 ? nominalUs : times[i]-times[i-1];
            pass(actual.append(times[i],nominalUs) == expected,"actual elapsed frame "+i);
            pass(actual.elapsedAt(times[i]) == times[i]-times[0],"file-time basis "+i);
        }
    }

    public static void main(String[] argv) throws Exception {
        Path q=Path.of(argv[0]);
        pass(profile(q.resolve("24000_1001.hvcc")), "hvcC Main10 actual 23.976p");
        pass(profile(q.resolve("24.hvcc")), "hvcC Main10 actual 24p");
        pass(profile(q.resolve("24.annexb")), "Annex B Main10");
        pass(!profile(q.resolve("8bit.hvcc")), "actual 8 bit rejected");
        pass(!profile(q.resolve("44.hvcc")), "actual 4:4:4 rejected");
        byte[] header=Files.readAllBytes(q.resolve("24.hvcc"));
        for (int i=0;i<23;i++) pass(!HevcProfile.main10(ByteBuffer.wrap(header,0,i)),"short hvcC "+i);
        pass(!HevcProfile.main10(ByteBuffer.allocate(128*1024+1)),"oversize CSD");
        pass(!HevcProfile.main10(null),"missing CSD");
        header[23] = 0;
        header[24] = (byte)255;
        header[25] = (byte)255;
        pass(!HevcProfile.main10(ByteBuffer.wrap(header)),"bad NAL array count");
        byte[] annex=Files.readAllBytes(q.resolve("24.annexb"));
        for (int n=0;n<100 && n<annex.length;n++) {
            HevcProfile.main10(ByteBuffer.wrap(annex,0,n)); // adversarial truncated prefixes must not throw
        }
        for (String tag : new String[]{"24000_1001","24"}) {
            long[] pts=Files.lines(q.resolve(tag+".pts")).mapToLong(Long::parseLong).toArray();
            pass(pts.length==56,"real fixture frames "+tag);
            cadence(pts,tag.equals("24") ? nominal(24.0) : nominal(24_000.0/1001));
        }
        for (boolean film : new boolean[]{true,false}) {
            long increment = film ? 1_001_000L : 1_000_000L;
            long[] times = new long[289];
            for (int i=0;i<times.length;i++) times[i] = 3_000_000 + Math.round(i * increment / 24_000.0)*1000;
            cadence(times, film ? 41708 : 41667);
        }

        pass(nominal(24) == 41667 && nominal(23.976) == 41708,"nominal");
        reject("UNSUPPORTED_RATE",()->nominal(25));
        reject("UNSUPPORTED_RATE",()->nominal(60));
        reject("UNSUPPORTED_RATE",()->nominal(Double.NaN));
        reject("UNSUPPORTED_PTS",()->firstPts(-1));
        reject("UNSUPPORTED_PTS",()->firstPts(Long.MAX_VALUE));
        reject("UNSUPPORTED_PTS",()->delta(10000,10000));
        reject("UNSUPPORTED_PTS",()->delta(10000,9999));
        reject("UNSUPPORTED_CADENCE",()->delta(10000,93333));

        Cadence drift=new Cadence();
        reject("UNSUPPORTED_CADENCE",()->{
            for (int i=0;i<56;i++) drift.append(i*42100L,41667);
        });
        Cadence vfr=new Cadence();
        reject("UNSUPPORTED_CADENCE",()->{
            for (int i=0;i<56;i++) vfr.append(i*41625L+(i%3)*770,41667);
        });
        Cadence cap = new Cadence();
        for (int i=0;i<288;i++) {
            long pts = (i*1_000_000L+12)/24;
            cap.append(pts,41667);
            pass(!cap.atLimit(pts),"not prematurely clipped "+i);
        }
        pass(cap.atLimit(12_000_000),"at 12s");

        plane(4096,2,1920,1080, (1079*4096)+3840);
        plane(4096,4,960,540,(539*4096)+3838);
        reject("P010_PLANES",()->plane(4096,4,960,540,(539*4096)+3837));
        reject("P010_PLANES",()->plane(3840,1,1920,1080,9999999));
        reject("P010_PLANES",()->plane(3838,2,1920,1080,9999999));
        reject("P010_PLANES",()->plane(Integer.MAX_VALUE-1,4,960,540,10000));
        reject("NATIVE_UNSUPPORTED",()->rc("START",-77));
        reject("NATIVE_STAGE_5",()->rc("STAGE",-5));
        rc("STOP",0);
        System.out.println("PASS header/CFR/planes/native code: " + checked + " assertions");
    }
}
