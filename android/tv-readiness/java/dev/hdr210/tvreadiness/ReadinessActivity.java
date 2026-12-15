package dev.hdr210.tvreadiness;

import android.app.Activity;
import android.content.ActivityNotFoundException;
import android.content.ClipData;
import android.content.ClipboardManager;
import android.content.Intent;
import android.graphics.Color;
import android.net.Uri;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.util.AtomicFile;
import android.util.Log;
import android.view.Gravity;
import android.view.Surface;
import android.view.SurfaceHolder;
import android.view.SurfaceView;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;
import android.widget.Toast;
import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;
import org.json.JSONArray;
import org.json.JSONException;
import org.json.JSONObject;

/** TV/D-pad diagnostic. User explicitly runs the report; no probe result leaves the app automatically. */
public final class ReadinessActivity extends Activity {
    private static final String TAG="HDR210Readiness";
    private static final int EXPORT=81;
    private static final boolean HAS_JNI;
    static {
        boolean loaded;
        try { System.loadLibrary("hdr210_readiness"); loaded=true; }
        catch (UnsatisfiedLinkError e) { loaded=false; }
        HAS_JNI=loaded;
    }

    static native String nativeAbi();
    static native String nativeVulkan(Surface surface);

    private final Handler handler=new Handler(Looper.getMainLooper());
    private final ExecutorService worker=Executors.newSingleThreadExecutor();
    private LinearLayout root, probeHolder;
    private TextView body;
    private ScrollView scroll;
    private Button run, show, blocker, copy, save;
    private SurfaceView probe;
    private boolean waiting, submitted, dead;
    private int page; // 0 summary, 1 JSON, 2 blockers.
    private String latest, summary, blockerSummary;

    @Override public void onCreate(Bundle state) {
        super.onCreate(state);
        root=new LinearLayout(this);
        root.setBackgroundColor(Color.rgb(16,32,53));
        root.setPadding(dp(26),dp(15),dp(26),dp(14));
        root.setOrientation(LinearLayout.VERTICAL);
        setContentView(root);

        TextView title=new TextView(this);
        title.setText("HDR210 · 电视就绪检查");
        title.setTextSize(25);
        title.setTextColor(Color.WHITE);
        root.addView(title);
        TextView subtitle=new TextView(this);
        subtitle.setText("只查询系统声明。不播放、不启用硬解、不改设置。");
        subtitle.setTextSize(15);
        subtitle.setTextColor(Color.rgb(169,208,220));
        root.addView(subtitle);
        LinearLayout controls=new LinearLayout(this);
        controls.setOrientation(LinearLayout.HORIZONTAL);
        root.addView(controls);
        run=button(controls,"开始检查");
        show=button(controls,"查看 JSON");
        blocker=button(controls,"阻断项");
        copy=button(controls,"复制 JSON");
        save=button(controls,"保存 JSON");
        enableReportActions(false);
        probeHolder=new LinearLayout(this);
        root.addView(probeHolder);
        scroll=new ScrollView(this);
        scroll.setFillViewport(true);
        scroll.setFocusable(true);
        root.addView(scroll,new LinearLayout.LayoutParams(-1,0,1));
        body=new TextView(this);
        body.setTextSize(16);
        body.setTextColor(Color.WHITE);
        body.setPadding(dp(8),dp(10),dp(8),dp(12));
        body.setText("按遥控器确认键运行一次。结果只保存在电视本机；需要分享时请选择保存或复制。");
        scroll.addView(body,new ScrollView.LayoutParams(-1,-2));

        run.setOnClickListener(v->beginProbe());
        show.setOnClickListener(v->showPage(page==1?0:1));
        blocker.setOnClickListener(v->showPage(page==2?0:2));
        copy.setOnClickListener(v->{
            if (latest==null) return;
            ClipboardManager clipboard=getSystemService(ClipboardManager.class);
            if (clipboard==null) { announce("系统剪贴板不可用"); return; }
            clipboard.setPrimaryClip(ClipData.newPlainText("HDR210 readiness JSON",latest));
            announce("JSON 已复制到本机剪贴板");
            Log.i(TAG,"USER_COPIED_REPORT");
        });
        save.setOnClickListener(v->save());
        run.requestFocus();
    }

    private int dp(int n) { return Math.round(n*getResources().getDisplayMetrics().density); }

    private Button button(LinearLayout row,String caption) {
        Button b=new Button(this);
        b.setText(caption);
        b.setTextSize(14);
        b.setAllCaps(false);
        b.setFocusable(true);
        LinearLayout.LayoutParams p=new LinearLayout.LayoutParams(0,-2,1);
        p.setMargins(0,0,dp(5),0);
        row.addView(b,p);
        return b;
    }

    private void enableReportActions(boolean yes) {
        show.setEnabled(yes); blocker.setEnabled(yes); copy.setEnabled(yes); save.setEnabled(yes);
    }

