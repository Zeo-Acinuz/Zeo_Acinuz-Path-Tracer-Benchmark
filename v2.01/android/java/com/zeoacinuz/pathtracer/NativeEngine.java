package com.zeoacinuz.pathtracer;

/**
 * JNI bridge to libzapt_v20.so (Zeo_Acinuz Path Tracer Benchmark V2.01).
 * Pure Android SDK - zero third-party dependencies.
 */
public final class NativeEngine {
    static {
        System.loadLibrary("zapt_v20");
    }

    private NativeEngine() {}

    public static final int PRESET_XTREME_4K    = 0;
    public static final int PRESET_XTREME_8K    = 1;
    public static final int PRESET_XTREME_16K   = 2;
    public static final int PRESET_XTREME_32K   = 3;
    public static final int PRESET_CLASSIC_1080 = 4;
    public static final int PRESET_CUSTOM       = 5;

    public static final int TMODE_ALL_CORE      = 0;
    public static final int TMODE_SINGLE_CORE   = 1;
    public static final int TMODE_SINGLE_THREAD = 2;
    public static final int TMODE_CUSTOM        = 3;

    public static final int ISA_AUTO   = -1;
    public static final int ISA_SCALAR = 0;
    public static final int ISA_NEON   = 4;
    public static final int ISA_SVE    = 5;

    public static final int PIN_AUTO    = 0;
    public static final int PIN_CORES   = 1;
    public static final int PIN_THREADS = 2;

    public static final int CAP_PHYS_CORES     = 0;
    public static final int CAP_LOGICAL_THRDS  = 1;
    public static final int CAP_SINGLE_CORE_T  = 2;
    public static final int CAP_CORE_TIERS     = 3;
    public static final int CAP_HAS_NEON       = 4;
    public static final int CAP_HAS_SVE        = 5;
    public static final int CAP_SVE_VL_BYTES   = 6;
    public static final int CAP_BEST_ISA       = 7;
    public static final int CAP_RAM_MB         = 8;
    public static final int CAP_AVAIL_RAM_MB   = 9;
    public static final int CAP_IS_HYBRID      = 10;
    public static final int CAP_L3_LESS_CORES  = 11;

    public static final int POLL_RUNNING       = 0;
    public static final int POLL_MODE          = 1;
    public static final int POLL_DONE_BUCKETS  = 2;
    public static final int POLL_TOTAL_BUCKETS = 3;
    public static final int POLL_PASS          = 4;
    public static final int POLL_DURATION_SEC  = 5;
    public static final int POLL_SHA_DRIFT     = 6;
    public static final int POLL_FB_W          = 7;
    public static final int POLL_FB_H          = 8;
    public static final int POLL_HAS_RESULT    = 9;
    public static final int POLL_VALID_SCORE   = 10;
    public static final int POLL_RESULT_SEQ    = 11;

    public static final int POLL_D_ELAPSED_S   = 0;
    public static final int POLL_D_SCORE_PTS   = 1;
    public static final int POLL_D_MRAYS_S     = 2;
    public static final int POLL_D_RENDER_MS   = 3;

    public static native boolean nativeInit();
    public static native String nativeGetDeviceSummary();
    public static native String nativeGetCoreLegend();
    public static native int[] nativeGetCaps();
    public static native String nativeRunSentinel(int isaIdx);

    public static native String nativePreviewPlan(
            int presetIdx, int threadModeIdx, int isaIdx, int detailLevel,
            int width, int height, int spp, int bounces,
            int reqCores, int reqThreads, int bucketSize,
            int durationSec, int rampMs, int pinModeIdx, String pinSpec);

    public static native boolean nativeStartBenchmark(
            int presetIdx, int threadModeIdx, int isaIdx, int detailLevel,
            int width, int height, int spp, int bounces,
            int reqCores, int reqThreads, int bucketSize,
            int durationSec, int rampMs, int pinModeIdx, String pinSpec);

    public static native boolean nativeStartVerifyIsa(
            int presetIdx, int threadModeIdx, int detailLevel,
            int width, int height, int spp, int bounces,
            int reqCores, int reqThreads, int bucketSize,
            int pinModeIdx, String pinSpec);

    public static native void nativeCancel();
    public static native String nativePollProgress(int[] outInts, double[] outDoubles);
    public static native boolean nativeCopyPreviewArgb(int[] dstArgb, int dstW, int dstH);
    public static native String nativeGetResultText();
    public static native boolean nativeExportJson(String path);
    public static native boolean nativeExportBmp(String path);
    public static native void nativeShutdown();
}
