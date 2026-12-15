package com.zeoacinuz.pathtracer;

import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.nio.charset.StandardCharsets;
import java.util.Locale;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.atomic.AtomicReference;

/**
 * Automated 10-Gate Android APK + GUI + Hash Integrity Validation Harness.
 * Invoked exclusively via ADB:
 *   adb shell am start -W -n com.zeoacinuz.pathtracer/.MainActivity --es autotest full
 * Modes: quick | full | heavy (adds D4 4.48M-tri DRAM spill gate)
 * Zero external dependencies.
 */
final class ApkSelfTest implements Runnable {

    private static final String GOLDEN_SENTINEL =
            "63c85c40ff78d8fbcaef60031a402e3a6a602502c70ad3b50c109b6b8fc210ec";
    private static final String GOLDEN_CLASSIC_1080P =
            "5e341cbdd52efdbfb39b552038ca001548af0e91e7bb04c8c64a9e8947a85191";
    private static final long EXPECTED_1080P_BMP_BYTES = 1920L * 1080L * 3L + 54L;

    private static final int PRESET_IDX_CLASSIC = 0;
    private static final int PRESET_IDX_XTREME4K = 1;
    private static final int PRESET_IDX_XTREME8K = 2;
    private static final int PRESET_IDX_XTREME16K = 3;
    private static final int PRESET_IDX_XTREME32K = 4;
    private static final int PRESET_IDX_CUSTOM = 5;

    private final MainActivity activity;
    private final String mode;
    private final StringBuilder log = new StringBuilder();
    private final int[] pollI = new int[12];
    private final double[] pollD = new double[4];
    private final int[] previewBuf = new int[320 * 180];

    private int passedGates = 0;
    private int failedGates = 0;
    private String ref1080p1SppSha = "";

    ApkSelfTest(MainActivity activity, String mode) {
        this.activity = activity;
        this.mode = (mode != null && !mode.isEmpty()) ? mode : "full";
    }

    @Override
    public void run() {
        long tStart = System.currentTimeMillis();
        log.append("========================================================================\n");
        log.append(" Zeo_Acinuz Path Tracer Benchmark V2.01 - APK 10-Gate GUI+SHA Harness\n");
        log.append(" Mode: ").append(mode.toUpperCase(Locale.US)).append("\n");
        log.append("========================================================================\n\n");

        final File outDir = runUiResult(new UiCallable<File>() {
            @Override public File call() { return activity.uiGetExportDir(); }
        });

        try {
            runGate(1, "Device Telemetry, Core Legend & Golden Sentinel (All ISAs)", new GateBody() {
                @Override public String execute() { return gate1TelemetryAndSentinel(); }
            });
            runGate(2, "GUI Official-Preset Lock & Reset Enforcement", new GateBody() {
                @Override public String execute() { return gate2GuiOfficialLocks(); }
            });
            runGate(3, "GUI Mutually-Exclusive CPU Allocation & Live Execution Plan", new GateBody() {
                @Override public String execute() { return gate3GuiCpuAllocationAndPlan(); }
            });
            runGate(4, "Official CLASSIC-1080P Multi-ISA 0-Byte Parity Suite (UI)", new GateBody() {
                @Override public String execute() { return gate4ClassicParity(); }
            });
            runGate(5, "Soft-Ramp Parity (0ms vs 160ms) & 5s Continuous Soak (0 Drift)", new GateBody() {
                @Override public String execute() { return gate5RampAndSoak(); }
            });
            runGate(6, "Bucket Size Parity Sweep (8x8..256x256, Exact SHA Lock)", new GateBody() {
                @Override public String execute() { return gate6BucketSweep(); }
            });
            runGate(7, "Odd Resolution (1921x1081) + Extreme Bounces (1b/16b) + 8x8 Preview", new GateBody() {
                @Override public String execute() { return gate7OddResAndBounces(); }
            });
            runGate(8, "Strict-LCD Cache Ladder Multi-ISA Parity (D1..D3" + ("heavy".equals(mode) ? "+D4" : "") + ")", new GateBody() {
                @Override public String execute() { return gate8DetailLadder(); }
            });
            runGate(9, "Hybrid Pinning, Garbage-Pin Resilience & 3x Rapid Cancel/Restart", new GateBody() {
                @Override public String execute() { return gate9PinningAndCancelStress(); }
            });
            runGate(10, "Clipboard Copy + JSON/BMP Export + 1080p Canonical Lock", new GateBody() {
                @Override public String execute() { return gate10ExportsAndClipboard(outDir); }
            });
        } catch (Throwable t) {
            failedGates++;
            log.append("[FATAL] Unhandled exception: ").append(t.toString()).append("\n");
        }

        double totalSec = (System.currentTimeMillis() - tStart) / 1000.0;
        boolean allOk = (failedGates == 0 && passedGates == 10);
        log.append("\n========================================================================\n");
        log.append(String.format(Locale.US, " SUMMARY: %d/10 PASSED | %d FAILED | Elapsed: %.2f s\n",
                passedGates, failedGates, totalSec));
        log.append(" VERDICT: ").append(allOk ? "ALL 10 APK+GUI GATES PASSED" : "FAILED").append("\n");
        log.append("========================================================================\n");

        final String finalReport = log.toString();
        final String finalStatus = allOk
                ? String.format(Locale.US, "AUTOTEST PASS: 10/10 Gates Passed (%.1fs)", totalSec)
                : String.format(Locale.US, "AUTOTEST FAIL: %d/10 Passed, %d Failed", passedGates, failedGates);

        writeTextFile(new File(outDir, "zapt_apk_selftest_report.txt"), finalReport);
        // Write completion marker LAST so ADB poller never reads a partial report
        writeTextFile(new File(outDir, "zapt_apk_selftest_done.txt"), allOk ? "PASS\n" : "FAIL\n");

        runUiSync(new Runnable() {
            @Override public void run() {
                activity.uiFinishAutotest(finalStatus, finalReport);
            }
        });
    }

