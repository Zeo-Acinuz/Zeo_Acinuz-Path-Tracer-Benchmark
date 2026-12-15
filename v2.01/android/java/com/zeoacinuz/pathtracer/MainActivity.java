package com.zeoacinuz.pathtracer;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.ClipData;
import android.content.ClipboardManager;
import android.content.Context;
import android.content.DialogInterface;
import android.content.Intent;
import android.graphics.Bitmap;
import android.graphics.Color;
import android.graphics.Insets;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.text.Editable;
import android.text.InputType;
import android.text.TextWatcher;
import android.view.View;
import android.view.ViewGroup;
import android.view.WindowInsets;
import android.view.WindowManager;
import android.widget.AdapterView;
import android.widget.ArrayAdapter;
import android.widget.Button;
import android.widget.EditText;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.ProgressBar;
import android.widget.ScrollView;
import android.widget.Spinner;
import android.widget.TextView;
import android.widget.Toast;

import java.io.File;
import java.text.SimpleDateFormat;
import java.util.ArrayList;
import java.util.Date;
import java.util.List;
import java.util.Locale;

/**
 * Pure Android SDK Activity (API 29-35+) for Zeo_Acinuz Path Tracer Benchmark V2.01.
 * Idiot-proof single-source-of-truth configuration:
 *   1. Official presets visibly lock & dim ISA, Bucket, Soak, Ramp, and Custom C/T.
 *   2. One mutually exclusive CPU Allocation selector replaces overlapping Mode/C-T/Pin fields.
 *   3. Always-visible ACTIVE EXECUTION PLAN queries the C++ engine live on every change.
 */
public final class MainActivity extends Activity {

    private static final int PREVIEW_W = 640;
    private static final int PREVIEW_H = 360;
    private static final long POLL_INTERVAL_MS = 125L;

    // Unified mutually-exclusive CPU Allocation choices
    private static final int ALLOC_ALL_CORES     = 0;
    private static final int ALLOC_SINGLE_CORE   = 1;
    private static final int ALLOC_SINGLE_THREAD = 2;
    private static final int ALLOC_CUSTOM_CT     = 3;
    private static final int ALLOC_PIN_CORES     = 4;
    private static final int ALLOC_PIN_THREADS   = 5;

    private static final int COL_BG       = Color.rgb(18, 21, 28);
    private static final int COL_CARD     = Color.rgb(28, 32, 42);
    private static final int COL_INPUT    = Color.rgb(20, 23, 30);
    private static final int COL_PLAN_BG  = Color.rgb(18, 29, 42);
    private static final int COL_LOCK_BG  = Color.rgb(44, 34, 18);
    private static final int COL_BORDER   = Color.rgb(52, 62, 82);
    private static final int COL_TEXT     = Color.rgb(230, 236, 245);
    private static final int COL_MUTED    = Color.rgb(155, 168, 188);
    private static final int COL_ACCENT   = Color.rgb(66, 144, 245);
    private static final int COL_CYAN     = Color.rgb(92, 200, 250);
    private static final int COL_AMBER    = Color.rgb(242, 186, 62);
    private static final int COL_GREEN    = Color.rgb(56, 178, 114);
    private static final int COL_RED      = Color.rgb(214, 68, 68);

    private static final String[] PRESET_LABELS = {
            "CLASSIC-1080P (Official | 1080p @ 16 spp, D2, 6b)",
            "XTREME-4K (Official | 4K @ 512 spp, D2, 8b)",
            "XTREME-8K (Official | 8K @ 1024 spp, D2, 8b)",
            "XTREME-16K (Official | 16K @ 2048 spp, D2, 8b)",
            "XTREME-32K (Official | 32K @ 4096 spp, D2, 8b)",
            "Custom / Diagnostic (Unofficial - Unlock All)"
    };
    private static final int[] PRESET_ENUMS = {
            NativeEngine.PRESET_CLASSIC_1080,
            NativeEngine.PRESET_XTREME_4K,
            NativeEngine.PRESET_XTREME_8K,
            NativeEngine.PRESET_XTREME_16K,
            NativeEngine.PRESET_XTREME_32K,
            NativeEngine.PRESET_CUSTOM
    };

    private static final String[] BUCKET_LABELS = {
            "Auto", "8x8", "16x16", "32x32", "64x64", "128x128", "256x256"
    };
    private static final int[] BUCKET_VALUES = {
            0, 8, 16, 32, 64, 128, 256
    };

    private static final String[] DETAIL_LABELS = {
            "D1 (118 tris | 32 KB L1D)",
            "D2 (582 tris | 128 KB L2 Official)",
            "D3 (21.6K tris | 4 MB L3)",
            "D4 (4.48M tris | DRAM Spill)"
    };

    private static final String[] RES_PRESET_LABELS = {
            "1080p (1920x1080)",
            "2K (2560x1440)",
            "4K (3840x2160)",
            "8K (7680x4320)",
            "16K (15360x8640)",
            "32K (30720x17280)",
            "Custom (Manual WxH)"
    };
    private static final int[] RES_PRESET_W = {1920, 2560, 3840, 7680, 15360, 30720};
    private static final int[] RES_PRESET_H = {1080, 1440, 2160, 4320, 8640, 17280};

    private final List<Integer> isaEnumValues = new ArrayList<>();
    private final List<Integer> allocEnumValues = new ArrayList<>();
    private final Handler uiHandler = new Handler(Looper.getMainLooper());
    private final int[] pollInts = new int[12];
    private final double[] pollDoubles = new double[4];
    private final int[] previewArgb = new int[PREVIEW_W * PREVIEW_H];

    private int[] deviceCaps = new int[12];
    private String coreLegendText = "";
    private Bitmap previewBitmap;
    private int lastResultSeq = -1;
    private boolean wasRunning = false;
    private boolean updatingUi = false;
    private boolean lastAllocWasCustomList = false;
    private int lastResPresetPos = 0;
    private volatile boolean autotestActive = false;
    private float density = 1.0f;

    // UI widgets
    private TextView tvDeviceInfo;
    private ImageView ivViewport;
    private TextView tvStatus;
    private TextView tvProgressMeta;
    private ProgressBar pbProgress;

    private Spinner spPreset;
    private TextView tvOfficialLockBanner;
    private Spinner spCpuAlloc;
    private LinearLayout boxAllocCustomCt;
    private EditText etCores;
    private EditText etThreads;
    private LinearLayout boxAllocPin;
    private TextView tvPinLabel;
    private EditText etPinSpec;
    private TextView tvCoreLegend;

    private Spinner spIsa;
    private Spinner spBucket;
    private EditText etDuration;
    private EditText etRamp;

    private LinearLayout boxCustomScene;
    private Spinner spDetail;
    private Spinner spResPreset;
    private EditText etWidth;
    private EditText etHeight;
    private EditText etSpp;
    private EditText etBounces;

    private TextView tvActivePlan;
    private Button btnRun;
    private Button btnVerifyIsa;
    private Button btnSentinel;
    private Button btnExportJson;
    private Button btnExportBmp;
    private Button btnCopyReport;
    private TextView tvReport;

    private final TextWatcher planWatcher = new TextWatcher() {
        @Override public void beforeTextChanged(CharSequence s, int start, int count, int after) {}
        @Override public void onTextChanged(CharSequence s, int start, int before, int count) {}
        @Override public void afterTextChanged(Editable s) {
            if (!updatingUi) {
                syncResPresetFromEdits();
                refreshExecutionPlan();
            }
        }
    };

