package dev.hdr210.phone;

import static org.junit.Assert.*;
import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.view.View;
import android.view.ViewGroup;
import android.widget.TextView;
import java.io.FileOutputStream;
import java.io.File;
import java.io.IOException;
import org.junit.Test;
import org.junit.runner.RunWith;
import org.robolectric.Robolectric;
import org.robolectric.RobolectricTestRunner;
import org.robolectric.annotation.Config;
import org.robolectric.annotation.GraphicsMode;
import org.robolectric.android.controller.ActivityController;

@RunWith(RobolectricTestRunner.class)
@Config(sdk=35,qualifiers="zh-rCN-w390dp-h840dp-port-xhdpi")
@GraphicsMode(GraphicsMode.Mode.NATIVE)
public class CinemaPreviewTest {
    private void render(View view,int w,int h,String file) throws IOException {
        for(int i=0;i<2;i++){
            view.measure(View.MeasureSpec.makeMeasureSpec(w,View.MeasureSpec.EXACTLY),
                    View.MeasureSpec.makeMeasureSpec(h,View.MeasureSpec.EXACTLY));
            view.layout(0,0,w,h);
        }
        Bitmap result=Bitmap.createBitmap(w,h,Bitmap.Config.ARGB_8888);
        view.draw(new Canvas(result));
        assertTrue(result.getPixel(w/2,h/2)!=0 || result.getPixel(w/2,h/4)!=0);
        try(FileOutputStream f=new FileOutputStream(new File(file))){
            result.compress(Bitmap.CompressFormat.PNG,100,f);
        }
    }
    @Test public void renderScreens() throws Exception {
        try(ActivityController<CinemaActivity> app=Robolectric.buildActivity(CinemaActivity.class).setup()) {
            CinemaActivity activity=app.get();
            ViewGroup content=activity.findViewById(android.R.id.content);
            render(content.getChildAt(0),780,1680,"home.png");
            PlayerUi p = new PlayerUi(activity,new Ui(activity),activity);
            activity.setContentView(p.root);
            p.restart("SDR · 双音轨与字幕",1f,false,false);
            p.status("640 × 360   ·   输入 SDR");
            p.aspect(16/9f);
            p.playback(false,false,false,null);
            p.progress(6_000,16_000,16_000,true);
            render(p.root,780,1680,"player.png");
            render(p.root,1680,780,"player-land.png");
            p.stop();
        }
    }
}