    private String gate1TelemetryAndSentinel() {
        String sum = NativeEngine.nativeGetDeviceSummary();
        String leg = NativeEngine.nativeGetCoreLegend();
        int[] caps = NativeEngine.nativeGetCaps();
        if (sum == null || sum.isEmpty()) return "FAIL: Device summary empty";
        if (sum.contains("tiers) (")) return "FAIL: Duplicate tier text in device summary";
        if (sum.contains("UNAVAILABLE")) return "FAIL: Engine self-hash UNAVAILABLE";
        if (leg == null || !leg.contains("C0=CPU")) return "FAIL: Core legend malformed: " + leg;
        if (caps == null || caps.length < 12 || caps[NativeEngine.CAP_PHYS_CORES] < 1) {
            return "FAIL: Invalid device caps";
        }
        String sScalar = NativeEngine.nativeRunSentinel(NativeEngine.ISA_SCALAR);
        if (sScalar == null || !sScalar.startsWith("PASS|") || !sScalar.contains(GOLDEN_SENTINEL)) {
            return "FAIL: Scalar Sentinel mismatch: " + sScalar;
        }
        if (caps[NativeEngine.CAP_HAS_NEON] != 0) {
            String sNeon = NativeEngine.nativeRunSentinel(NativeEngine.ISA_NEON);
            if (sNeon == null || !sNeon.startsWith("PASS|") || !sNeon.contains(GOLDEN_SENTINEL)) {
                return "FAIL: NEON Sentinel mismatch: " + sNeon;
            }
        }
        if (caps[NativeEngine.CAP_HAS_SVE] != 0) {
            String sSve = NativeEngine.nativeRunSentinel(NativeEngine.ISA_SVE);
            if (sSve == null || !sSve.startsWith("PASS|") || !sSve.contains(GOLDEN_SENTINEL)) {
                return "FAIL: SVE Sentinel mismatch: " + sSve;
            }
        }
        String uiSentStatus = runUiResult(new UiCallable<String>() {
            @Override public String call() { return activity.uiTestSentinelButton(); }
        });
        if (uiSentStatus == null || !uiSentStatus.contains("PASS|") || !uiSentStatus.contains(GOLDEN_SENTINEL)) {
            return "FAIL: UI Golden Sentinel button status mismatch: " + uiSentStatus;
        }
        log.append("  Device  : ").append(sum.replace("\n", " | ")).append("\n");
        log.append("  CoreMap : ").append(leg).append("\n");
        log.append("  UI Sent : ").append(uiSentStatus).append("\n");
        return null;
    }

