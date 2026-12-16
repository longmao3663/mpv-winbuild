package dev.hdr210.phone;

import static org.junit.Assert.*;
import static org.robolectric.Shadows.shadowOf;

import android.app.AlertDialog;
import android.content.ComponentName;
import android.content.Intent;
import android.content.pm.ActivityInfo;
import android.view.View;
import android.view.ViewGroup;
import android.widget.TextView;

import dev.hdr210.preview.PreviewActivity;

import org.junit.Test;
import org.junit.runner.RunWith;
import org.robolectric.Robolectric;
import org.robolectric.RobolectricTestRunner;
import org.robolectric.annotation.Config;
import org.robolectric.android.controller.ActivityController;
import org.robolectric.shadows.ShadowAlertDialog;

@RunWith(RobolectricTestRunner.class)
@Config(sdk=35,qualifiers="zh-rCN-w390dp-h840dp-port-xhdpi")
public class PreviewEntryTest {
    private View find(View v, String text) {
        if (v instanceof TextView && ((TextView)v).getText().toString().contains(text)) return v;
        if (v instanceof ViewGroup) {
            ViewGroup g=(ViewGroup)v;
            for (int i=0;i<g.getChildCount();i++) {
                View child=find(g.getChildAt(i),text);
                if (child!=null) return child;
            }
        }
        return null;
    }

    private void click(View root, String text) {
        View row = find(root,text);
        assertNotNull(text,row);
        while (!row.isClickable()) row=(View)row.getParent();
        assertTrue(row.performClick());
    }

    @Test public void declaredPrivateAndOpenedFromRealLab() throws Exception {
        try(ActivityController<CinemaActivity> app=Robolectric.buildActivity(CinemaActivity.class).setup()) {
            CinemaActivity a=app.get();
            View page=a.getWindow().getDecorView();
            click(page,"播放实验室");
            AlertDialog lab=ShadowAlertDialog.getLatestAlertDialog();
            assertTrue(lab.isShowing());
            View menu=lab.getWindow().getDecorView();
            assertNotNull(find(menu,"双音轨与字幕"));
            assertNotNull(find(menu,"HDR10 灰阶"));
            click(menu,"自选片源 · HDR210");
            Intent item=shadowOf(a).getNextStartedActivityForResult().intent;
            assertEquals(new ComponentName(a,PreviewActivity.class),item.getComponent());
            assertNull(item.getData());
            ActivityInfo info=a.getPackageManager().getActivityInfo(item.getComponent(),0);
            assertFalse(info.exported);
        }
    }

    @Test public void cleanBuildFailsClosedWithoutTouchingAFileOrCodec() {
        try(ActivityController<PreviewActivity> app=Robolectric.buildActivity(PreviewActivity.class).setup()) {
            PreviewActivity a=app.get();
            View page=a.getWindow().getDecorView();
            assertNotNull(find(page,"384×216 SDR 预览"));
            assertNotNull(find(page,"当前安装包没有本地 HDR210 引擎"));
            assertEquals(View.GONE,find(page,"选择本机 HDR10 文件").getVisibility());
            assertEquals(View.GONE,find(page,"从头开始预览").getVisibility());
            assertNull(shadowOf(a).getNextStartedActivity());
            click(page,"返回播放器");
            assertTrue(a.isFinishing());
        }
    }

    @Test public void outputModesRemainDistinctAndSystemOptionSurvivesNoBundle() {
        try(ActivityController<PreviewActivity> app=Robolectric.buildActivity(PreviewActivity.class).setup()) {
            PreviewActivity a = app.get();
            View page = a.getWindow().getDecorView();
            assertNotNull(find(page,"HDR210 → SDR"));
            assertNotNull(find(page,"当前选择：SDR"));
            click(page,"HDR210 → HDR PQ");
            assertNotNull(find(page,"当前选择：HDR PQ"));
            assertNotNull(find(page,"384×216 BT.2020/PQ"));
            assertNotNull(find(page,"400 nit 试验参考"));
            assertNotNull(find(page,"当前安装包没有本地 PQ 输出引擎"));
            assertEquals(View.GONE,find(page,"从头开始预览").getVisibility());
            assertNull(shadowOf(a).getNextStartedActivity());
            click(page,"HDR210 → SDR");
            assertNotNull(find(page,"当前选择：SDR"));
            assertNotNull(find(page,"当前安装包没有本地 HDR210 引擎"));
            click(page,"HDR210 → HDR PQ");
            assertNotNull(find(page,"HDR10 PQ"));
            assertEquals(View.GONE,find(page,"查看并保存测试报告").getVisibility());
            click(page,"系统播放 · SDR / HDR 由系统决定");
            assertTrue(a.isFinishing());
            assertEquals(PreviewActivity.PICK_IN_SYSTEM_PLAYER,shadowOf(a).getResultCode());
            assertNull(shadowOf(a).getResultIntent());
        }
    }

    @Test public void restoredPreferenceKeepsPqRequestButNoOldWindow() {
        android.os.Bundle state = new android.os.Bundle();
        state.putString("output_mode","PQ");
        try(ActivityController<PreviewActivity> app=Robolectric.buildActivity(PreviewActivity.class).setup(state)) {
            PreviewActivity a=app.get();
            View page=a.getWindow().getDecorView();
            assertNotNull(find(page,"当前选择：HDR PQ"));
            assertNotNull(find(page,"未改走 SDR"));
            assertEquals(View.GONE,find(page,"从头开始预览").getVisibility());
            assertNull(shadowOf(a).getNextStartedActivity());
        }
    }

}
