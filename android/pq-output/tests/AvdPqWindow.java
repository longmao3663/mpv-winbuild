package dev.hdr210.preview;

import android.graphics.SurfaceTexture;
import android.view.Surface;

/** Local shell ART only, public offscreen SurfaceTexture. No APK or permissions. */
public final class AvdPqWindow {
    private static native String query(Surface surface);
    private static void need(boolean ok) { if (!ok) throw new AssertionError("Android capability probe invariant"); }
    public static void main(String[] args) throws Exception {
        System.load(args[0]); // authored Vulkan query only
        System.load(args[1]); // private native projection, no private shader/assets are opened
        SurfaceTexture bufferQueue=new SurfaceTexture(false);
        bufferQueue.setDefaultBufferSize(384,216);
        Surface window=new Surface(bufferQueue);
        try {
            final String inventory=query(window);
            System.out.println(inventory);
            need(inventory.startsWith("ANDROID_WSI_CAPS "));
            need(window.isValid());
            final long epoch=77;
            need(NativeHdrPreview.nativeStart(window,"/unused-no-private-assets",epoch,false)==-77);
            final long[] d=NativeHdrPreview.nativeOutputDiagnostic(epoch);
            // version, DISPLAY_GATE stage, NO_DISPLAY_HDR10 reason and not-needed cleanup.
            need(d!=null && d.length==25 && d[0]==1 && d[1]==2 && d[2]==4 && d[22]==1);
            need(d[9]==-1 && d[17]==-1 && d[24]==-1);
            need(NativeHdrPreview.nativeOutputDiagnostic(epoch+1)==null);
            final long[][] foreign=new long[1][];
            Thread other=new Thread(()->foreign[0]=NativeHdrPreview.nativeOutputDiagnostic(epoch));
            other.start();
            other.join();
            need(foreign[0]==null);
            System.out.println("PASS Android JNI real display-false rejection, version/stage/reason, no QoS claim and scoped owner");
        } finally {
            window.release();
            bufferQueue.release();
        }
    }
}