    private String gate2GuiOfficialLocks() {
        return runUiResult(new UiCallable<String>() {
            @Override public String call() {
                activity.uiSetPresetIndex(PRESET_IDX_CUSTOM);
                if (!activity.uiIsCustomUnlockedOk()) {
                    return "FAIL: Custom preset did not unlock override controls";
                }
                activity.uiSetIsaByEnum(NativeEngine.ISA_SCALAR);
                activity.uiSetBucketIndex(1);
                activity.uiSetCustomFields(0, "1920", "1080", "1", "6", null, null, "5", "0", null);
                String planCust = activity.uiGetActivePlanText();
                if (!planCust.contains("CUSTOM / DIAGNOSTIC") || !planCust.contains("Scalar (Manual Override)")) {
                    return "FAIL: Custom execution plan mismatch: " + planCust;
                }

                // Exercise quick Resolution Preset spinner (4K -> 3840x2160, then 1080p -> 1920x1080)
                activity.uiSetResPresetIndex(2); // 4K
                String plan4k = activity.uiGetActivePlanText();
                if (activity.uiGetResPresetIndex() != 2 || !plan4k.contains("3840x2160")) {
                    return "FAIL: Custom Resolution Preset 4K mismatch: " + plan4k;
                }
                activity.uiSetResPresetIndex(0); // 1080p
                String plan1080 = activity.uiGetActivePlanText();
                if (activity.uiGetResPresetIndex() != 0 || !plan1080.contains("1920x1080")) {
                    return "FAIL: Custom Resolution Preset 1080p mismatch: " + plan1080;
                }

                activity.uiSetPresetIndex(PRESET_IDX_CLASSIC);
                if (!activity.uiIsOfficialLockedOk()) {
                    return "FAIL: CLASSIC-1080P failed to lock/reset ISA, Bucket, Soak, Ramp";
                }
                String planOff = activity.uiGetActivePlanText();
                if (!planOff.contains("OFFICIAL [LOCKED] (CLASSIC-1080P)") || !planOff.contains("Auto Best")) {
                    return "FAIL: Official CLASSIC plan mismatch: " + planOff;
                }

                int[] officialIdx = {
                        PRESET_IDX_XTREME4K, PRESET_IDX_XTREME8K, PRESET_IDX_XTREME16K, PRESET_IDX_XTREME32K
                };
                String[] officialSig = {
                        "3840x2160 @ 512 spp", "7680x4320 @ 1024 spp",
                        "15360x8640 @ 2048 spp", "30720x17280 @ 4096 spp"
                };
                for (int oi = 0; oi < officialIdx.length; oi++) {
                    activity.uiSetPresetIndex(officialIdx[oi]);
                    if (!activity.uiIsOfficialLockedOk()) {
                        return "FAIL: Official preset idx " + officialIdx[oi] + " failed to lock controls";
                    }
                    String pl = activity.uiGetActivePlanText();
                    if (!pl.contains(officialSig[oi]) || !pl.contains("OFFICIAL [LOCKED]")) {
                        return "FAIL: Official preset plan mismatch (" + officialSig[oi] + "): " + pl;
                    }
                }
                return null;
            }
        });
    }

