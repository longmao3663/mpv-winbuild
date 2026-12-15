package dev.hdr210.tvt2;

import android.app.Activity;
import android.os.Bundle;
import android.util.Log;
import android.view.SurfaceHolder;
import android.view.SurfaceView;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.TextView;

import java.util.concurrent.atomic.AtomicBoolean;

public final class ProbeActivity extends Activity implements SurfaceHolder.Callback {
    static final String TAG = "T2DecodeProbe";

    private SurfaceView preview;
    private TextView status;
    private boolean available, active;
    private DecoderProbe.Mode pending;
    private Thread worker;
    private AtomicBoolean cancelled;
    private String codecOverride;

    @Override protected void onCreate(Bundle state) {
        super.onCreate(state);
        codecOverride = getIntent().getStringExtra("codec");
        String run = getIntent().getStringExtra("mode");
        if (state == null && run != null) {
            pending = DecoderProbe.Mode.find(run);
            if (pending == null) Log.e(TAG, "T2_RESULT mode=unknown status=BAD_MODE cleanup=not_started");
        }
        LinearLayout panel = new LinearLayout(this);
        panel.setOrientation(LinearLayout.VERTICAL);
        panel.setPadding(16, 24, 16, 12);
        TextView title = new TextView(this);
        title.setText("T2 · MediaCodec 解码验证");
        title.setTextSize(21);
        panel.addView(title);
        status = new TextView(this);
        status.setText("合成素材 · 不执行 HDR210，不验证真实 HDR 出光。");
        panel.addView(status);
        preview = new SurfaceView(this);
        preview.getHolder().addCallback(this);
        panel.addView(preview, new LinearLayout.LayoutParams(-1, 0, 1));
        addButton(panel, "SDR 对照 · 原生 Surface", DecoderProbe.Mode.SDR_SURFACE);
        addButton(panel, "Main10 · 原生 Surface", DecoderProbe.Mode.MAIN10_SURFACE);
        addButton(panel, "API33+ · P010 读回", DecoderProbe.Mode.DIRECT_P010);
        addButton(panel, "API31+ · P010 ImageReader（实验）", DecoderProbe.Mode.READER_P010);
        setContentView(panel);
    }

    private void addButton(LinearLayout layout, String label, DecoderProbe.Mode mode) {
        Button button = new Button(this);
        button.setText(label);
        button.setOnClickListener(v -> {
            if (worker != null) return;
            pending = mode;
            startIfReady();
        });
        layout.addView(button);
    }

    @Override protected void onStart() {
        super.onStart();
        active = true;
        startIfReady();
    }

    @Override protected void onStop() {
        active = false;
        if (cancelled != null) cancelled.set(true);
        super.onStop();
    }

    @Override public void surfaceCreated(SurfaceHolder holder) {
        available = true;
        startIfReady();
    }

    @Override public void surfaceChanged(SurfaceHolder holder, int format, int width, int height) {}

    @Override public void surfaceDestroyed(SurfaceHolder holder) {
        available = false;
        if (cancelled != null) cancelled.set(true);
    }

    private void startIfReady() {
        if (!available || !active || pending == null || worker != null) return;
        DecoderProbe.Mode mode = pending;
        pending = null;
        cancelled = new AtomicBoolean(false);
        DecoderProbe probe = new DecoderProbe(getAssets(), preview.getHolder().getSurface(),
            cancelled, codecOverride, mode);
        status.setText("验证中 · " + mode.id);
        worker = new Thread(() -> {
            String result = probe.run();
            runOnUiThread(() -> {
                status.setText(result);
                worker = null;
            });
        }, "t2-decode");
        worker.start();
    }
}