    private void showPage(int next) {
        if (latest==null) return;
        page=next;
        show.setText(page==1?"查看摘要":"查看 JSON");
        blocker.setText(page==2?"查看摘要":"阻断项");
        body.setTextSize(page==2?13:16);
        body.setText(page==1?latest:page==2?blockerSummary:summary);
        scroll.scrollTo(0,0);
        if (page==1) { scroll.requestFocus(); Log.i(TAG,"USER_VIEWED_JSON"); }
        if (page==2) { scroll.requestFocus(); Log.i(TAG,"USER_VIEWED_VULKAN_BLOCKERS"); }
    }

    private void announce(String text) { Toast.makeText(this,text,Toast.LENGTH_SHORT).show(); }

    private void beginProbe() {
        if (waiting || dead) return;
        waiting=true;
        submitted=false;
        run.setEnabled(false);
        enableReportActions(false);
        page=0;
        show.setText("查看 JSON");
        blocker.setText("阻断项");
        body.setTextSize(16);
        body.setText("正在检查设备和只读 Vulkan 能力，请稍等…");
        SurfaceView created=new SurfaceView(this);
        probe=created;
        created.setFocusable(false);
        SurfaceHolder h=created.getHolder();
        h.setFixedSize(384,128);
        h.addCallback(new SurfaceHolder.Callback() {
            @Override public void surfaceCreated(SurfaceHolder holder) {}
            @Override public void surfaceChanged(SurfaceHolder holder,int f,int w,int hgt) {
                enqueue(holder.getSurface(),w,hgt);
            }
            @Override public void surfaceDestroyed(SurfaceHolder holder) {}
        });
        LinearLayout.LayoutParams serviceSlot=new LinearLayout.LayoutParams(dp(32),dp(12));
        serviceSlot.gravity=Gravity.END;
        probeHolder.addView(created,serviceSlot);
        handler.postDelayed(()-> {
            // Even if there is no usable UI Surface, the ABI/codec and offscreen query can be exported.
            if (probe==created && !submitted) enqueue(null,0,0);
        },5000);
    }

    private void enqueue(Surface surface,int width,int height) {
        if (dead||submitted||!waiting) return;
        submitted=true;
        Surface usable=surface!=null&&surface.isValid()?surface:null;
        worker.execute(()->{
            try {
                JSONObject abi=HAS_JNI?new JSONObject(nativeAbi()):Inventory.unknown("jni_library_unavailable");
                JSONObject env=Inventory.environment(this,abi);
                JSONObject display=Inventory.display(this);
                JSONObject codecs=Inventory.codecs();
                JSONObject vulkan=readVulkan(usable);
                JSONObject surfaceInfo=Inventory.obj("status",usable==null?Inventory.UNKNOWN:Inventory.ADVERTISED,
                    "requested_width",384,"requested_height",128,
                    "actual_width",width>0?width:null,"actual_height",height>0?height:null,
                    "presentation",Inventory.NOT_TESTED);
                JSONObject actual=Inventory.obj("decode",Inventory.NOT_TESTED,"p010_output",Inventory.NOT_TESTED,
                    "ahb_import",Inventory.NOT_TESTED,"present",Inventory.NOT_TESTED,
                    "hdr_output",Inventory.NOT_TESTED,"4k60",Inventory.NOT_TESTED,
                    "logical_device_created",false,"codec_created",false);
                JSONObject routes=Inventory.obj(
                    "main10_direct_surface",codecs.optString("main10_surface_candidate",Inventory.UNKNOWN),
                    "main10_explicit_p010",codecs.optString("main10_explicit_p010_candidate",Inventory.UNKNOWN),
                    "fixed_g5_offscreen",aggregate(vulkan,"offscreen_candidate"),
                    "fixed_g5_sdr_wsi",aggregate(vulkan,"sdr_wsi_candidate"),
                    "p010_ahb_query",aggregate(vulkan,"ahb_candidate"));
                JSONObject report=Inventory.obj("schema","hdr210-tv-readiness-v1","scope","capability_query_only",
                    "environment",env,"display",display,"app_probe_surface",surfaceInfo,
                    "mediacodec",codecs,"vulkan",vulkan,"route_assessment",routes,"actual",actual);
                String json=report.toString(2)+"\n";
                commit(json);
                String digest=makeSummary(report);
                String blockers=VulkanBlockers.render(vulkan);
                handler.post(()->complete(json,digest,blockers));
            } catch (RuntimeException|JSONException|IOException error) {
                handler.post(()->failed(error.getClass().getSimpleName()));
            }
        });
    }

    private static JSONObject readVulkan(Surface s) {
        if (!HAS_JNI) return Inventory.unknown("jni_library_unavailable");
        try { return new JSONObject(nativeVulkan(s)); }
        catch (JSONException|RuntimeException error) { return Inventory.unknown("invalid_native_report"); }
    }