    private String gate3GuiCpuAllocationAndPlan() {
        return runUiResult(new UiCallable<String>() {
            @Override public String call() {
                int physC = Math.max(1, activity.uiGetDeviceCaps()[NativeEngine.CAP_PHYS_CORES]);

                activity.uiSetPresetIndex(PRESET_IDX_CLASSIC);
                if (activity.uiGetCpuAllocCount() != 3) {
                    return "FAIL: Official CPU Alloc spinner count=" + activity.uiGetCpuAllocCount() + " (expected 3)";
                }
                if (activity.uiIsCustomCtVisible() || activity.uiIsPinVisible()) {
                    return "FAIL: Custom C/T or Pin panel visible under Official preset";
                }
                activity.uiSetCpuAllocIndex(1);
                String plan1c = activity.uiGetActivePlanText();
                if (!plan1c.contains("1C / 1T") || !plan1c.contains("Ranked C[0]")) {
                    return "FAIL: Single Core plan mismatch: " + plan1c;
                }
                activity.uiSetCpuAllocIndex(2);
                String plan1t = activity.uiGetActivePlanText();
                if (!plan1t.contains("1C / 1T") || !plan1t.contains("Ranked C[0]")) {
                    return "FAIL: Single Thread plan mismatch: " + plan1t;
                }

                activity.uiSetPresetIndex(PRESET_IDX_CUSTOM);
                if (activity.uiGetCpuAllocCount() != 6) {
                    return "FAIL: Custom CPU Alloc spinner count=" + activity.uiGetCpuAllocCount() + " (expected 6)";
                }

                activity.uiSetCpuAllocIndex(3);
                if (!activity.uiIsCustomCtVisible() || activity.uiIsPinVisible()) {
                    return "FAIL: Custom C/T panel visibility broken";
                }
                int targetC = Math.min(2, physC);
                activity.uiSetCustomFields(-1, null, null, null, null,
                        String.valueOf(targetC), String.valueOf(targetC), null, null, null);
                String planCt = activity.uiGetActivePlanText();
                if (!planCt.contains(targetC + "C / " + targetC + "T")) {
                    return "FAIL: Custom C/T plan did not update: " + planCt;
                }

                activity.uiSetCpuAllocIndex(4);
                if (activity.uiIsCustomCtVisible() || !activity.uiIsPinVisible()) {
                    return "FAIL: Pin Specific Cores panel visibility broken";
                }
                activity.uiSetCustomFields(-1, null, null, null, null, null, null, null, null, "0");
                String planPin0 = activity.uiGetActivePlanText();
                if (!planPin0.contains("1C / 1T") || !planPin0.contains("Ranked C[0]")) {
                    return "FAIL: Pin Core 0 plan mismatch: " + planPin0;
                }

                activity.uiSetCustomFields(-1, null, null, null, null, null, null, null, null, "0-0,0");
                String planRange = activity.uiGetActivePlanText();
                if (!planRange.contains("1C / 1T") || !planRange.contains("Ranked C[0]")) {
                    return "FAIL: Pin Core range/dedup plan mismatch: " + planRange;
                }

                activity.uiSetCpuAllocIndex(5);
                if (activity.uiIsCustomCtVisible() || !activity.uiIsPinVisible()) {
                    return "FAIL: Pin Specific Threads panel visibility broken";
                }
                activity.uiSetCustomFields(-1, null, null, null, null, null, null, null, null, "0");
                String planPinT0 = activity.uiGetActivePlanText();
                if (!planPinT0.contains("1C / 1T") || !planPinT0.contains("Ranked C[0]")) {
                    return "FAIL: Pin Thread 0 plan mismatch: " + planPinT0;
                }

                activity.uiSetCpuAllocIndex(4);
                activity.uiSetCustomFields(-1, null, null, null, null, null, null, null, null, "abc");
                String planBad = activity.uiGetActivePlanText();
                if (!planBad.contains("fell back to All-Core")) {
                    return "FAIL: Garbage pin string did not report All-Core fallback: " + planBad;
                }

                activity.uiSetCpuAllocIndex(0);
                if (activity.uiIsCustomCtVisible() || activity.uiIsPinVisible()) {
                    return "FAIL: Sub-panels still visible under All Cores";
                }
                return null;
            }
        });
    }

    private String gate4ClassicParity() {
        runUiSync(new Runnable() {
            @Override public void run() {
                activity.uiSetPresetIndex(PRESET_IDX_CLASSIC);
                activity.uiSetCpuAllocIndex(0);
            }
        });
        String rep = runVerifyIsaAndWait(true);
        if (rep == null) return "FAIL: CLASSIC-1080P Verify All ISAs failed or timed out";
        if (!rep.contains("ALL ISA PATHS PASS (0-BYTE PARITY)")) return "FAIL: Parity verdict failed:\n" + rep;
        if (!rep.contains("EXACT 0-BYTE MATCH")) return "FAIL: Canonical golden mismatch:\n" + rep;
        if (!rep.contains(GOLDEN_CLASSIC_1080P)) return "FAIL: Locked CLASSIC-1080P SHA missing";
        if (!rep.contains("Spot:64/64")) return "FAIL: Spot-Verify not 64/64";
        log.append("  CLASSIC-1080P Parity PASS -> ").append(GOLDEN_CLASSIC_1080P).append("\n");
        return null;
    }

