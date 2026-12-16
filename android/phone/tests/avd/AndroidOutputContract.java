package dev.hdr210.preview;

import android.graphics.PixelFormat;
import android.os.Build;
import android.view.Display;
import android.view.Surface;
import java.lang.reflect.Modifier;

/** Real Android ART verification, from a clean unsigned archive, no app install. */
public final class AndroidOutputContract {
    private static void require(boolean ok) { if (!ok) throw new AssertionError("runtime output contract"); }
    public static void main(String[] ignored) throws Exception {
        require(Build.VERSION.SDK_INT>=33);
        require(Display.HdrCapabilities.HDR_TYPE_HDR10==2);
        if (Build.VERSION.SDK_INT>=34)
            require(Display.Mode.class.getDeclaredMethod("getSupportedHdrTypes").getReturnType()==int[].class);
        require(PixelFormat.class.getField("RGBA_1010102").getInt(null)==PixelFormat.RGBA_1010102);
        require(Modifier.isNative(NativeHdrPreview.class.getDeclaredMethod("nativeStart",
                Surface.class,String.class,long.class,boolean.class).getModifiers()));
        require(NativeHdrPreview.class.getDeclaredMethod("nativeOutputDiagnostic",long.class).getReturnType()==long[].class);
        require(Modifier.isNative(NativePreview.class.getDeclaredMethod("nativeMetrics",long.class).getModifiers()));
        require(NativeHdrPreview.OUTPUT_WIDTH==384 && NativeHdrPreview.OUTPUT_HEIGHT==216);
        require(!NativeHdrPreview.tryLoad()); // Clean source build ships no private engines.
        PreviewOutput.Lease old=new PreviewOutput.Lease(PreviewOutput.Mode.PQ,1);
        require(old.matches(PreviewOutput.Mode.PQ,1));
        old.invalidate("HDR_DISPLAY_CHANGED");
        require(!old.matches(PreviewOutput.Mode.PQ,1) && !old.matches(PreviewOutput.Mode.SDR,2));
        PreviewOutput.Lease fresh=new PreviewOutput.Lease(PreviewOutput.Mode.SDR,2);
        require(fresh.matches(PreviewOutput.Mode.SDR,2));
        System.out.println("PASS Android ART API "+Build.VERSION.SDK_INT+" unsigned DEX: HDR10/10-bit public APIs, SDR metrics ABI, PQ ABI and stale epoch");
        System.out.println("No APK install, Activity/decoder/Surface run or panel verification");
    }
}