    private final Runnable pollTask = new Runnable() {
        @Override
        public void run() {
            pollEngineState();
            if (pollInts[NativeEngine.POLL_RUNNING] != 0) {
                uiHandler.postDelayed(this, POLL_INTERVAL_MS);
            }
        }
    };

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        density = getResources().getDisplayMetrics().density;

        NativeEngine.nativeInit();
        int[] caps = NativeEngine.nativeGetCaps();
        if (caps != null && caps.length >= 12) {
            deviceCaps = caps;
        }
        coreLegendText = NativeEngine.nativeGetCoreLegend();
        previewBitmap = Bitmap.createBitmap(PREVIEW_W, PREVIEW_H, Bitmap.Config.ARGB_8888);
        previewBitmap.eraseColor(Color.rgb(14, 17, 24));

        View root = buildLayout();
        setContentView(root);
        applyEdgeToEdgeInsets(root);

        tvDeviceInfo.setText(NativeEngine.nativeGetDeviceSummary());
        syncConfigState();
        pollEngineState();
        maybeStartAutotest(getIntent());
    }

    @Override
    protected void onNewIntent(Intent intent) {
        super.onNewIntent(intent);
        setIntent(intent);
        maybeStartAutotest(intent);
    }

    private void maybeStartAutotest(Intent intent) {
        if (intent == null || autotestActive) return;
        String mode = intent.getStringExtra("autotest");
        if (mode == null || mode.trim().isEmpty()) return;
        autotestActive = true;
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        final String cleanMode = mode.trim().toLowerCase(Locale.US);
        new Thread(new ApkSelfTest(this, cleanMode), "zapt-selftest").start();
    }

    @Override
    protected void onResume() {
        super.onResume();
        pollEngineState();
        if (pollInts[NativeEngine.POLL_RUNNING] != 0) {
            uiHandler.removeCallbacks(pollTask);
            uiHandler.postDelayed(pollTask, POLL_INTERVAL_MS);
        }
    }

    @Override
    protected void onPause() {
        super.onPause();
        uiHandler.removeCallbacks(pollTask);
    }

    @Override
    protected void onDestroy() {
        uiHandler.removeCallbacks(pollTask);
        if (isFinishing()) {
            NativeEngine.nativeShutdown();
        }
        if (previewBitmap != null && !previewBitmap.isRecycled()) {
            previewBitmap.recycle();
            previewBitmap = null;
        }
        super.onDestroy();
    }

    private int dp(int v) {
        return Math.round(v * density);
    }

    @SuppressWarnings("deprecation")
    private void applyEdgeToEdgeInsets(final View root) {
        final int basePad = dp(12);
        root.setOnApplyWindowInsetsListener(new View.OnApplyWindowInsetsListener() {
            @Override
            public WindowInsets onApplyWindowInsets(View v, WindowInsets insets) {
                int left, top, right, bottom;
                if (Build.VERSION.SDK_INT >= 30) {
                    Insets sys = insets.getInsets(
                            WindowInsets.Type.systemBars() | WindowInsets.Type.displayCutout());
                    left = sys.left;
                    top = sys.top;
                    right = sys.right;
                    bottom = sys.bottom;
                } else {
                    left = insets.getSystemWindowInsetLeft();
                    top = insets.getSystemWindowInsetTop();
                    right = insets.getSystemWindowInsetRight();
                    bottom = insets.getSystemWindowInsetBottom();
                }
                v.setPadding(left + basePad, top + basePad, right + basePad, bottom + basePad);
                return insets;
            }
        });
        root.requestApplyInsets();
    }

    private GradientDrawable makeBox(int fillColor, int strokeColor, int radiusDp) {
        GradientDrawable gd = new GradientDrawable();
        gd.setColor(fillColor);
        gd.setStroke(dp(1), strokeColor);
        gd.setCornerRadius(dp(radiusDp));
        return gd;
    }

    private LinearLayout makeCard(String title) {
        LinearLayout card = new LinearLayout(this);
        card.setOrientation(LinearLayout.VERTICAL);
        card.setBackground(makeBox(COL_CARD, COL_BORDER, 8));
        card.setPadding(dp(12), dp(10), dp(12), dp(10));
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        lp.bottomMargin = dp(10);
        card.setLayoutParams(lp);

        if (title != null && !title.isEmpty()) {
            TextView tv = new TextView(this);
            tv.setText(title);
            tv.setTextColor(COL_AMBER);
            tv.setTextSize(13f);
            tv.setTypeface(Typeface.DEFAULT_BOLD);
            tv.setPadding(0, 0, 0, dp(6));
            card.addView(tv);
        }
        return card;
    }

    private TextView makeFieldLabel(String text) {
        TextView tv = new TextView(this);
        tv.setText(text);
        tv.setTextColor(COL_MUTED);
        tv.setTextSize(11.5f);
        tv.setPadding(0, dp(4), 0, dp(2));
        return tv;
    }

    private ArrayAdapter<String> makeSpinnerAdapter(String[] items) {
        ArrayAdapter<String> adapter = new ArrayAdapter<String>(
                this, android.R.layout.simple_spinner_item, items) {
            @Override
            public View getView(int position, View convertView, ViewGroup parent) {
                TextView tv = (TextView) super.getView(position, convertView, parent);
                tv.setTextColor(COL_TEXT);
                tv.setTextSize(13f);
                return tv;
            }

            @Override
            public View getDropDownView(int position, View convertView, ViewGroup parent) {
                TextView tv = (TextView) super.getDropDownView(position, convertView, parent);
                tv.setBackgroundColor(COL_CARD);
                tv.setTextColor(COL_TEXT);
                tv.setPadding(dp(12), dp(10), dp(12), dp(10));
                tv.setTextSize(13f);
                return tv;
            }
        };
        adapter.setDropDownViewResource(android.R.layout.simple_spinner_dropdown_item);
        return adapter;
    }

    private Spinner makeSpinner(String[] items) {
        Spinner sp = new Spinner(this);
        sp.setBackground(makeBox(COL_INPUT, COL_BORDER, 6));
        sp.setPadding(dp(6), dp(4), dp(6), dp(4));
        sp.setAdapter(makeSpinnerAdapter(items));
        return sp;
    }

    private EditText makeNumberEdit(String initialVal, boolean allowText) {
        EditText et = new EditText(this);
        et.setText(initialVal);
        et.setTextColor(COL_TEXT);
        et.setHintTextColor(COL_MUTED);
        et.setTextSize(13f);
        et.setSingleLine(true);
        et.setInputType(allowText ? InputType.TYPE_CLASS_TEXT : InputType.TYPE_CLASS_NUMBER);
        et.setBackground(makeBox(COL_INPUT, COL_BORDER, 6));
        et.setPadding(dp(8), dp(6), dp(8), dp(6));
        et.addTextChangedListener(planWatcher);
        return et;
    }

    private Button makeButton(String label, int bgColor) {
        Button b = new Button(this);
        b.setText(label);
        b.setTextColor(Color.WHITE);
        b.setTextSize(12.5f);
        b.setAllCaps(false);
        b.setTypeface(Typeface.DEFAULT_BOLD);
        b.setBackground(makeBox(bgColor, COL_BORDER, 6));
        b.setPadding(dp(10), dp(8), dp(10), dp(8));
        return b;
    }

    private LinearLayout makeTwoColRow(View left, View right) {
        LinearLayout row = new LinearLayout(this);
        row.setOrientation(LinearLayout.HORIZONTAL);
        LinearLayout.LayoutParams lpL = new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f);
        lpL.rightMargin = dp(6);
        LinearLayout.LayoutParams lpR = new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f);
        lpR.leftMargin = dp(6);
        row.addView(left, lpL);
        row.addView(right, lpR);
        return row;
    }

    private LinearLayout wrapLabeled(String label, View field) {
        LinearLayout box = new LinearLayout(this);
        box.setOrientation(LinearLayout.VERTICAL);
        box.addView(makeFieldLabel(label));
        box.addView(field, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        return box;
    }

    private void setWidgetInteractive(View v, boolean interactive) {
        v.setEnabled(interactive);
        v.setAlpha(interactive ? 1.0f : 0.40f);
    }

    private void populateCpuAllocSpinner(boolean isCustomPreset) {
        int prevAlloc = getSelectedCpuAlloc();
        int c = Math.max(1, deviceCaps[NativeEngine.CAP_PHYS_CORES]);
        int t = Math.max(1, deviceCaps[NativeEngine.CAP_LOGICAL_THRDS]);

        List<String> labels = new ArrayList<>();
        allocEnumValues.clear();
        labels.add("All Cores (Auto - " + c + "C / " + t + "T)");
        allocEnumValues.add(ALLOC_ALL_CORES);
        labels.add("Single Core (1C - Prime Core 0)");
        allocEnumValues.add(ALLOC_SINGLE_CORE);
        labels.add("Single Thread (1C / 1T - Prime Core 0)");
        allocEnumValues.add(ALLOC_SINGLE_THREAD);

        if (isCustomPreset) {
            labels.add("Custom Core / Thread Count");
            allocEnumValues.add(ALLOC_CUSTOM_CT);
            labels.add("Pin Specific Cores (Ranked IDs)");
            allocEnumValues.add(ALLOC_PIN_CORES);
            labels.add("Pin Specific Threads (Ranked IDs)");
            allocEnumValues.add(ALLOC_PIN_THREADS);
        }

        spCpuAlloc.setAdapter(makeSpinnerAdapter(labels.toArray(new String[0])));
        int restoreIdx = allocEnumValues.indexOf(prevAlloc);
        if (restoreIdx < 0) restoreIdx = 0;
        spCpuAlloc.setSelection(restoreIdx, false);
        lastAllocWasCustomList = isCustomPreset;
    }

    private View buildLayout() {
        ScrollView scroll = new ScrollView(this);
        scroll.setBackgroundColor(COL_BG);
        scroll.setFillViewport(true);

        LinearLayout container = new LinearLayout(this);
        container.setOrientation(LinearLayout.VERTICAL);
        scroll.addView(container, new ViewGroup.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));

        TextView tvTitle = new TextView(this);
        tvTitle.setText("Zeo_Acinuz Path Tracer Benchmark V2.01");
        tvTitle.setTextColor(COL_TEXT);
        tvTitle.setTextSize(17.5f);
        tvTitle.setTypeface(Typeface.DEFAULT_BOLD);
        container.addView(tvTitle);

        TextView tvSub = new TextView(this);
        tvSub.setText("Universal ARM64 (Scalar | NEON | VLA SVE) - 0-ULP Deterministic CPU Render");
        tvSub.setTextColor(COL_MUTED);
        tvSub.setTextSize(11.5f);
        tvSub.setPadding(0, dp(2), 0, dp(10));
        container.addView(tvSub);

        // Card 1: Device & Topology Telemetry
        LinearLayout cardHw = makeCard("DEVICE & TOPOLOGY TELEMETRY");
        tvDeviceInfo = new TextView(this);
        tvDeviceInfo.setTypeface(Typeface.MONOSPACE);
        tvDeviceInfo.setTextColor(COL_TEXT);
        tvDeviceInfo.setTextSize(11f);
        tvDeviceInfo.setTextIsSelectable(true);
        cardHw.addView(tvDeviceInfo);
        container.addView(cardHw);

        // Card 2: Live Render Viewport
        LinearLayout cardVp = makeCard("LIVE RENDER VIEWPORT (16:9)");
        ivViewport = new ImageView(this);
        ivViewport.setScaleType(ImageView.ScaleType.FIT_CENTER);
        ivViewport.setAdjustViewBounds(true);
        ivViewport.setBackground(makeBox(Color.rgb(10, 12, 18), COL_BORDER, 4));
        ivViewport.setImageBitmap(previewBitmap);
        LinearLayout.LayoutParams vpLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        vpLp.bottomMargin = dp(8);
        cardVp.addView(ivViewport, vpLp);

        pbProgress = new ProgressBar(this, null, android.R.attr.progressBarStyleHorizontal);
        pbProgress.setMax(1000);
        pbProgress.setProgress(0);
        cardVp.addView(pbProgress);

        tvStatus = new TextView(this);
        tvStatus.setTextColor(COL_TEXT);
        tvStatus.setTextSize(12.5f);
        tvStatus.setTypeface(Typeface.DEFAULT_BOLD);
        tvStatus.setPadding(0, dp(6), 0, dp(2));
        tvStatus.setText("Idle. Ready to benchmark.");
        cardVp.addView(tvStatus);

        tvProgressMeta = new TextView(this);
        tvProgressMeta.setTypeface(Typeface.MONOSPACE);
        tvProgressMeta.setTextColor(COL_MUTED);
        tvProgressMeta.setTextSize(11f);
        tvProgressMeta.setText("Buckets: 0/0 | Elapsed: 0.00 s");
        cardVp.addView(tvProgressMeta);
        container.addView(cardVp);

        // Card 3: Benchmark Configuration
        LinearLayout cardCtrl = makeCard("BENCHMARK CONFIGURATION");

        cardCtrl.addView(makeFieldLabel("1. Official / Diagnostic Preset"));
        spPreset = makeSpinner(PRESET_LABELS);
        spPreset.setOnItemSelectedListener(new AdapterView.OnItemSelectedListener() {
            @Override
            public void onItemSelected(AdapterView<?> p, View v, int pos, long id) {
                if (!updatingUi) syncConfigState();
            }
            @Override public void onNothingSelected(AdapterView<?> p) {}
        });
        cardCtrl.addView(spPreset);

        tvOfficialLockBanner = new TextView(this);
        tvOfficialLockBanner.setText("OFFICIAL LOCKED: ISA, Bucket, Soak, Ramp, and Custom C/T are locked to Official defaults. Select \"Custom / Diagnostic\" above to override.");
        tvOfficialLockBanner.setTextColor(COL_AMBER);
        tvOfficialLockBanner.setTextSize(11f);
        tvOfficialLockBanner.setBackground(makeBox(COL_LOCK_BG, COL_AMBER, 6));
        tvOfficialLockBanner.setPadding(dp(8), dp(6), dp(8), dp(6));
        LinearLayout.LayoutParams lockLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        lockLp.topMargin = dp(6);
        lockLp.bottomMargin = dp(4);
        cardCtrl.addView(tvOfficialLockBanner, lockLp);

        // Single mutually-exclusive CPU Allocation selector
        cardCtrl.addView(makeFieldLabel("2. CPU Core / Thread Allocation (Single Source of Truth)"));
        spCpuAlloc = makeSpinner(new String[]{"All Cores"});
        populateCpuAllocSpinner(false);
        spCpuAlloc.setOnItemSelectedListener(new AdapterView.OnItemSelectedListener() {
            @Override
            public void onItemSelected(AdapterView<?> p, View v, int pos, long id) {
                if (!updatingUi) syncConfigState();
            }
            @Override public void onNothingSelected(AdapterView<?> p) {}
        });
        cardCtrl.addView(spCpuAlloc);

        // Sub-panel A: shown ONLY when CPU Allocation == Custom Core / Thread Count
        boxAllocCustomCt = new LinearLayout(this);
        boxAllocCustomCt.setOrientation(LinearLayout.VERTICAL);
        boxAllocCustomCt.setBackground(makeBox(COL_INPUT, COL_ACCENT, 6));
        boxAllocCustomCt.setPadding(dp(8), dp(6), dp(8), dp(8));
        LinearLayout.LayoutParams subLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        subLp.topMargin = dp(6);
        boxAllocCustomCt.setLayoutParams(subLp);

        int defC = Math.max(1, deviceCaps[NativeEngine.CAP_PHYS_CORES]);
        int defT = Math.max(1, deviceCaps[NativeEngine.CAP_LOGICAL_THRDS]);
        etCores = makeNumberEdit(String.valueOf(defC), false);
        etThreads = makeNumberEdit(String.valueOf(defT), false);
        boxAllocCustomCt.addView(makeTwoColRow(
                wrapLabeled("Ranked Cores (1.." + defC + ", fastest first)", etCores),
                wrapLabeled("Threads (1..2048)", etThreads)));
        cardCtrl.addView(boxAllocCustomCt);

        // Sub-panel B: shown ONLY when CPU Allocation == Pin Specific Cores / Threads
        boxAllocPin = new LinearLayout(this);
        boxAllocPin.setOrientation(LinearLayout.VERTICAL);
        boxAllocPin.setBackground(makeBox(COL_INPUT, COL_ACCENT, 6));
        boxAllocPin.setPadding(dp(8), dp(6), dp(8), dp(8));
        LinearLayout.LayoutParams pinLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        pinLp.topMargin = dp(6);
        boxAllocPin.setLayoutParams(pinLp);

        tvPinLabel = makeFieldLabel("Exact Ranked Core Indices (e.g. 0 or 0,1-3)");
        boxAllocPin.addView(tvPinLabel);
        etPinSpec = makeNumberEdit("0", true);
        etPinSpec.setHint("e.g. 0 or 0,1-3 or 4-7");
        boxAllocPin.addView(etPinSpec);

        tvCoreLegend = new TextView(this);
        tvCoreLegend.setTypeface(Typeface.MONOSPACE);
        tvCoreLegend.setTextColor(COL_CYAN);
        tvCoreLegend.setTextSize(10f);
        tvCoreLegend.setPadding(0, dp(4), 0, 0);
        tvCoreLegend.setText("Core Map: " + coreLegendText);
        boxAllocPin.addView(tvCoreLegend);
        cardCtrl.addView(boxAllocPin);

        // ISA & Bucket row (locked on Official presets)
        List<String> isaLabels = new ArrayList<>();
        isaEnumValues.clear();
        isaLabels.add("Auto (Best)");
        isaEnumValues.add(NativeEngine.ISA_AUTO);
        isaLabels.add("Scalar (Ref)");
        isaEnumValues.add(NativeEngine.ISA_SCALAR);
        if (deviceCaps[NativeEngine.CAP_HAS_NEON] != 0) {
            isaLabels.add("NEON (128-bit)");
            isaEnumValues.add(NativeEngine.ISA_NEON);
        }
        if (deviceCaps[NativeEngine.CAP_HAS_SVE] != 0) {
            int bits = deviceCaps[NativeEngine.CAP_SVE_VL_BYTES] * 8;
            isaLabels.add("SVE (" + (bits > 0 ? bits + "-bit VLA" : "VLA") + ")");
            isaEnumValues.add(NativeEngine.ISA_SVE);
        }
        AdapterView.OnItemSelectedListener planSelectListener = new AdapterView.OnItemSelectedListener() {
            @Override
            public void onItemSelected(AdapterView<?> p, View v, int pos, long id) {
                if (!updatingUi) refreshExecutionPlan();
            }
            @Override public void onNothingSelected(AdapterView<?> p) {}
        };

        spIsa = makeSpinner(isaLabels.toArray(new String[0]));
        spIsa.setOnItemSelectedListener(planSelectListener);
        spBucket = makeSpinner(BUCKET_LABELS);
        spBucket.setOnItemSelectedListener(planSelectListener);
        cardCtrl.addView(makeTwoColRow(
                wrapLabeled("3. ISA Kernel (Custom Only)", spIsa),
                wrapLabeled("Bucket Size (Custom Only)", spBucket)));

        etDuration = makeNumberEdit("0", false);
        etRamp = makeNumberEdit("160", false);
        cardCtrl.addView(makeTwoColRow(
                wrapLabeled("Soak Sec (0=1 pass, Custom)", etDuration),
                wrapLabeled("Soft-Ramp ms (0..2000, Custom)", etRamp)));

        // Custom Scene Panel (shown ONLY when Preset == Custom)
        boxCustomScene = new LinearLayout(this);
        boxCustomScene.setOrientation(LinearLayout.VERTICAL);
        boxCustomScene.setBackground(makeBox(COL_INPUT, COL_BORDER, 6));
        boxCustomScene.setPadding(dp(10), dp(8), dp(10), dp(8));
        LinearLayout.LayoutParams cLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        cLp.topMargin = dp(8);
        boxCustomScene.setLayoutParams(cLp);

        TextView tvCustHdr = new TextView(this);
        tvCustHdr.setText("CUSTOM SCENE & SAMPLING PARAMETERS");
        tvCustHdr.setTextColor(COL_ACCENT);
        tvCustHdr.setTextSize(11.5f);
        tvCustHdr.setTypeface(Typeface.DEFAULT_BOLD);
        boxCustomScene.addView(tvCustHdr);

        spDetail = makeSpinner(DETAIL_LABELS);
        spDetail.setSelection(1, false);
        spDetail.setOnItemSelectedListener(planSelectListener);
        boxCustomScene.addView(wrapLabeled("Scene Cache Ladder Detail", spDetail));

        spResPreset = makeSpinner(RES_PRESET_LABELS);
        spResPreset.setSelection(0, false);
        spResPreset.setOnItemSelectedListener(new AdapterView.OnItemSelectedListener() {
            @Override
            public void onItemSelected(AdapterView<?> parent, View view, int pos, long id) {
                if (updatingUi || pos == lastResPresetPos) return;
                lastResPresetPos = pos;
                if (pos >= 0 && pos < RES_PRESET_W.length) {
                    if (parseIntSafe(etWidth, -1) != RES_PRESET_W[pos] ||
                            parseIntSafe(etHeight, -1) != RES_PRESET_H[pos]) {
                        updatingUi = true;
                        etWidth.setText(String.valueOf(RES_PRESET_W[pos]));
                        etHeight.setText(String.valueOf(RES_PRESET_H[pos]));
                        updatingUi = false;
                    }
                }
                refreshExecutionPlan();
            }
            @Override public void onNothingSelected(AdapterView<?> parent) {}
        });
        boxCustomScene.addView(wrapLabeled("Resolution Preset", spResPreset));

        etWidth = makeNumberEdit("1920", false);
        etHeight = makeNumberEdit("1080", false);
        boxCustomScene.addView(makeTwoColRow(
                wrapLabeled("Width (>=1920)", etWidth),
                wrapLabeled("Height (>=1080)", etHeight)));

        etSpp = makeNumberEdit("16", false);
        etBounces = makeNumberEdit("6", false);
        boxCustomScene.addView(makeTwoColRow(
                wrapLabeled("SPP (1..16384)", etSpp),
                wrapLabeled("Bounces (1..16)", etBounces)));
        cardCtrl.addView(boxCustomScene);

        // Live Engine-Resolved Execution Plan (guaranteed 100% truth)
        LinearLayout planBox = new LinearLayout(this);
        planBox.setOrientation(LinearLayout.VERTICAL);
        planBox.setBackground(makeBox(COL_PLAN_BG, COL_CYAN, 6));
        planBox.setPadding(dp(10), dp(8), dp(10), dp(8));
        LinearLayout.LayoutParams pLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        pLp.topMargin = dp(10);
        planBox.setLayoutParams(pLp);

        TextView tvPlanTitle = new TextView(this);
        tvPlanTitle.setText("ACTIVE EXECUTION PLAN (EXACT ENGINE PARAMETERS)");
        tvPlanTitle.setTextColor(COL_CYAN);
        tvPlanTitle.setTextSize(11f);
        tvPlanTitle.setTypeface(Typeface.DEFAULT_BOLD);
        tvPlanTitle.setPadding(0, 0, 0, dp(4));
        planBox.addView(tvPlanTitle);

        tvActivePlan = new TextView(this);
        tvActivePlan.setTypeface(Typeface.MONOSPACE);
        tvActivePlan.setTextColor(COL_TEXT);
        tvActivePlan.setTextSize(10.5f);
        planBox.addView(tvActivePlan);
        cardCtrl.addView(planBox);

        // Action Buttons Row 1: Run/Cancel + Verify All ISAs
        btnRun = makeButton("Run Benchmark", COL_GREEN);
        btnRun.setOnClickListener(new View.OnClickListener() {
            @Override public void onClick(View v) { onClickRunOrCancel(); }
        });
        btnVerifyIsa = makeButton("Verify All ISAs", COL_ACCENT);
        btnVerifyIsa.setOnClickListener(new View.OnClickListener() {
            @Override public void onClick(View v) { onClickVerifyIsaGuarded(); }
        });
        LinearLayout rowAct1 = makeTwoColRow(btnRun, btnVerifyIsa);
        LinearLayout.LayoutParams r1Lp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        r1Lp.topMargin = dp(10);
        cardCtrl.addView(rowAct1, r1Lp);

        // Action Buttons Row 2: Sentinel + Copy Report
        btnSentinel = makeButton("Golden Sentinel", Color.rgb(66, 82, 112));
        btnSentinel.setOnClickListener(new View.OnClickListener() {
            @Override public void onClick(View v) { onClickSentinel(); }
        });
        btnCopyReport = makeButton("Copy Report", Color.rgb(66, 82, 112));
        btnCopyReport.setOnClickListener(new View.OnClickListener() {
            @Override public void onClick(View v) { onClickCopyReport(); }
        });
        LinearLayout rowAct2 = makeTwoColRow(btnSentinel, btnCopyReport);
        LinearLayout.LayoutParams r2Lp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        r2Lp.topMargin = dp(8);
        cardCtrl.addView(rowAct2, r2Lp);

        // Action Buttons Row 3: Export JSON + Export BMP
        btnExportJson = makeButton("Export JSON", Color.rgb(54, 70, 96));
        btnExportJson.setOnClickListener(new View.OnClickListener() {
            @Override public void onClick(View v) { onClickExport(true); }
        });
        btnExportBmp = makeButton("Export BMP", Color.rgb(54, 70, 96));
        btnExportBmp.setOnClickListener(new View.OnClickListener() {
            @Override public void onClick(View v) { onClickExport(false); }
        });
        LinearLayout rowAct3 = makeTwoColRow(btnExportJson, btnExportBmp);
        LinearLayout.LayoutParams r3Lp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        r3Lp.topMargin = dp(8);
        cardCtrl.addView(rowAct3, r3Lp);

        container.addView(cardCtrl);

        // Card 4: Verification Report
        LinearLayout cardRep = makeCard("VERIFICATION REPORT & SHA-256 HASHES");
        tvReport = new TextView(this);
        tvReport.setTypeface(Typeface.MONOSPACE);
        tvReport.setTextColor(COL_TEXT);
        tvReport.setTextSize(10.5f);
        tvReport.setBackground(makeBox(COL_INPUT, COL_BORDER, 6));
        tvReport.setPadding(dp(8), dp(8), dp(8), dp(8));
        tvReport.setTextIsSelectable(true);
        tvReport.setText("Tap 'Run Benchmark' or 'Verify All ISAs' to begin.\n"
                + "Locked CLASSIC-1080P SHA: 5e341cbdd52efdbf...\n"
                + "Locked XTREME-4K D2 SHA : 591f16e3fe12a3c1...");
        cardRep.addView(tvReport);
        container.addView(cardRep);

        return scroll;
    }

    private int getSelectedPresetEnum() {
        int idx = spPreset.getSelectedItemPosition();
        if (idx < 0 || idx >= PRESET_ENUMS.length) return NativeEngine.PRESET_CLASSIC_1080;
        return PRESET_ENUMS[idx];
    }

    private int getSelectedIsaEnum() {
        int idx = spIsa.getSelectedItemPosition();
        if (idx < 0 || idx >= isaEnumValues.size()) return NativeEngine.ISA_AUTO;
        return isaEnumValues.get(idx);
    }

    private int getSelectedCpuAlloc() {
        int idx = spCpuAlloc.getSelectedItemPosition();
        if (idx < 0 || idx >= allocEnumValues.size()) return ALLOC_ALL_CORES;
        return allocEnumValues.get(idx);
    }

    private int resolveThreadModeArg() {
        int alloc = getSelectedCpuAlloc();
        if (alloc == ALLOC_SINGLE_CORE)   return NativeEngine.TMODE_SINGLE_CORE;
        if (alloc == ALLOC_SINGLE_THREAD) return NativeEngine.TMODE_SINGLE_THREAD;
        if (alloc == ALLOC_CUSTOM_CT || alloc == ALLOC_PIN_CORES || alloc == ALLOC_PIN_THREADS) {
            return NativeEngine.TMODE_CUSTOM;
        }
        return NativeEngine.TMODE_ALL_CORE;
    }

    private int resolvePinModeArg() {
        int alloc = getSelectedCpuAlloc();
        if (alloc == ALLOC_PIN_CORES)   return NativeEngine.PIN_CORES;
        if (alloc == ALLOC_PIN_THREADS) return NativeEngine.PIN_THREADS;
        return NativeEngine.PIN_AUTO;
    }

    private void syncConfigState() {
        updatingUi = true;
        boolean isCustom = (getSelectedPresetEnum() == NativeEngine.PRESET_CUSTOM);
        boolean idle = (pollInts[NativeEngine.POLL_RUNNING] == 0);

        if (isCustom != lastAllocWasCustomList) {
            populateCpuAllocSpinner(isCustom);
        }

        if (!isCustom) {
            // Reset locked Official parameters so UI always mirrors actual engine state
            spIsa.setSelection(0, false);
            spBucket.setSelection(0, false);
            etDuration.setText("0");
            etRamp.setText("160");
        }

        tvOfficialLockBanner.setVisibility(isCustom ? View.GONE : View.VISIBLE);
        boxCustomScene.setVisibility(isCustom ? View.VISIBLE : View.GONE);

        int alloc = getSelectedCpuAlloc();
        boxAllocCustomCt.setVisibility((isCustom && alloc == ALLOC_CUSTOM_CT) ? View.VISIBLE : View.GONE);
        boolean showPin = isCustom && (alloc == ALLOC_PIN_CORES || alloc == ALLOC_PIN_THREADS);
        boxAllocPin.setVisibility(showPin ? View.VISIBLE : View.GONE);
        if (showPin) {
            tvPinLabel.setText(alloc == ALLOC_PIN_CORES
                    ? "Exact Ranked Core Indices (e.g. 0 or 0,1-3 or 4-7)"
                    : "Exact Ranked Thread Indices (e.g. 0 or 0-3)");
        }

        applyControlEnabledStates(idle);
        updatingUi = false;
        refreshExecutionPlan();
    }

    private void applyControlEnabledStates(boolean idle) {
        boolean isCustom = (getSelectedPresetEnum() == NativeEngine.PRESET_CUSTOM);
        boolean allowCustom = idle && isCustom;

        setWidgetInteractive(spPreset, idle);
        setWidgetInteractive(spCpuAlloc, idle);

        // Strictly locked & visually dimmed on Official presets (matches Win32 GUI)
        setWidgetInteractive(spIsa, allowCustom);
        setWidgetInteractive(spBucket, allowCustom);
        setWidgetInteractive(etDuration, allowCustom);
        setWidgetInteractive(etRamp, allowCustom);

        setWidgetInteractive(spDetail, allowCustom);
        setWidgetInteractive(spResPreset, allowCustom);
        setWidgetInteractive(etWidth, allowCustom);
        setWidgetInteractive(etHeight, allowCustom);
        setWidgetInteractive(etSpp, allowCustom);
        setWidgetInteractive(etBounces, allowCustom);
        setWidgetInteractive(etCores, allowCustom);
        setWidgetInteractive(etThreads, allowCustom);
        setWidgetInteractive(etPinSpec, allowCustom);

        setWidgetInteractive(btnVerifyIsa, idle);
        setWidgetInteractive(btnSentinel, idle);
        boolean hasRes = (pollInts[NativeEngine.POLL_HAS_RESULT] != 0);
        setWidgetInteractive(btnExportJson, idle && hasRes);
        setWidgetInteractive(btnExportBmp, idle && hasRes);
    }

    private void syncResPresetFromEdits() {
        if (spResPreset == null || etWidth == null || etHeight == null) return;
        int w = parseIntSafe(etWidth, -1);
        int h = parseIntSafe(etHeight, -1);
        int match = RES_PRESET_W.length; // Custom (Manual WxH)
        for (int i = 0; i < RES_PRESET_W.length; i++) {
            if (w == RES_PRESET_W[i] && h == RES_PRESET_H[i]) {
                match = i;
                break;
            }
        }
        if (spResPreset.getSelectedItemPosition() != match || lastResPresetPos != match) {
            boolean prev = updatingUi;
            updatingUi = true;
            lastResPresetPos = match;
            spResPreset.setSelection(match, false);
            updatingUi = prev;
        }
    }

    private void refreshExecutionPlan() {
        int presetEnum = getSelectedPresetEnum();
        int tmode = resolveThreadModeArg();
        int isa = getSelectedIsaEnum();
        int detail = spDetail.getSelectedItemPosition() + 1;
        int w = parseIntSafe(etWidth, 1920);
        int h = parseIntSafe(etHeight, 1080);
        int spp = parseIntSafe(etSpp, 16);
        int bounces = parseIntSafe(etBounces, 6);
        int cores = parseIntSafe(etCores, deviceCaps[NativeEngine.CAP_PHYS_CORES]);
        int threads = parseIntSafe(etThreads, deviceCaps[NativeEngine.CAP_LOGICAL_THRDS]);
        int bIdx = spBucket.getSelectedItemPosition();
        int bucket = (bIdx >= 0 && bIdx < BUCKET_VALUES.length) ? BUCKET_VALUES[bIdx] : 0;
        int duration = Math.max(0, parseIntSafe(etDuration, 0));
        int ramp = Math.max(0, parseIntSafe(etRamp, 160));
        int pinMode = resolvePinModeArg();
        String pinSpec = (pinMode != NativeEngine.PIN_AUTO) ? etPinSpec.getText().toString().trim() : "";

        String plan = NativeEngine.nativePreviewPlan(
                presetEnum, tmode, isa, detail, w, h, spp, bounces,
                cores, threads, bucket, duration, ramp, pinMode, pinSpec);
        if (plan != null) {
            tvActivePlan.setText(plan);
        }
    }

    private int parseIntSafe(EditText et, int fallback) {
        if (et == null) return fallback;
        String s = et.getText().toString().trim();
        if (s.isEmpty()) return fallback;
        try {
            return Integer.parseInt(s);
        } catch (NumberFormatException e) {
            return fallback;
        }
    }

    private long estimateRequiredMb(int presetEnum, int w, int h, int detail) {
        long rw = Math.max(1920L, Math.min(30720L, (long) w));
        long rh = Math.max(1080L, Math.min(17280L, (long) h));
        int d = Math.max(1, Math.min(4, detail));
        if (presetEnum == NativeEngine.PRESET_CLASSIC_1080) { rw = 1920; rh = 1080; d = 2; }
        else if (presetEnum == NativeEngine.PRESET_XTREME_4K) { rw = 3840; rh = 2160; d = 2; }
        else if (presetEnum == NativeEngine.PRESET_XTREME_8K) { rw = 7680; rh = 4320; d = 2; }
        else if (presetEnum == NativeEngine.PRESET_XTREME_16K) { rw = 15360; rh = 8640; d = 2; }
        else if (presetEnum == NativeEngine.PRESET_XTREME_32K) { rw = 30720; rh = 17280; d = 2; }
        long fbMb = (rw * rh * 3L) / (1024L * 1024L);
        long sceneMb = (d >= 4) ? 1600L : 64L;
        return fbMb + sceneMb;
    }

    private void confirmMemoryAndStart(final boolean isVerifyIsa) {
        final int presetEnum = getSelectedPresetEnum();
        final int w = parseIntSafe(etWidth, 1920);
        final int h = parseIntSafe(etHeight, 1080);
        final int detail = spDetail.getSelectedItemPosition() + 1;
        final long estMb = estimateRequiredMb(presetEnum, w, h, detail);
        final long availMb = Math.max(256L, deviceCaps[NativeEngine.CAP_AVAIL_RAM_MB]);

        if (!autotestActive && estMb > availMb) {
            new AlertDialog.Builder(this)
                    .setTitle("High Memory Warning")
                    .setMessage("Estimated working set is ~" + estMb + " MB, while available RAM is ~"
                            + availMb + " MB. Continue anyway?")
                    .setPositiveButton("Continue", new DialogInterface.OnClickListener() {
                        @Override
                        public void onClick(DialogInterface d, int which) {
                            if (isVerifyIsa) {
                                onClickVerifyIsa();
                            } else {
                                launchBenchmarkNow();
                            }
                        }
                    })
                    .setNegativeButton("Cancel", null)
                    .show();
        } else {
            if (isVerifyIsa) {
                onClickVerifyIsa();
            } else {
                launchBenchmarkNow();
            }
        }
    }

    private void onClickRunOrCancel() {
        pollEngineState();
        if (pollInts[NativeEngine.POLL_RUNNING] != 0) {
            NativeEngine.nativeCancel();
            pollEngineState();
            return;
        }
        confirmMemoryAndStart(false);
    }

    private void onClickVerifyIsaGuarded() {
        pollEngineState();
        if (pollInts[NativeEngine.POLL_RUNNING] != 0) return;
        confirmMemoryAndStart(true);
    }

    private boolean launchBenchmarkNow() {
        int presetEnum = getSelectedPresetEnum();
        int tmode = resolveThreadModeArg();
        int isa = getSelectedIsaEnum();
        int detail = spDetail.getSelectedItemPosition() + 1;
        int w = parseIntSafe(etWidth, 1920);
        int h = parseIntSafe(etHeight, 1080);
        int spp = parseIntSafe(etSpp, 16);
        int bounces = parseIntSafe(etBounces, 6);
        int cores = parseIntSafe(etCores, deviceCaps[NativeEngine.CAP_PHYS_CORES]);
        int threads = parseIntSafe(etThreads, deviceCaps[NativeEngine.CAP_LOGICAL_THRDS]);
        int bIdx = spBucket.getSelectedItemPosition();
        int bucket = (bIdx >= 0 && bIdx < BUCKET_VALUES.length) ? BUCKET_VALUES[bIdx] : 0;
        int duration = Math.max(0, parseIntSafe(etDuration, 0));
        int ramp = Math.max(0, parseIntSafe(etRamp, 160));
        int pinMode = resolvePinModeArg();
        String pinSpec = (pinMode != NativeEngine.PIN_AUTO) ? etPinSpec.getText().toString().trim() : "";

        boolean ok = NativeEngine.nativeStartBenchmark(
                presetEnum, tmode, isa, detail, w, h, spp, bounces,
                cores, threads, bucket, duration, ramp, pinMode, pinSpec);
        if (!ok) {
            Toast.makeText(this, "Could not start benchmark (busy or OOM).", Toast.LENGTH_SHORT).show();
            return false;
        }
        startPolling();
        return true;
    }

    private boolean onClickVerifyIsa() {
        pollEngineState();
        if (pollInts[NativeEngine.POLL_RUNNING] != 0) return false;
        int presetEnum = getSelectedPresetEnum();
        int tmode = resolveThreadModeArg();
        int detail = spDetail.getSelectedItemPosition() + 1;
        int w = parseIntSafe(etWidth, 1920);
        int h = parseIntSafe(etHeight, 1080);
        int spp = parseIntSafe(etSpp, 16);
        int bounces = parseIntSafe(etBounces, 6);
        int cores = parseIntSafe(etCores, deviceCaps[NativeEngine.CAP_PHYS_CORES]);
        int threads = parseIntSafe(etThreads, deviceCaps[NativeEngine.CAP_LOGICAL_THRDS]);
        int bIdx = spBucket.getSelectedItemPosition();
        int bucket = (bIdx >= 0 && bIdx < BUCKET_VALUES.length) ? BUCKET_VALUES[bIdx] : 0;
        int pinMode = resolvePinModeArg();
        String pinSpec = (pinMode != NativeEngine.PIN_AUTO) ? etPinSpec.getText().toString().trim() : "";

        boolean ok = NativeEngine.nativeStartVerifyIsa(
                presetEnum, tmode, detail, w, h, spp, bounces,
                cores, threads, bucket, pinMode, pinSpec);
        if (!ok) {
            Toast.makeText(this, "Could not start ISA Parity Suite (busy or OOM).", Toast.LENGTH_SHORT).show();
            return false;
        }
        startPolling();
        return true;
    }

    private void onClickSentinel() {
        pollEngineState();
        if (pollInts[NativeEngine.POLL_RUNNING] != 0) return;
        int isa = getSelectedIsaEnum();
        String out = NativeEngine.nativeRunSentinel(isa);
        tvStatus.setText("Golden Sentinel: " + out);
        Toast.makeText(this, out, Toast.LENGTH_LONG).show();
    }

    private void onClickCopyReport() {
        String txt = tvReport.getText().toString();
        ClipboardManager cm = (ClipboardManager) getSystemService(Context.CLIPBOARD_SERVICE);
        if (cm != null) {
            cm.setPrimaryClip(ClipData.newPlainText("ZAPT V2.01 Report", txt));
            Toast.makeText(this, "Verification report copied to clipboard.", Toast.LENGTH_SHORT).show();
        }
    }

    private void onClickExport(boolean isJson) {
        pollEngineState();
        if (pollInts[NativeEngine.POLL_RUNNING] != 0) return;
        File dir = getExternalFilesDir(null);
        if (dir == null) dir = getFilesDir();
        if (dir != null && !dir.exists()) {
            dir.mkdirs();
        }
        String stamp = new SimpleDateFormat("yyyyMMdd_HHmmss", Locale.US).format(new Date());
        String ext = isJson ? ".json" : ".bmp";
        File outFile = new File(dir, "zapt_v20_" + stamp + ext);
        boolean ok = isJson
                ? NativeEngine.nativeExportJson(outFile.getAbsolutePath())
                : NativeEngine.nativeExportBmp(outFile.getAbsolutePath());
        if (ok) {
            tvStatus.setText("Saved: " + outFile.getAbsolutePath());
            Toast.makeText(this, "Saved to " + outFile.getAbsolutePath(), Toast.LENGTH_LONG).show();
        } else {
            Toast.makeText(this, "Export failed (run a benchmark first).", Toast.LENGTH_SHORT).show();
        }
    }

    private void startPolling() {
        uiHandler.removeCallbacks(pollTask);
        pollEngineState();
        uiHandler.postDelayed(pollTask, POLL_INTERVAL_MS);
    }

    private void pollEngineState() {
        String status = NativeEngine.nativePollProgress(pollInts, pollDoubles);
        boolean running = (pollInts[NativeEngine.POLL_RUNNING] != 0);
        int done = pollInts[NativeEngine.POLL_DONE_BUCKETS];
        int total = pollInts[NativeEngine.POLL_TOTAL_BUCKETS];
        int pass = pollInts[NativeEngine.POLL_PASS];
        int durSec = pollInts[NativeEngine.POLL_DURATION_SEC];
        int drift = pollInts[NativeEngine.POLL_SHA_DRIFT];
        int resSeq = pollInts[NativeEngine.POLL_RESULT_SEQ];
        double elapsedS = pollDoubles[NativeEngine.POLL_D_ELAPSED_S];

        if (status != null) {
            tvStatus.setText(status);
        }

        if (total > 0) {
            int permille = (int) Math.min(1000L, (done * 1000L) / total);
            pbProgress.setProgress(permille);
        } else {
            pbProgress.setProgress(0);
        }

        StringBuilder meta = new StringBuilder();
        meta.append(String.format(Locale.US, "Buckets: %d/%d | Elapsed: %.2f s", done, total, elapsedS));
        if (durSec > 0) {
            meta.append(String.format(Locale.US, " | Pass #%d / %ds | Drift: %d", pass, durSec, drift));
        } else if (pollInts[NativeEngine.POLL_MODE] == 2) {
            meta.append(String.format(Locale.US, " | ISA Step #%d", pass));
        }
        tvProgressMeta.setText(meta.toString());

        if (running || resSeq != lastResultSeq) {
            if (previewBitmap != null && !previewBitmap.isRecycled()
                    && NativeEngine.nativeCopyPreviewArgb(previewArgb, PREVIEW_W, PREVIEW_H)) {
                previewBitmap.setPixels(previewArgb, 0, PREVIEW_W, 0, 0, PREVIEW_W, PREVIEW_H);
                ivViewport.invalidate();
            }
        }

        if (resSeq != lastResultSeq) {
            lastResultSeq = resSeq;
            String report = NativeEngine.nativeGetResultText();
            if (report != null && !report.isEmpty()) {
                tvReport.setText(report);
            }
        }

        if (running != wasRunning) {
            wasRunning = running;
            if (running) {
                getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
                btnRun.setText("Cancel Run");
                btnRun.setBackground(makeBox(COL_RED, COL_BORDER, 6));
            } else {
                if (!autotestActive) {
                    getWindow().clearFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
                }
                btnRun.setText("Run Benchmark");
                btnRun.setBackground(makeBox(COL_GREEN, COL_BORDER, 6));
            }
        }
        applyControlEnabledStates(!running);
    }

    // =========================================================================
    // Package-private UI hooks for ApkSelfTest (--es autotest quick|full|heavy)
    // =========================================================================
    int[] uiGetDeviceCaps() {
        return deviceCaps;
    }

    File uiGetExportDir() {
        File dir = getExternalFilesDir(null);
        if (dir == null) dir = getFilesDir();
        if (dir != null && !dir.exists()) {
            dir.mkdirs();
        }
        return dir;
    }

    void uiSetPresetIndex(int idx) {
        if (idx >= 0 && idx < PRESET_ENUMS.length) {
            spPreset.setSelection(idx, false);
            syncConfigState();
        }
    }

    void uiSetCpuAllocIndex(int idx) {
        if (idx >= 0 && idx < spCpuAlloc.getCount()) {
            spCpuAlloc.setSelection(idx, false);
            syncConfigState();
        }
    }

    void uiSetIsaByEnum(int isaEnum) {
        int idx = isaEnumValues.indexOf(isaEnum);
        if (idx >= 0) {
            spIsa.setSelection(idx, false);
            refreshExecutionPlan();
        }
    }

    void uiSetBucketIndex(int idx) {
        if (idx >= 0 && idx < BUCKET_VALUES.length) {
            spBucket.setSelection(idx, false);
            refreshExecutionPlan();
        }
    }

    void uiSetCustomFields(int detailIdx, String w, String h, String spp, String bounces,
                           String cores, String threads, String dur, String ramp, String pinSpec) {
        updatingUi = true;
        if (detailIdx >= 0 && detailIdx < DETAIL_LABELS.length) {
            spDetail.setSelection(detailIdx, false);
        }
        if (w != null) etWidth.setText(w);
        if (h != null) etHeight.setText(h);
        if (spp != null) etSpp.setText(spp);
        if (bounces != null) etBounces.setText(bounces);
        if (cores != null) etCores.setText(cores);
        if (threads != null) etThreads.setText(threads);
        if (dur != null) etDuration.setText(dur);
        if (ramp != null) etRamp.setText(ramp);
        if (pinSpec != null) etPinSpec.setText(pinSpec);
        syncResPresetFromEdits();
        updatingUi = false;
        refreshExecutionPlan();
    }

    void uiSetResPresetIndex(int idx) {
        if (idx >= 0 && idx < RES_PRESET_LABELS.length) {
            updatingUi = true;
            lastResPresetPos = idx;
            spResPreset.setSelection(idx, false);
            if (idx < RES_PRESET_W.length) {
                etWidth.setText(String.valueOf(RES_PRESET_W[idx]));
                etHeight.setText(String.valueOf(RES_PRESET_H[idx]));
            }
            updatingUi = false;
            refreshExecutionPlan();
        }
    }

    int uiGetResPresetIndex() {
        return spResPreset.getSelectedItemPosition();
    }

    boolean uiIsOfficialLockedOk() {
        return !spIsa.isEnabled()
                && !spBucket.isEnabled()
                && !etDuration.isEnabled()
                && !etRamp.isEnabled()
                && spIsa.getAlpha() < 0.5f
                && spBucket.getAlpha() < 0.5f
                && tvOfficialLockBanner.getVisibility() == View.VISIBLE
                && boxCustomScene.getVisibility() == View.GONE
                && spIsa.getSelectedItemPosition() == 0
                && spBucket.getSelectedItemPosition() == 0
                && "0".equals(etDuration.getText().toString().trim())
                && "160".equals(etRamp.getText().toString().trim());
    }

    boolean uiIsCustomUnlockedOk() {
        return spIsa.isEnabled()
                && spBucket.isEnabled()
                && etDuration.isEnabled()
                && etRamp.isEnabled()
                && spIsa.getAlpha() > 0.9f
                && tvOfficialLockBanner.getVisibility() == View.GONE
                && boxCustomScene.getVisibility() == View.VISIBLE;
    }

    int uiGetCpuAllocCount() {
        return spCpuAlloc.getCount();
    }

    boolean uiIsCustomCtVisible() {
        return boxAllocCustomCt.getVisibility() == View.VISIBLE;
    }

    boolean uiIsPinVisible() {
        return boxAllocPin.getVisibility() == View.VISIBLE;
    }

    String uiGetActivePlanText() {
        return tvActivePlan.getText().toString();
    }

    String uiGetReportText() {
        return tvReport.getText().toString();
    }

    boolean uiTriggerBenchmark() {
        pollEngineState();
        if (pollInts[NativeEngine.POLL_RUNNING] != 0 || !btnRun.isEnabled()) return false;
        btnRun.performClick();
        pollEngineState();
        return (pollInts[NativeEngine.POLL_RUNNING] != 0) || (pollInts[NativeEngine.POLL_RESULT_SEQ] != lastResultSeq);
    }

    boolean uiTriggerVerifyIsa() {
        pollEngineState();
        if (pollInts[NativeEngine.POLL_RUNNING] != 0 || !btnVerifyIsa.isEnabled()) return false;
        btnVerifyIsa.performClick();
        pollEngineState();
        return (pollInts[NativeEngine.POLL_RUNNING] != 0) || (pollInts[NativeEngine.POLL_RESULT_SEQ] != lastResultSeq);
    }

    void uiTriggerCancel() {
        pollEngineState();
        if (pollInts[NativeEngine.POLL_RUNNING] != 0 && btnRun.isEnabled()) {
            btnRun.performClick();
        } else {
            NativeEngine.nativeCancel();
            pollEngineState();
        }
    }

    void uiForcePoll() {
        pollEngineState();
    }

    String uiGetStatusText() {
        return tvStatus.getText().toString();
    }

    String uiTestSentinelButton() {
        pollEngineState();
        if (!btnSentinel.isEnabled()) return "FAIL: btnSentinel disabled";
        btnSentinel.performClick();
        return tvStatus.getText().toString();
    }

    boolean uiTestExportButton(boolean isJson) {
        pollEngineState();
        Button targetBtn = isJson ? btnExportJson : btnExportBmp;
        if (!targetBtn.isEnabled()) return false;
        targetBtn.performClick();
        String st = tvStatus.getText().toString();
        if (st == null || !st.startsWith("Saved: ")) return false;
        File f = new File(st.substring("Saved: ".length()).trim());
        boolean ok = f.exists() && f.length() > 64L;
        if (f.exists()) {
            // Keep app export directory clean during automated self-test
            f.delete();
        }
        return ok;
    }

    boolean uiTestCopyReportToClipboard() {
        if (!btnCopyReport.isEnabled()) return false;
        btnCopyReport.performClick();
        ClipboardManager cm = (ClipboardManager) getSystemService(Context.CLIPBOARD_SERVICE);
        if (cm == null || !cm.hasPrimaryClip()) return false;
        ClipData cd = cm.getPrimaryClip();
        if (cd == null || cd.getItemCount() <= 0) return false;
        CharSequence cs = cd.getItemAt(0).getText();
        return cs != null && cs.length() > 32;
    }

    void uiSetAutotestDisplay(String status, String report) {
        if (status != null) tvStatus.setText(status);
        if (report != null) tvReport.setText(report);
    }

    void uiFinishAutotest(String finalStatus, String finalReport) {
        autotestActive = false;
        getWindow().clearFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        pollEngineState();
        if (finalStatus != null) tvStatus.setText(finalStatus);
        if (finalReport != null) tvReport.setText(finalReport);
    }
}
