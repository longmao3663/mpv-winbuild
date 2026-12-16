package dev.hdr210.preview;

import java.nio.file.Files;
import java.nio.file.Path;
import java.util.Arrays;

public final class ControllerPhasesTest {
    private static int checked=0;
    private static void check(boolean ok) { ++checked;if (!ok) throw new AssertionError("phase check "+checked); }
    private static long[] sample() {
        long[] a=new long[47];
        System.arraycopy(new long[]{1,7,5,8,4,23_040,148_040},0,a,0,7);
        for (int i=7;i<a.length;i+=5) System.arraycopy(new long[]{4,344_100,249_999,499_999,749_999},0,a,i,5);
        return a;
    }
    private static ControllerPhases read(long[] a) { return ControllerPhases.from(a,4,23_040,148_040); }
    public static void main(String[] args) throws Exception {
        check(!ControllerPhases.disabled().requested());
        check(read(null).requested() && !read(null).available());
        long[] a=sample();ControllerPhases p=read(a);
        check(p.available() && p.row(0,ControllerPhases.WALL,3)==499_999);
        a[10]=749_999;check(p.row(0,ControllerPhases.WALL,3)==499_999);
        a=sample();a[0]=2;check(!read(a).available());
        check(!read(Arrays.copyOf(sample(),46)).available());
        a=sample();a[4]=3;check(!read(a).available());
        a=sample();a[5]++;check(!read(a).available());
        a=sample();a[6]--;check(!read(a).available());
        a=sample();a[7]=3;check(!read(a).available());
        Arrays.fill(a,8,12,-1);check(read(a).available() && read(a).status.equals("partial"));
        a=sample();a[8]=Long.MAX_VALUE;check(!read(a).available());
        a=sample();a[9]=499_999;a[10]=249_999;check(!read(a).available());
        a=sample();a[9]=-1;check(!read(a).available());
        a=sample();a[11]=-1;check(read(a).available());
        a=sample();a[11]=750_000;check(!read(a).available());
        for (String arg:args) {
            final long[] wire=Arrays.stream(Files.readString(Path.of(arg)).trim().split("\\s+"))
                    .mapToLong(Long::parseLong).toArray();
            p=ControllerPhases.from(wire,(int)wire[4],wire[5],wire[6]);
            check(p.available() && p.status.equals("available"));
            for (int i=0;i<4;i++)
                for (int c=0;c<=1;c++) check(p.row(i,c,0)==wire[4] && p.row(i,c,3)>0);
        }
        System.out.println("PASS optional phase packet, unchanged default and invalid/partial row gates: "+checked);
    }
}
