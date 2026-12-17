package dev.hdr210.phone;
import static org.junit.Assert.*;
import static org.robolectric.Shadows.shadowOf;
import android.app.AlertDialog;
import android.content.Intent;
import android.net.Uri;
import android.view.*;
import android.widget.TextView;
import org.junit.Test;
import org.junit.runner.RunWith;
import org.robolectric.Robolectric;
import org.robolectric.RobolectricTestRunner;
import org.robolectric.annotation.Config;
import org.robolectric.android.controller.ActivityController;
import org.robolectric.shadows.ShadowAlertDialog;

@RunWith(RobolectricTestRunner.class)
@Config(sdk=35,qualifiers="zh-rCN-w390dp-h840dp-port-xhdpi")
public class CinemaNavigationTest {
    private View find(View v,String text) {
        if (v instanceof TextView && ((TextView)v).getText().toString().contains(text)) return v;
        if(v.getContentDescription()!=null && v.getContentDescription().toString().contains(text)) return v;
        if (v instanceof ViewGroup) {
            ViewGroup g=(ViewGroup)v;
            for(int i=0;i<g.getChildCount();i++){
                View child=find(g.getChildAt(i),text);
                if (child!=null) return child;
            }
        }
        return null;
    }
    private void click(View root,String text){
        View item=find(root,text);
        assertNotNull(text,item);
        while(!item.isClickable()) item=(View)item.getParent();
        assertTrue(text,item.performClick());
    }
    @Test public void homeAndLab(){
        try (ActivityController<CinemaActivity> app=Robolectric.buildActivity(CinemaActivity.class).setup()) {
            CinemaActivity activity=app.get();
            View root=activity.getWindow().getDecorView();
            assertNotNull(find(root,"打开影片"));
            assertNotNull(find(root,"最近观看"));
            click(root,"播放实验室");
            AlertDialog lab=ShadowAlertDialog.getLatestAlertDialog();
            assertTrue(lab.isShowing());
            View panel=lab.getWindow().getDecorView();
            assertNotNull(find(panel,"双音轨与字幕"));
            assertNotNull(find(panel,"HDR10 灰阶"));
            assertNotNull(find(panel,"G7 · 外部 HDR210 测试未安装"));
            assertNotNull(find(panel,"G8 · 外部 HDR210 测试未安装"));
            click(panel,"关闭");
            assertFalse(lab.isShowing());
            click(root,"打开影片");
            Intent choose=shadowOf(activity).getNextStartedActivityForResult().intent;
            assertEquals(Intent.ACTION_OPEN_DOCUMENT,choose.getAction());
            java.util.List<String> types = java.util.Arrays.asList(choose.getStringArrayExtra(Intent.EXTRA_MIME_TYPES));
            assertTrue(types.contains("video/*") && types.contains("application/x-m2ts")
                    && types.contains("application/x-mpegts") && types.contains("application/octet-stream"));
            assertTrue(choose.hasCategory(Intent.CATEGORY_OPENABLE));
            assertTrue((choose.getFlags() & Intent.FLAG_GRANT_READ_URI_PERMISSION) != 0);
            assertTrue((choose.getFlags() & Intent.FLAG_GRANT_PERSISTABLE_URI_PERMISSION) != 0);
        }
    }
    @Test public void rejectsFileAndUntrustedSchemes(){
        for (String uri:new String[]{"file:///system/build.prop","https://invalid.example/movie","content://test/unauthorized"}) {
            Intent play = new Intent(Intent.ACTION_VIEW).setDataAndType(Uri.parse(uri),"video/mp4");
            try(ActivityController<CinemaActivity> app=Robolectric.buildActivity(CinemaActivity.class,play).setup()){
                assertNotNull(find(app.get().getWindow().getDecorView(),"打开影片"));
            }
        }
    }

    @Test public void labRoutesIntoPlayerAndBack(){
        try (ActivityController<CinemaActivity> app=Robolectric.buildActivity(CinemaActivity.class).setup()) {
            CinemaActivity activity = app.get();
            View root = activity.getWindow().getDecorView();
            click(root,"播放实验室");
            click(ShadowAlertDialog.getLatestAlertDialog().getWindow().getDecorView(),"双音轨与字幕");
            assertNotNull(find(root,"SDR · 双音轨与字幕"));
            assertNotNull(find(root,"字幕"));
            assertNotNull(find(root,"音轨"));
            assertNotNull(find(root,"横屏"));
            assertNull(find(root,"PLAYER_START_FAILED"));
            click(root,"更多");
            View more=ShadowAlertDialog.getLatestAlertDialog().getWindow().getDecorView();
            assertNotNull(find(more,"本次播放报告"));
            click(more,"本次播放报告");
            View report=ShadowAlertDialog.getLatestAlertDialog().getWindow().getDecorView();
            assertNotNull(find(report,"保存 JSON 报告"));
            click(report,"关闭");
            click(root,"返回");
            assertNotNull(find(root,"打开影片"));
        }
    }
}