    private String gate5RampAndSoak() {
        configureCustom1080p1Spp(1, 0, 0, 0, 0, null);
        String rep0 = runBenchAndWait(false);
        String sha0 = extractField(rep0, "Frame SHA   :");
        if (sha0.length() != 64 || !rep0.contains("0-BYTE DIFF")) {
            return "FAIL: Ramp 0ms run invalid:\n" + rep0;
        }
        ref1080p1SppSha = sha0;

        configureCustom1080p1Spp(1, 0, 0, 160, 0, null);
        String rep160 = runBenchAndWait(false);
        String sha160 = extractField(rep160, "Frame SHA   :");
        if (!sha0.equals(sha160)) {
            return "FAIL: Ramp SHA mismatch: 0ms=" + sha0 + " vs 160ms=" + sha160;
        }

        configureCustom1080p1Spp(1, 0, 5, 160, 0, null);
        String repSoak = runBenchAndWait(false);
        String shaSoak = extractField(repSoak, "Frame SHA   :");
        if (!sha0.equals(shaSoak) || !repSoak.contains("SHA Drift: 0")) {
            return "FAIL: 5s Soak failed or drifted:\n" + repSoak;
        }
        log.append("  1080p@1spp Ref SHA : ").append(sha0).append(" (0ms == 160ms == 5s Soak, 0 Drift)\n");
        return null;
    }

    private String gate6BucketSweep() {
        int[] bucketIndices = "quick".equals(mode) ? new int[]{1, 6} : new int[]{1, 2, 3, 4, 5, 6};
        String[] bucketNames = {"Auto", "8x8", "16x16", "32x32", "64x64", "128x128", "256x256"};
        for (int bIdx : bucketIndices) {
            configureCustom1080p1Spp(1, bIdx, 0, 0, 0, null);
            String rep = runBenchAndWait(false);
            String sha = extractField(rep, "Frame SHA   :");
            if (!ref1080p1SppSha.equals(sha) || !rep.contains("0-BYTE DIFF")) {
                return "FAIL: Bucket " + bucketNames[bIdx] + " SHA mismatch! Got=" + sha + " Exp=" + ref1080p1SppSha;
            }
        }
        log.append("  Buckets verified   : ").append("quick".equals(mode) ? "8x8, 256x256" : "8x8..256x256 (all 6)").append(" -> 0-byte SHA match\n");
        return null;
    }

    private String gate7OddResAndBounces() {
        runUiSync(new Runnable() {
            @Override public void run() {
                activity.uiSetPresetIndex(PRESET_IDX_CUSTOM);
                activity.uiSetCpuAllocIndex(0);
                activity.uiSetIsaByEnum(NativeEngine.ISA_AUTO);
                activity.uiSetBucketIndex(1);
                activity.uiSetCustomFields(0, "1921", "1081", "1", "16", null, null, "0", "0", null);
            }
        });
        String rep16 = runVerifyIsaAndWait(true);
        if (rep16 == null || !rep16.contains("ALL ISA PATHS PASS (0-BYTE PARITY)")) {
            return "FAIL: Odd 1921x1081 16b 8x8 ISA parity failed:\n" + rep16;
        }

        runUiSync(new Runnable() {
            @Override public void run() {
                activity.uiSetCustomFields(0, "1921", "1081", "1", "1", null, null, "0", "0", null);
            }
        });
        String rep1 = runVerifyIsaAndWait(false);
        if (rep1 == null || !rep1.contains("ALL ISA PATHS PASS (0-BYTE PARITY)")) {
            return "FAIL: Odd 1921x1081 1b ISA parity failed:\n" + rep1;
        }
        log.append("  Odd 1921x1081 1b/16b + 8x8 Preview : ALL ISA PATHS PASS\n");
        return null;
    }

    private String gate8DetailLadder() {
        int[] details = "heavy".equals(mode) ? new int[]{0, 1, 2, 3}
                : ("quick".equals(mode) ? new int[]{0, 2} : new int[]{0, 1, 2});
        for (int dIdx : details) {
            configureCustom1080p1Spp(dIdx, 0, 0, 0, 0, null);
            String rep = runVerifyIsaAndWait(false);
            if (rep == null || !rep.contains("ALL ISA PATHS PASS (0-BYTE PARITY)")) {
                return "FAIL: Detail D" + (dIdx + 1) + " Multi-ISA parity failed:\n" + rep;
            }
            log.append("  Detail D").append(dIdx + 1).append(" Multi-ISA Parity : PASS\n");
        }
        return null;
    }

