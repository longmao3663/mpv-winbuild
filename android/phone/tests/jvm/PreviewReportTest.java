package dev.hdr210.preview;

import static org.junit.Assert.*;

import org.json.JSONObject;
import org.junit.Test;
import org.junit.runner.RunWith;
import org.robolectric.RobolectricTestRunner;
import org.robolectric.annotation.Config;

@RunWith(RobolectricTestRunner.class)
@Config(sdk=35)
public class PreviewReportTest {
    private PreviewSession.Result report(NativeTiming timing, int pauses, PreviewSession.End end, String code) {
        JavaTiming j=new JavaTiming();
        for (int i=1;i<=4;i++) {
            j.add(JavaTiming.COMMIT,93_000_000L);
            j.committed(i,100_000_000L*i,100_000_000L*i);
        }
        return new PreviewSession.Result(PreviewOutput.Mode.SDR,end,code,4,125000,true,pauses,0,1,
                510_000_000L+pauses*5_000_000_000L,510_000_000L,pauses*5_000_000_000L,
                410_000_000L,50_000_000L,j.firstCommitWallNs(),j.commitSpanNs(),j.finish(),timing);
    }

    private NativeTiming authorizedActual() {
        long[] v=new long[NativeTiming.HEADER+NativeTiming.WIDTH*NativeTiming.STAGES.length];
        System.arraycopy(new long[]{1,12,5,22,4,0,125000,1,4,200_000_000L,575_000_000L,36},0,v,0,12);
        for (int k=12;k<v.length;k+=5) java.util.Arrays.fill(v,k+1,k+5,-1);
        return NativeTiming.from(v,4,0,125000);
    }

    @Test public void olderEngineAndUnavailableDisplayNeverInventFpsOrUrls() throws Exception {
        PreviewReport p=new PreviewReport(report(NativeTiming.unavailable("older_library"),0,
                PreviewSession.End.LIMIT,"content://private/storage/filename.mkv"));
        JSONObject j=new JSONObject(p.json());
        assertEquals(10,j.getDouble("continuous_submit_fps"),.0001);
        assertEquals("UNAVAILABLE",j.getString("failure_code"));
        assertFalse(p.json().contains("content://"));
        assertFalse(p.json().contains("filename"));
        assertFalse(p.json().contains("device_id"));
        assertEquals("older_library",j.getJSONObject("native").getString("status"));
        assertTrue(j.getJSONObject("native").isNull("continuous_actual_present_fps"));
        assertTrue(j.getJSONObject("native").isNull("actual_feedback_count"));
        assertFalse(j.getJSONObject("native").getBoolean("actual_feedback_complete_ordered"));
        assertEquals(1,j.getJSONObject("java_stage_wall").getJSONObject("native_commit_call").getInt("samples"));
        assertTrue(p.summary().contains("非片尾"));
    }

    @Test public void pauseExcludesComparisonEvenWithValidActualProof() throws Exception {
        NativeTiming t=authorizedActual();
        PreviewReport paused=new PreviewReport(report(t,1,PreviewSession.End.LIMIT,"LIMIT"));
        JSONObject j=new JSONObject(paused.json());
        assertTrue(j.isNull("continuous_submit_fps"));
        assertTrue(j.getJSONObject("native").isNull("continuous_actual_present_fps"));
        assertTrue(j.getJSONObject("native").getBoolean("actual_feedback_complete_ordered"));
        assertEquals(4,j.getJSONObject("native").getInt("actual_feedback_count"));
        assertTrue(paused.summary().contains("中途暂停"));
        assertEquals(5_000_000_000L,j.getLong("paused_ns"));
        PreviewReport unpaused=new PreviewReport(report(t,0,PreviewSession.End.EOS,"EOS"));
        JSONObject k=new JSONObject(unpaused.json());
        assertEquals(10,k.getDouble("continuous_submit_fps"),.0001);
        assertEquals(8,k.getJSONObject("native").getDouble("continuous_actual_present_fps"),.0001);
        assertFalse(k.getJSONObject("native").has("first_actual_ns"));
        assertTrue(unpaused.summary().contains("已到解码片尾"));
    }

    @Test public void canceledPrefixRemainsDiagnosticNotThroughputBenchmark() throws Exception {
        PreviewReport stopped=new PreviewReport(report(authorizedActual(),0,PreviewSession.End.CANCELLED,"CANCELLED"));
        JSONObject j=new JSONObject(stopped.json());
        assertEquals(4,j.getInt("submitted_frames"));
        assertTrue(j.isNull("continuous_submit_fps"));
        assertTrue(j.getJSONObject("native").isNull("continuous_actual_present_fps"));
        assertTrue(stopped.summary().contains("中途停止"));
    }
    @Test public void pqReportNeverUsesSdrCadenceAndDistinguishesRequestedFromQueued() throws Exception {
        PreviewSession.Result prior=report(authorizedActual(),0,PreviewSession.End.EOS,"EOS");
        PreviewSession.Result pq=new PreviewSession.Result(PreviewOutput.Mode.PQ,prior.end,prior.code,4,
                prior.ptsUs,true,0,0,1,prior.wallNs,prior.activeNs,prior.pausedNs,prior.decodeActiveNs,
                prior.setupNs,prior.firstSubmitNs,prior.commitSpanNs,prior.javaTiming,prior.nativeTiming);
        PreviewReport ok=new PreviewReport(pq);
        JSONObject j=new JSONObject(ok.json());
        assertEquals("384x216_BT2020_PQ_400nit_preview",j.getString("requested_output_profile"));
        assertEquals("BT2020_PQ_10bit_window_submit",j.getString("confirmed_window_submission"));
        assertEquals(400,j.getInt("reference_nits"));
        assertFalse(j.getBoolean("panel_hdr_verified"));
        assertEquals("omitted",j.getString("hdr_static_metadata"));
        assertTrue(j.getJSONObject("native").isNull("continuous_actual_present_fps"));
        assertFalse(j.getJSONObject("native").getBoolean("actual_feedback_complete_ordered"));
        assertTrue(ok.summary().contains("不是面板实测"));

        PreviewSession.Result failed=new PreviewSession.Result(PreviewOutput.Mode.PQ,PreviewSession.End.FAILED,
                "HDR_OUTPUT_UNSUPPORTED",0,0,true,0,0,1,prior.wallNs,prior.activeNs,0,-1,-1,-1,-1,
                new JavaTiming().finish(),NativeTiming.unavailable("not_read"));
        PreviewReport noOutput=new PreviewReport(failed);
        JSONObject result=new JSONObject(noOutput.json());
        assertTrue(result.isNull("confirmed_window_submission"));
        assertTrue(result.isNull("continuous_submit_fps"));
        assertTrue(noOutput.summary().contains("没有改走 SDR"));
    }

}
