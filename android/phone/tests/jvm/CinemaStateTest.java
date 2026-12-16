package dev.hdr210.phone;

import static org.junit.Assert.*;

import android.app.Activity;
import android.content.Context;
import android.net.Uri;
import android.view.*;
import android.widget.TextView;

import androidx.media3.common.C;
import androidx.media3.common.Format;
import androidx.media3.common.Tracks;
import androidx.media3.common.TrackGroup;
import androidx.media3.common.MimeTypes;
import androidx.media3.common.ColorInfo;

import java.util.Arrays;
import org.json.JSONObject;
import org.junit.Test;
import org.junit.runner.RunWith;
import org.robolectric.Robolectric;
import org.robolectric.RobolectricTestRunner;
import org.robolectric.annotation.Config;
import org.robolectric.android.controller.ActivityController;

@RunWith(RobolectricTestRunner.class)
@Config(sdk=35,qualifiers="zh-rCN-w390dp-h840dp-port-xhdpi")
public class CinemaStateTest {
    @Test public void localHistoryBoundedAndDurable(){
        try(ActivityController<CinemaActivity> app=Robolectric.buildActivity(CinemaActivity.class).setup()){
            Context context=app.get();
            Library library = new Library(context);
            assertTrue(library.recent().isEmpty());
            for(int i=0;i<15;i++) library.record(new Library.Entry("content://demo/"+i,"影片"+i,3000+i,30000));
            Library restored=new Library(context);
            assertEquals(10,restored.recent().size());
            assertEquals("影片14",restored.recent().get(0).title);
            assertEquals(3010,restored.find("content://demo/10").position);
            assertNull(restored.find("content://demo/4"));
            restored.record(new Library.Entry("content://demo/13","换标题",12345,30000));
            assertEquals(10,restored.recent().size());
            assertEquals("换标题",restored.recent().get(0).title);
            restored.forget(restored.recent().get(0));
            assertNull(new Library(context).find("content://demo/13"));
            restored.clear();
            assertTrue(new Library(context).recent().isEmpty());
        }
    }

    @Test public void sanitizedSourceNotDisplay(){
        try(ActivityController<CinemaActivity> app=Robolectric.buildActivity(CinemaActivity.class).setup()){
            SessionReport report=new SessionReport("content://sensitive/home/alice/My%20Movie.mkv",
                app.get().getWindowManager().getDefaultDisplay());
            Format format = new Format.Builder().setWidth(3840).setHeight(2160).setFrameRate(24f)
                .setSampleMimeType(MimeTypes.VIDEO_H265).setColorInfo(new ColorInfo.Builder()
                    .setColorTransfer(C.COLOR_TRANSFER_ST2084).setColorSpace(C.COLOR_SPACE_BT2020).build())
                .setLabel("secret-title").build();
            Format audio = new Format.Builder().setSampleMimeType(MimeTypes.AUDIO_AAC).build();
            Format sub = new Format.Builder().setSampleMimeType(MimeTypes.APPLICATION_SUBRIP).build();
            report.input(format);
            report.tracks(new Tracks(Arrays.asList(new Tracks.Group(new TrackGroup(audio),false,
                new int[]{C.FORMAT_HANDLED},new boolean[]{true}),new Tracks.Group(new TrackGroup(sub),false,
                new int[]{C.FORMAT_HANDLED},new boolean[]{true}))));
            report.videoDecoder("c2.qti.hevc.decoder");
            report.audioDecoder("/storage/emulated/0/sensitive");
            report.firstFrame(); report.cue(); report.end();
            String json=report.export();
            assertFalse(json.contains("secret-title"));
            assertFalse(json.contains("alice"));
            assertFalse(json.contains("sensitive"));
            assertTrue(json.contains("display_hdr_active\": null"));
            assertTrue(json.contains("hdr210\": false"));
            assertTrue(json.contains("\"PQ\""));
            assertTrue(json.contains("\"audio_tracks\": 1"));
            assertTrue(json.contains("\"subtitle_tracks\": 1"));
            assertTrue(json.contains("\"first_frame\": true"));
            assertTrue(json.contains("\"end_event\": true"));
        }
    }

    @Test public void playerWidgetsAndRatios(){
        try(ActivityController<CinemaActivity> app=Robolectric.buildActivity(CinemaActivity.class).setup()){
            CinemaActivity a=app.get(); Ui ui=new Ui(a);
            PlayerUi p=new PlayerUi(a,ui,a);
            a.setContentView(p.root);
            p.restart("Synthetic",1f,false,false);
            p.aspect(16/9f);
            p.root.measure(View.MeasureSpec.makeMeasureSpec(780,View.MeasureSpec.EXACTLY),
                    View.MeasureSpec.makeMeasureSpec(1680,View.MeasureSpec.EXACTLY));
            p.root.layout(0,0,780,1680);
            assertEquals(780,p.surface.getLayoutParams().width);
            assertEquals(439,p.surface.getLayoutParams().height);
            p.crop(true);
            assertEquals(2987,p.surface.getLayoutParams().width);
            assertEquals(1680,p.surface.getLayoutParams().height);
            p.playback(true,true,false,null);
            p.progress(12_000,30_000,18_000,true);
            p.controls(false);
            assertFalse(p.visible());
            p.playback(false,false,false,null);
            assertTrue(p.visible());
            p.stop();
        }
    }
}