    private String gate9PinningAndCancelStress() {
        int physC = Math.max(1, runUiResult(new UiCallable<Integer>() {
            @Override public Integer call() { return activity.uiGetDeviceCaps()[NativeEngine.CAP_PHYS_CORES]; }
        }));

        configureCustom1080p1Spp(1, 0, 0, 0, 1, null);
        String rep1c = runBenchAndWait(false);
        if (!ref1080p1SppSha.equals(extractField(rep1c, "Frame SHA   :"))) {
            return "FAIL: Single-Core SHA mismatch";
        }

        configureCustom1080p1Spp(1, 0, 0, 0, 4, "0");
        String repPin0 = runBenchAndWait(false);
        if (!ref1080p1SppSha.equals(extractField(repPin0, "Frame SHA   :")) || !repPin0.contains("Ranked C[0]")) {
            return "FAIL: Pin Core 0 failed:\n" + repPin0;
        }

        if (physC >= 8 && !"quick".equals(mode)) {
            configureCustom1080p1Spp(1, 0, 0, 0, 4, "4-7");
            String repEff = runBenchAndWait(false);
            if (!ref1080p1SppSha.equals(extractField(repEff, "Frame SHA   :")) || !repEff.contains("4C / 4T")) {
                return "FAIL: Pin Cluster 4-7 failed:\n" + repEff;
            }
        }

        configureCustom1080p1Spp(1, 0, 0, 0, 4, "abc");
        String repBad = runBenchAndWait(false);
        if (!ref1080p1SppSha.equals(extractField(repBad, "Frame SHA   :"))) {
            return "FAIL: Garbage pin fallback SHA mismatch";
        }

        for (int i = 0; i < 3; i++) {
            runUiSync(new Runnable() {
                @Override public void run() {
                    activity.uiSetPresetIndex(PRESET_IDX_CLASSIC);
                    activity.uiSetCpuAllocIndex(0);
                    activity.uiTriggerBenchmark();
                }
            });
            sleepQuiet(250);
            runUiSync(new Runnable() {
                @Override public void run() { activity.uiTriggerCancel(); }
            });
            if (!waitUntilIdle(15000)) {
                return "FAIL: Cancel cycle #" + (i + 1) + " hung > 15s";
            }
        }

        runUiSync(new Runnable() {
            @Override public void run() {
                activity.uiSetPresetIndex(PRESET_IDX_CLASSIC);
                activity.uiSetCpuAllocIndex(0);
            }
        });
        String repFinal = runBenchAndWait(true);
        if (repFinal == null || !repFinal.contains("OFFICIAL [VERIFIED]")
                || !GOLDEN_CLASSIC_1080P.equals(extractField(repFinal, "Frame SHA   :"))) {
            return "FAIL: Post-cancel CLASSIC-1080P run failed:\n" + repFinal;
        }
        log.append("  Pinning + Garbage-Pin + 3x Cancel/Restart : PASS\n");
        return null;
    }