    private static String aggregate(JSONObject vulkan,String field) {
        JSONArray ds=vulkan.optJSONArray("devices");
        if (ds==null||ds.length()==0) return Inventory.UNSUPPORTED.equals(vulkan.optString("status"))
                ?Inventory.UNSUPPORTED:Inventory.UNKNOWN;
        boolean unknown=false;
        for (int i=0;i<ds.length();++i) {
            JSONObject d=ds.optJSONObject(i);
            String s=d==null?Inventory.UNKNOWN:d.optString(field,Inventory.UNKNOWN);
            if (Inventory.ADVERTISED.equals(s)) return s;
            unknown|=Inventory.UNKNOWN.equals(s);
        }
        return unknown?Inventory.UNKNOWN:Inventory.UNSUPPORTED;
    }

    private void commit(String json) throws IOException {
        AtomicFile f=new AtomicFile(new File(getFilesDir(),"readiness.json"));
        FileOutputStream stream=f.startWrite();
        try {
            stream.write(json.getBytes(StandardCharsets.UTF_8));
            f.finishWrite(stream);
        } catch (IOException|RuntimeException e) {
            f.failWrite(stream);
            throw e;
        }
    }

    private static String translate(String s) {
        if (Inventory.ADVERTISED.equals(s)) return "已宣告";
        if (Inventory.UNSUPPORTED.equals(s)) return "未宣告/未通过查询";
        return "未知";
    }

    private static String makeSummary(JSONObject r) {
        JSONObject env=r.optJSONObject("environment");
        JSONObject route=r.optJSONObject("route_assessment");
        JSONObject vulkan=r.optJSONObject("vulkan");
        JSONArray ds=vulkan.optJSONArray("devices");
        JSONObject abi=env.optJSONObject("jni");
        return "查询完成（不等于实机播放通过）\n"+
            "Android API "+env.optInt("android_sdk")+" · App "+abi.optString("abi","未知")+
            " · "+(env.optBoolean("process_is_64_bit")?"64":"32")+" 位\n"+
            "Vulkan 设备 "+(ds==null?0:ds.length())+" 个 · "+translate(vulkan.optString("status"))+"\n"+
            "Main10 原生 Surface 候选："+translate(route.optString("main10_direct_surface"))+"\n"+
            "Main10 显式 P010 候选："+translate(route.optString("main10_explicit_p010"))+"\n"+
            "HDR210 固定离屏候选："+translate(route.optString("fixed_g5_offscreen"))+"\n"+
            "HDR210 SDR Surface 候选："+translate(route.optString("fixed_g5_sdr_wsi"))+"\n"+
            "实际解码、缓冲导入、显示与 4K60 都未测试。可选择保存或复制 JSON。";
    }

    private void complete(String json,String detail,String blockers) {
        if (dead) return;
        latest=json;
        summary=detail;
        blockerSummary=blockers;
        body.setText(summary);
        scroll.scrollTo(0,0);
        waiting=false;
        probeHolder.removeAllViews();
        probe=null;
        run.setEnabled(true); enableReportActions(true); run.requestFocus();
        Log.i(TAG,"REPORT_READY bytes="+json.getBytes(StandardCharsets.UTF_8).length);
    }

    private void failed(String reason) {
        if (dead) return;
        body.setText("检查未完成："+reason+"。可重试。");
        waiting=false;
        probeHolder.removeAllViews();
        probe=null;
        run.setEnabled(true); enableReportActions(latest!=null); run.requestFocus();
        Log.w(TAG,"REPORT_FAILED "+reason);
    }

    @SuppressWarnings("deprecation")
    private void save() {
        if (latest==null) return;
        Intent i=new Intent(Intent.ACTION_CREATE_DOCUMENT);
        i.setType("application/json");
        i.addCategory(Intent.CATEGORY_OPENABLE);
        i.putExtra(Intent.EXTRA_TITLE,"hdr210-tv-readiness.json");
        try { startActivityForResult(i,EXPORT); }
        catch (ActivityNotFoundException e) { announce("电视未提供文件选择器，可改用复制 JSON"); }
    }

    @Override @SuppressWarnings("deprecation")
    protected void onActivityResult(int code,int result,Intent data) {
        super.onActivityResult(code,result,data);
        if (code!=EXPORT||result!=RESULT_OK||data==null||latest==null) return;
        Uri uri=data.getData();
        if (uri==null) return;
        try (OutputStream f=getContentResolver().openOutputStream(uri,"wt")) {
            if (f==null) throw new IOException("destination unavailable");
            f.write(latest.getBytes(StandardCharsets.UTF_8));
            announce("报告已保存");
            Log.i(TAG,"USER_SAVED_REPORT");
        } catch (IOException|SecurityException error) { announce("无法保存，请尝试复制 JSON"); }
    }

    @Override protected void onDestroy() {
        dead=true;
        handler.removeCallbacksAndMessages(null);
        worker.shutdown();
        super.onDestroy();
    }
}