    private String gate10ExportsAndClipboard(File outDir) {
        String uiRep = runUiResult(new UiCallable<String>() {
            @Override public String call() { return activity.uiGetReportText(); }
        });
        if (uiRep == null || !uiRep.contains("OFFICIAL [VERIFIED]") || !uiRep.contains(GOLDEN_CLASSIC_1080P)) {
            return "FAIL: UI report box missing OFFICIAL [VERIFIED] or CLASSIC-1080P SHA";
        }

        Boolean clipOk = runUiResult(new UiCallable<Boolean>() {
            @Override public Boolean call() { return activity.uiTestCopyReportToClipboard(); }
        });
        if (clipOk == null || !clipOk) {
            return "FAIL: Copy Report clipboard verification failed";
        }

        Boolean uiJsonOk = runUiResult(new UiCallable<Boolean>() {
            @Override public Boolean call() { return activity.uiTestExportButton(true); }
        });
        Boolean uiBmpOk = runUiResult(new UiCallable<Boolean>() {
            @Override public Boolean call() { return activity.uiTestExportButton(false); }
        });
        if (uiJsonOk == null || !uiJsonOk || uiBmpOk == null || !uiBmpOk) {
            return "FAIL: UI Export JSON/BMP button handler failed (json=" + uiJsonOk + ", bmp=" + uiBmpOk + ")";
        }

        File jsonFile = new File(outDir, "zapt_selftest_export.json");
        File bmpFile = new File(outDir, "zapt_selftest_export.bmp");
        if (jsonFile.exists()) jsonFile.delete();
        if (bmpFile.exists()) bmpFile.delete();

        if (!NativeEngine.nativeExportJson(jsonFile.getAbsolutePath())) {
            return "FAIL: nativeExportJson returned false";
        }
        if (!NativeEngine.nativeExportBmp(bmpFile.getAbsolutePath())) {
            return "FAIL: nativeExportBmp returned false";
        }

        String json = readTextFile(jsonFile);
        if (json == null || json.length() < 200) return "FAIL: Exported JSON missing or truncated";
        if (!json.contains("\"official_status\": \"OFFICIAL [VERIFIED]\"")) return "FAIL: JSON official_status mismatch";
        if (!json.contains("\"valid_score\": true")) return "FAIL: JSON valid_score not true";
        if (!json.contains("\"spot_verify_mismatched\": 0")) return "FAIL: JSON spot_verify_mismatched != 0";
        if (!json.contains(GOLDEN_CLASSIC_1080P)) return "FAIL: JSON missing CLASSIC-1080P golden SHA";

        if (!bmpFile.exists() || bmpFile.length() != EXPECTED_1080P_BMP_BYTES) {
            return "FAIL: Exported 1080p BMP size=" + bmpFile.length() + " (expected " + EXPECTED_1080P_BMP_BYTES + ")";
        }
        byte[] hdr = readHeadBytes(bmpFile, 2);
        if (hdr == null || hdr.length < 2 || hdr[0] != 'B' || hdr[1] != 'M') {
            return "FAIL: Exported BMP missing BM magic header";
        }
        log.append("  Exports verified   : JSON (").append(jsonFile.length())
                .append(" B) + BMP (").append(bmpFile.length()).append(" B) + Clipboard OK\n");
        return null;
    }

    private interface GateBody { String execute(); }
    private interface UiCallable<T> { T call(); }

    private void runGate(final int num, final String title, GateBody body) {
        final String header = String.format(Locale.US, "[Gate %2d/10] %s", num, title);
        log.append(header).append("\n");
        runUiSync(new Runnable() {
            @Override public void run() {
                // Preserve live benchmark report in tvReport entering Gate 10 so UI report & Copy Report checks read it
                activity.uiSetAutotestDisplay("AUTOTEST " + header + "...", (num == 10) ? null : log.toString());
            }
        });
        long t0 = System.currentTimeMillis();
        String err = body.execute();
        double dt = (System.currentTimeMillis() - t0) / 1000.0;
        if (err == null) {
            passedGates++;
            log.append(String.format(Locale.US, "  -> PASS (%.2f s)\n\n", dt));
        } else {
            failedGates++;
            log.append(String.format(Locale.US, "  -> %s (%.2f s)\n\n", err, dt));
        }
    }

    private void configureCustom1080p1Spp(final int detailIdx, final int bucketIdx,
                                          final int durSec, final int rampMs,
                                          final int cpuAllocIdx, final String pinSpec) {
        runUiSync(new Runnable() {
            @Override public void run() {
                activity.uiSetPresetIndex(PRESET_IDX_CUSTOM);
                activity.uiSetCpuAllocIndex(cpuAllocIdx);
                activity.uiSetIsaByEnum(NativeEngine.ISA_AUTO);
                activity.uiSetBucketIndex(bucketIdx);
                activity.uiSetCustomFields(detailIdx, "1920", "1080", "1", "6",
                        null, null, String.valueOf(durSec), String.valueOf(rampMs), pinSpec);
            }
        });
    }

    private String runBenchAndWait(boolean requireNonBlackPreview) {
        NativeEngine.nativePollProgress(pollI, pollD);
        int seqBefore = pollI[NativeEngine.POLL_RESULT_SEQ];
        Boolean started = runUiResult(new UiCallable<Boolean>() {
            @Override public Boolean call() { return activity.uiTriggerBenchmark(); }
        });
        if (started == null || !started) return null;
        return pollUntilFinished(requireNonBlackPreview, seqBefore);
    }

    private String runVerifyIsaAndWait(boolean requireNonBlackPreview) {
        NativeEngine.nativePollProgress(pollI, pollD);
        int seqBefore = pollI[NativeEngine.POLL_RESULT_SEQ];
        Boolean started = runUiResult(new UiCallable<Boolean>() {
            @Override public Boolean call() { return activity.uiTriggerVerifyIsa(); }
        });
        if (started == null || !started) return null;
        return pollUntilFinished(requireNonBlackPreview, seqBefore);
    }

    private String pollUntilFinished(boolean requireNonBlackPreview, int seqBefore) {
        boolean sawNonBlack = false;
        long deadline = System.currentTimeMillis() + 300000L;
        int tick = 0;
        while (System.currentTimeMillis() < deadline) {
            NativeEngine.nativePollProgress(pollI, pollD);
            if ((tick % 3) == 0) {
                runUiSync(new Runnable() {
                    @Override public void run() { activity.uiForcePoll(); }
                });
                if (NativeEngine.nativeCopyPreviewArgb(previewBuf, 320, 180)) {
                    for (int px : previewBuf) {
                        if ((px & 0x00FFFFFF) != 0) {
                            sawNonBlack = true;
                            break;
                        }
                    }
                }
            }
            if (pollI[NativeEngine.POLL_RUNNING] == 0 && pollI[NativeEngine.POLL_RESULT_SEQ] != seqBefore) {
                runUiSync(new Runnable() {
                    @Override public void run() { activity.uiForcePoll(); }
                });
                if (NativeEngine.nativeCopyPreviewArgb(previewBuf, 320, 180)) {
                    for (int px : previewBuf) {
                        if ((px & 0x00FFFFFF) != 0) {
                            sawNonBlack = true;
                            break;
                        }
                    }
                }
                if (requireNonBlackPreview && !sawNonBlack) {
                    return "FAIL: Live ARGB preview remained completely black";
                }
                return NativeEngine.nativeGetResultText();
            }
            tick++;
            sleepQuiet(100);
        }
        return null;
    }

    private boolean waitUntilIdle(long timeoutMs) {
        long deadline = System.currentTimeMillis() + timeoutMs;
        while (System.currentTimeMillis() < deadline) {
            NativeEngine.nativePollProgress(pollI, pollD);
            if (pollI[NativeEngine.POLL_RUNNING] == 0) return true;
            sleepQuiet(50);
        }
        return false;
    }

    private void runUiSync(final Runnable r) {
        final CountDownLatch latch = new CountDownLatch(1);
        activity.runOnUiThread(new Runnable() {
            @Override public void run() {
                try { r.run(); } finally { latch.countDown(); }
            }
        });
        try { latch.await(15, TimeUnit.SECONDS); } catch (InterruptedException ignored) {}
    }

    private <T> T runUiResult(final UiCallable<T> c) {
        final AtomicReference<T> ref = new AtomicReference<>();
        runUiSync(new Runnable() {
            @Override public void run() { ref.set(c.call()); }
        });
        return ref.get();
    }

    private static String extractField(String report, String prefix) {
        if (report == null) return "";
        String[] lines = report.split("\n");
        for (String line : lines) {
            if (line.startsWith(prefix)) {
                return line.substring(prefix.length()).trim();
            }
        }
        return "";
    }

    private static void sleepQuiet(long ms) {
        try { Thread.sleep(ms); } catch (InterruptedException ignored) {}
    }

    private static void writeTextFile(File f, String content) {
        try (FileOutputStream fos = new FileOutputStream(f)) {
            fos.write(content.getBytes(StandardCharsets.UTF_8));
        } catch (Exception ignored) {}
    }

    private static String readTextFile(File f) {
        if (f == null || !f.exists()) return null;
        try (FileInputStream fis = new FileInputStream(f)) {
            byte[] data = new byte[(int) f.length()];
            int off = 0;
            while (off < data.length) {
                int n = fis.read(data, off, data.length - off);
                if (n < 0) break;
                off += n;
            }
            return new String(data, 0, off, StandardCharsets.UTF_8);
        } catch (Exception e) {
            return null;
        }
    }

    private static byte[] readHeadBytes(File f, int count) {
        try (FileInputStream fis = new FileInputStream(f)) {
            byte[] b = new byte[count];
            int n = fis.read(b);
            return (n == count) ? b : null;
        } catch (Exception e) {
            return null;
        }
    }
}
