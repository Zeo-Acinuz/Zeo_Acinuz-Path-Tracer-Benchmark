#if defined(_WIN32)
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <io.h>
#endif
#include "contracts/sha256.h"
#include "core/bench_config.h"
#include "core/bvh_builder.h"
#include "core/cpu_topology.h"
#include "core/io_export.h"
#include "core/scene_generator.h"
#include "core/thread_scheduler.h"
#include "guard/verify_guard.h"
#include "guard/verify_parity.h"
#if defined(_WIN32)
#include "ui/gui_win32.h"
#endif
#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <fstream>
#include <iostream>
#include <sstream>
#include <thread>
#include <vector>
#if !defined(_WIN32)
#include <unistd.h>
#if defined(__APPLE__)
#include <mach-o/dyld.h>
#endif
#endif

namespace {

std::string to_lower(const std::string& s) {
    std::string out = s;
    for (char& c : out) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return out;
}

bool parse_u32_strict(const char* text, uint32_t& out_val) {
    if (text == nullptr || *text == '\0') {
        return false;
    }
    uint64_t acc = 0u;
    for (const char* p = text; *p != '\0'; ++p) {
        const unsigned char ch = static_cast<unsigned char>(*p);
        if (!std::isdigit(ch)) {
            return false;
        }
        acc = acc * 10ull + static_cast<uint64_t>(ch - '0');
        if (acc > 0xFFFFFFFFull) {
            return false;
        }
    }
    out_val = static_cast<uint32_t>(acc);
    return true;
}

void print_usage(const zapt::CpuInfo& cpu) {
    std::printf("%s %s - Unified Modular Deterministic CPU Path Tracing Benchmark\n",
                zapt::kBenchName, zapt::kBenchVersion);
    std::printf("CPU  : %s\n", cpu.brand.c_str());
    std::printf("Topo : %s | NUMA: %u | Power-Throttle Opt-Out: %s\n",
                cpu.topology_summary.c_str(),
                cpu.numa_nodes,
                cpu.power_throttling_disabled ? "Active (High-Speed)" : "OS Default");
    std::printf("Guard: Env=%s | Timer=%s | Priority=%s\n",
                cpu.guard.env_summary.c_str(),
                cpu.guard.timer_source.c_str(),
                cpu.guard.priority_label.c_str());
#if defined(__aarch64__) || defined(_M_ARM64)
    std::printf("ISA  : NEON=%s | SVE=%s (VL=%u-bit) | Best=%s\n",
                cpu.has_neon ? "Yes" : "No",
                cpu.has_sve ? "Yes" : "No",
                cpu.sve_vl_bytes * 8u,
                zapt::isa_path_name(cpu.best_isa));
#else
    std::printf("ISA  : SSE4.2=%s | AVX2=%s | AVX-512=%s | Best=%s\n",
                cpu.has_sse42 ? "Yes" : "No",
                cpu.has_avx2 ? "Yes" : "No",
                cpu.has_avx512 ? "Yes" : "No",
                zapt::isa_path_name(cpu.best_isa));
#endif
    std::printf("EXE  : SHA-256 %s\n\n", cpu.guard.exe_sha256.c_str());
    std::printf("Usage:\n");
#if defined(_WIN32) && defined(_M_ARM64)
    std::printf("  ZeoAcinuzPathTracer_V20_ARM64.exe              Launch compact verified Win32 GUI\n");
    std::printf("  ZeoAcinuzPathTracer_V20_ARM64.exe --cli [opts] Run headless CLI benchmark\n\n");
#elif defined(_WIN32)
    std::printf("  ZeoAcinuzPathTracer_V20.exe                    Launch compact verified Win32 GUI\n");
    std::printf("  ZeoAcinuzPathTracer_V20.exe --cli [options]    Run headless CLI benchmark\n\n");
#elif defined(__ANDROID__)
    std::printf("  ./zapt_v20_arm64                               Launch interactive benchmark menu\n");
    std::printf("  ./zapt_v20_arm64 --cli [options]               Run headless CLI benchmark\n");
    std::printf("  ./zapt_v20_arm64 --cli --preset classic --verify-isa   Verify 0-byte ISA parity\n\n");
#elif defined(__APPLE__)
    std::printf("  ./zapt_v20_macos_arm64                         Launch interactive benchmark menu\n");
    std::printf("  ./zapt_v20_macos_arm64 --cli [options]         Run headless CLI benchmark\n");
    std::printf("  ./zapt_v20_macos_arm64 --cli --preset classic --verify-isa   Verify 0-byte ISA parity\n\n");
#elif defined(__x86_64__)
    std::printf("  ./zapt_v20_linux_x64                           Launch interactive benchmark menu\n");
    std::printf("  ./zapt_v20_linux_x64 --cli [options]           Run headless CLI benchmark\n");
    std::printf("  ./zapt_v20_linux_x64 --cli --preset classic --verify-isa   Verify 0-byte ISA parity\n\n");
#else
    std::printf("  ./zapt_v20_linux_arm64                         Launch interactive benchmark menu\n");
    std::printf("  ./zapt_v20_linux_arm64 --cli [options]         Run headless CLI benchmark\n");
    std::printf("  ./zapt_v20_linux_arm64 --cli --preset classic --verify-isa   Verify 0-byte ISA parity\n\n");
#endif
    std::printf("Official Locked Presets (Strict-LCD 128 KB L2 D2 Ladder + Classic 1080p):\n");
    std::printf("  --preset <xtreme4k|xtreme8k|xtreme16k|xtreme32k|classic|custom>\n");
    std::printf("      xtreme4k  [DEFAULT] 4K  (3840x2160)  @  512 spp | D2 (582 tris, 128KB L2) | 8 bounces (~34B rays)\n");
    std::printf("      xtreme8k            8K  (7680x4320)  @ 1024 spp | D2 (582 tris, 128KB L2) | 8 bounces (~272B rays)\n");
    std::printf("      xtreme16k           16K (15360x8640) @ 2048 spp | D2 (582 tris, 128KB L2) | 8 bounces (~2.17T rays)\n");
    std::printf("      xtreme32k           32K (30720x17280)@ 4096 spp | D2 (582 tris, 128KB L2) | 8 bounces (~17.4T rays)\n");
    std::printf("      classic             1080p (1920x1080)@   16 spp | D2 (582 tris, 128KB L2) | 6 bounces (Golden Full SHA)\n");
    std::printf("      custom              Unlock all diagnostic options (UNOFFICIAL)\n\n");
    std::printf("Topology, Affinity & Diagnostic Options:\n");
    std::printf("  --mode <all|single-core|single-thread|nosmt|custom>\n");
    std::printf("  --pin-cores <list>                  Pin exact 0-based ranked cores (e.g. 0,2,4-7) [Custom]\n");
    std::printf("  --pin-threads <list>                Pin exact 0-based ranked threads (e.g. 0,2,4,6) [Custom]\n");
    std::printf("  --res <1080p|2k|4k|8k|16k|32k>      [Switches to Custom]\n");
    std::printf("  --width <1920..30720>               [Switches to Custom]\n");
    std::printf("  --height <1080..17280>              [Switches to Custom]\n");
    std::printf("  --cores <1..N>                      [Switches to Custom]\n");
    std::printf("  --threads <1..2048>                 [Switches to Custom]\n");
    std::printf("  --isa <auto|avx512|avx2|sse42|neon|sve|scalar> [Non-auto switches to Custom]\n");
    std::printf("  --bucket <auto|8|16|32|64|128|256>  [Non-auto switches to Custom]\n");
    std::printf("  --spp <1..16384>                    [Switches to Custom]\n");
    std::printf("  --bounces <1..16>                   [Switches to Custom]\n");
    std::printf("  --detail <1|2|3|4>                  1=L1D(32KB) 2=L2(128KB) 3=L3(4MB) 4=DRAM [Custom]\n");
    std::printf("  --duration <0..86400>               Sustained thermal soak seconds (0=Single) [Custom]\n");
    std::printf("  --ramp-ms <0..2000>                 8/16/32-wave Soft-Start/Stop ms (Default=160, 0=Hard) [Custom]\n");
    std::printf("  --json <path>                       Export signed JSON verification file\n");
    std::printf("  --bmp <path>                        Save rendered 24-bit BMP\n");
    std::printf("  --verify-isa                        Run all supported ISAs and verify 0-byte SHA-256 parity\n");
    std::printf("  --self-test                         Run built-in 10-gate validation (full)\n");
    std::printf("  --self-test-quick                   Run built-in 10-gate validation (quick)\n");
    std::printf("  --menu                              Launch interactive benchmark menu\n");
    std::printf("  --gui                               Force launch GUI\n");
    std::printf("  --gui-selftest                      Run automated 10-gate Win32 GUI self-test (full)\n");
    std::printf("  --gui-selftest-quick                Run automated 10-gate Win32 GUI self-test (quick)\n");
    std::printf("  --help, -h                          Show this help message\n");
}

bool is_stdout_tty() {
#if defined(_WIN32)
    return _isatty(_fileno(stdout)) != 0;
#else
    return isatty(STDOUT_FILENO) != 0;
#endif
}

std::string format_u32_commas(uint32_t v) {
    std::string raw = std::to_string(v);
    std::string out;
    out.reserve(raw.size() + raw.size() / 3u);
    const size_t n = raw.size();
    for (size_t i = 0u; i < n; ++i) {
        if (i > 0u && ((n - i) % 3u == 0u)) out.push_back(',');
        out.push_back(raw[i]);
    }
    return out;
}

std::string short_sha(const std::string& sha) {
    if (sha.size() <= 24u) return sha;
    return sha.substr(0u, 16u) + "..." + sha.substr(sha.size() - 8u);
}

void print_result_cli(const zapt::CpuInfo& cpu, const zapt::BenchResult& r) {
    std::printf("========================================================================\n");
    std::printf("STATUS            : %s\n", r.status_badge.c_str());
    std::printf("PRESET            : %s (%s)\n", r.preset_code.c_str(), r.preset_name.c_str());
    if (r.valid_score) {
        std::printf("SCORE_PTS         : %u pts\n", r.score_pts);
    } else {
        std::printf("SCORE_PTS         : INVALID (REJECTED - %s)\n", r.verify.invalid_reason.c_str());
    }
    std::printf("RENDER_QPC_MS     : %.3f ms (%.3f s)%s\n",
                r.render_ms, r.render_ms / 1000.0,
                (r.passes_completed > 1u) ? " [avg/pass]" : "");
    std::printf("PRIMARY_MRAYS_S   : %.3f MRays/s (%.2fB max rays/frame)\n",
                r.primary_mrays_s,
                (static_cast<double>(r.width) * static_cast<double>(r.height) *
                 static_cast<double>(r.spp) * static_cast<double>(r.max_bounces)) / 1.0e9);
    if (r.duration_sec > 0u || r.passes_completed > 1u) {
        std::printf("SUSTAINED_LOOP    : %u passes in %.2f s (1st %u -> Last %u, Droop %.2f%%, SHA-Diff %u)\n",
                    r.passes_completed, r.total_elapsed_ms / 1000.0,
                    r.first_pass_pts, r.last_pass_pts, r.thermal_droop_pct, r.sha_mismatches);
    }
    std::printf("------------------------------------------------------------------------\n");
    std::printf("WORKLOAD          : %ux%u @ %u spp | Detail %u (%zu tris) | %u bounces\n",
                r.width, r.height, r.spp, r.scene_detail, r.triangles, r.max_bounces);
#if defined(__APPLE__)
    std::printf("TOPOLOGY          : %uC / %uT (%s, QoS-steered %u/%u, NUMA %u)\n",
                r.cores_used, r.threads_used, r.thread_mode_name.c_str(),
                r.pinned_ok, r.threads_used, r.numa_nodes_used);
#else
    std::printf("TOPOLOGY          : %uC / %uT (%s, pinned %u/%u, NUMA %u)\n",
                r.cores_used, r.threads_used, r.thread_mode_name.c_str(),
                r.pinned_ok, r.threads_used, r.numa_nodes_used);
#endif
    std::printf("AFFINITY_PIN      : %s (%s)\n",
                zapt::pin_mode_name(r.pin_mode),
                r.pin_summary.empty() ? "Auto" : r.pin_summary.c_str());
    std::printf("ENGINE            : %s | %ux%u spiral (%u/%u) | Ramp %ums\n",
                r.kernel_tag.c_str(), r.bucket_size, r.bucket_size, r.buckets_done, r.total_buckets, r.ramp_ms);
    if (r.working_set_mb < 1.0) {
        std::printf("WORKING_SET       : Total %.1f KB (Tree %.1f | Hot %.1f | Cold %.1f | Tex %.1f KB) | FB %.1f MB\n",
                    r.working_set_mb * 1024.0, r.accel_tree_mb * 1024.0,
                    r.accel_hot_mb * 1024.0, r.accel_cold_mb * 1024.0,
                    r.accel_tex_mb * 1024.0, r.framebuffer_mb);
    } else {
        std::printf("WORKING_SET       : Total %.2f MB (Tree %.2f | Hot %.2f | Cold %.2f | Tex %.2f MB) | FB %.1f MB\n",
                    r.working_set_mb, r.accel_tree_mb, r.accel_hot_mb,
                    r.accel_cold_mb, r.accel_tex_mb, r.framebuffer_mb);
    }
    std::printf("CACHE_ADVISORY    : %s\n", r.cache_advisory.c_str());
    std::printf("SCENE_BUILD       : %zu nodes (Gen %.1f ms, BVH %.1f ms)\n",
                r.bvh_nodes, r.scene_gen_ms, r.bvh_ms);
    std::printf("------------------------------------------------------------------------\n");
    std::printf("GUARD_ENV         : %s | Priority: %s | Debugger: %s\n",
                cpu.guard.env_summary.c_str(),
                cpu.guard.priority_label.c_str(),
                r.verify.debugger_clean ? "CLEAN" : "DETECTED!");
    std::printf("GUARD_TIMER       : %s | Tick64 %.1f ms | Skew %.3f%% (%s)\n",
                cpu.guard.timer_source.c_str(),
                r.verify.tick64_ms, r.verify.timer_skew_pct,
                r.verify.timer_skew_ok ? "OK" : "SKEW-FAIL!");
    std::printf("GUARD_TILES       : %s (%u/%u) | GeomHash: %s (0x%016llx)\n",
                r.verify.tiles_complete_ok ? "COMPLETE" : "DROPPED-TILE!",
                r.buckets_done, r.total_buckets,
                r.verify.geom_hash_ok ? "OK" : "MISMATCH!",
                static_cast<unsigned long long>(r.geometry_hash));
    std::printf("GUARD_SENTINEL    : %s (%.1f ms) | %s\n",
                r.verify.sentinel_ok ? "PASS" : "FAIL!",
                r.verify.sentinel_ms,
                r.verify.sentinel_sha256.c_str());
    std::printf("GUARD_SPOT_VERIFY : %s (%u/%u scalar 0-byte diff in %.1f ms)\n",
                r.verify.spot.passed ? "PASS" : "CORRUPT!",
                r.verify.spot.pixels_checked - r.verify.spot.pixels_mismatched,
                r.verify.spot.pixels_checked,
                r.verify.spot.verify_ms);
    if (r.verify.canonical_frame_checked) {
        std::printf("GUARD_CANONICAL   : %s (Golden Full-Frame SHA-256)\n",
                    r.verify.canonical_frame_ok ? "PASS" : "FAIL!");
    }
    std::printf("FRAME_SHA256      : %s\n", r.frame_sha256.c_str());
    std::printf("EXE_SHA256        : %s\n", r.exe_sha256.c_str());
    std::printf("RESULT_SHA256     : %s\n", r.result_sha256.c_str());

    // Compact zero-scroll Final Result Summary Box at the VERY BOTTOM (fits on 480p / 24-row screens)
    const std::string score_str = r.valid_score
        ? (format_u32_commas(r.score_pts) + " pts")
        : "INVALID";
    const bool all_verify_ok = r.verify.geom_hash_ok && r.verify.tiles_complete_ok &&
                               r.verify.sentinel_ok && r.verify.spot.passed &&
                               (!r.verify.canonical_frame_checked || r.verify.canonical_frame_ok);
    std::printf("========================================================================\n");
    std::printf("                       FINAL BENCHMARK RESULT\n");
    std::printf("------------------------------------------------------------------------\n");
    std::printf("  SCORE  : %-13s | SPEED : %7.2f MRays/s | TIME : %6.2f s\n",
                score_str.c_str(), r.primary_mrays_s, r.render_ms / 1000.0);
    std::printf("  PRESET : %-13s | STATUS: %s\n",
                r.preset_code.c_str(), r.status_badge.c_str());
    std::printf("  ENGINE : %-13s | CPU   : %uC/%uT (%s)\n",
                r.isa_name.c_str(), r.cores_used, r.threads_used, r.thread_mode_name.c_str());
    std::printf("  VERIFY : %s (Sentinel:%s | Spot:%u/%u | SHA:%s)\n",
                all_verify_ok ? "PASS" : "FAIL",
                r.verify.sentinel_ok ? "OK" : "FAIL",
                r.verify.spot.pixels_checked - r.verify.spot.pixels_mismatched,
                r.verify.spot.pixels_checked,
                short_sha(r.frame_sha256).c_str());
    if (r.duration_sec > 0u || r.passes_completed > 1u) {
        std::printf("  SOAK   : %u passes | %.1fs | Droop %.2f%% | SHA-Diff %u\n",
                    r.passes_completed, r.total_elapsed_ms / 1000.0,
                    r.thermal_droop_pct, r.sha_mismatches);
    }
    std::printf("========================================================================\n");
}

struct ProgressSpinnerGuard {
    std::atomic<bool> stop{false};
    std::thread monitor;
    bool active = false;

    void start(const char* label,
               std::atomic<uint32_t>* done_counter,
               uint32_t total_buckets,
               std::atomic<uint32_t>* pass_counter,
               uint32_t duration_sec) {
        finish();
        if (!is_stdout_tty() || done_counter == nullptr || total_buckets == 0u) return;
        active = true;
        stop.store(false, std::memory_order_relaxed);
        const std::string lbl = (label != nullptr) ? label : "Rendering";
        try {
          monitor = std::thread([this, lbl, done_counter, total_buckets, pass_counter, duration_sec]() {
            static const char kSpin[4] = {'|', '/', '-', '\\'};
            const auto t0 = std::chrono::steady_clock::now();
            uint32_t tick = 0u;
            while (!stop.load(std::memory_order_acquire)) {
                const uint32_t done = std::min(done_counter->load(std::memory_order_relaxed), total_buckets);
                const uint32_t pct = static_cast<uint32_t>((static_cast<uint64_t>(done) * 100ull) / total_buckets);
                const uint32_t filled = pct / 5u; // 20-char bar
                char bar[21]{};
                for (uint32_t i = 0u; i < 20u; ++i) {
                    bar[i] = (i < filled) ? '#' : '.';
                }
                const double elapsed_s =
                    std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
                const char sp = kSpin[tick & 3u];
                ++tick;
                if (duration_sec > 0u && pass_counter != nullptr) {
                    const uint32_t p = std::max(1u, pass_counter->load(std::memory_order_relaxed));
                    std::printf("\r  [%c] %s Pass %u [%s] %3u%% | %5.1fs / %us   ",
                                sp, lbl.c_str(), p, bar, pct, elapsed_s, duration_sec);
                } else {
                    std::printf("\r  [%c] %s [%s] %3u%% (%u/%u tiles) | %5.1fs   ",
                                sp, lbl.c_str(), bar, pct, done, total_buckets, elapsed_s);
                }
                std::fflush(stdout);
                for (int sl = 0; sl < 5 && !stop.load(std::memory_order_acquire); ++sl) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(50));
                }
            }
            // Clear the progress line cleanly when finished
            std::printf("\r                                                                        \r");
            std::fflush(stdout);
        });
        } catch (...) {
            active = false;
        }
    }

    void finish() {
        if (!active) return;
        stop.store(true, std::memory_order_release);
        if (monitor.joinable()) monitor.join();
        active = false;
    }

    ~ProgressSpinnerGuard() { finish(); }
};

int execute_bench_request(const zapt::CpuInfo& cpu,
                          zapt::BenchRequest req,
                          bool verify_isa,
                          const std::string& json_path,
                          const std::string& bmp_path) {
    zapt::sanitize_request(req, cpu);
    uint32_t cores_used = 1u;
    const std::vector<zapt::ThreadSlot> slots = zapt::resolve_thread_slots(cpu, req, cores_used);
    const uint32_t bucket_size = zapt::resolve_bucket_size(req, cpu, static_cast<uint32_t>(slots.size()));
    const uint64_t fb_mb = zapt::estimate_framebuffer_bytes(req.cfg.width, req.cfg.height) / (1024ull * 1024ull);
    const std::string pin_desc = zapt::format_pin_summary(req.pin_mode, req.pinned_indices);
    const uint32_t tiles_x = (req.cfg.width + bucket_size - 1u) / bucket_size;
    const uint32_t tiles_y = (req.cfg.height + bucket_size - 1u) / bucket_size;
    const uint32_t total_buckets = std::max(1u, tiles_x * tiles_y);

    std::printf("=== %s %s CLI ===\n", zapt::kBenchName, zapt::kBenchVersion);
    std::printf("System : %s (%.1f GB RAM)\n",
                cpu.brand.c_str(), static_cast<double>(cpu.ram_mb) / 1024.0);
    std::printf("Topo   : %s | NUMA: %u | Power-Throttle Opt-Out: %s\n",
                cpu.topology_summary.c_str(),
                cpu.numa_nodes,
                cpu.power_throttling_disabled ? "Active" : "OS Default");
    std::printf("Pin    : %s (%s)\n", zapt::pin_mode_name(req.pin_mode), pin_desc.c_str());
    std::printf("Guard  : %s | %s | Priority: %s\n",
                cpu.guard.env_summary.c_str(),
                cpu.guard.timer_source.c_str(),
                cpu.guard.priority_label.c_str());
    if (cpu.avail_ram_mb > 0u && fb_mb + 256ull > cpu.avail_ram_mb) {
        std::printf("[WARN] Framebuffer requires %llu MB, available RAM is %llu MB.\n",
                    static_cast<unsigned long long>(fb_mb),
                    static_cast<unsigned long long>(cpu.avail_ram_mb));
    }

    std::printf("Build  : Generating procedural scene & 3-axis SAH BVH (Detail %u)...\n", req.cfg.scene_detail);
    std::fflush(stdout);
    double gen_ms = 0.0;
    double bvh_ms = 0.0;
    zapt::Scene scene = zapt::generate_benchmark_geometry(req.cfg.scene_detail, gen_ms);
    zapt::build_scene_bvh(scene, bvh_ms);

    if (verify_isa) {
        std::printf("Verify : %ux%u @ %u spp | %u bounces | %uC / %uT (%s) | %ux%u spiral | Detail %u (Gen %.1f + BVH %.1f ms)\n\n",
                    req.cfg.width, req.cfg.height, req.cfg.spp, req.cfg.max_bounces,
                    cores_used, static_cast<uint32_t>(slots.size()), pin_desc.c_str(),
                    bucket_size, bucket_size, req.cfg.scene_detail, gen_ms, bvh_ms);
        std::fflush(stdout);

        std::atomic<uint32_t> done_buckets{0u};
        ProgressSpinnerGuard spinner;
        const bool tty = is_stdout_tty();

        const zapt::IsaParityReport rep = zapt::run_4isa_parity_suite(
            cpu, req, scene, gen_ms, bvh_ms, slots, cores_used, bucket_size,
            &done_buckets,
            [&](uint32_t idx, uint32_t total, zapt::IsaPath isa) {
                char lbl[48]{};
                std::snprintf(lbl, sizeof(lbl), "[%u/%u] %s", idx, total, zapt::isa_path_name(isa));
                if (tty) {
                    spinner.start(lbl, &done_buckets, total_buckets, nullptr, 0u);
                } else {
                    std::printf("  Running %s...\n", lbl);
                    std::fflush(stdout);
                }
            },
            [&](uint32_t, uint32_t, const zapt::IsaParityEntry& e) {
                spinner.finish();
                const zapt::BenchResult& res = e.result;
                std::printf("%-7s | %8.2f ms | %5.2fx | %6u pts | %6.2f MRays/s | Sent:%s | Spot:%u/%u | %s\n",
                            res.isa_name.c_str(), res.render_ms, e.speedup_vs_scalar, res.score_pts,
                            res.primary_mrays_s,
                            res.verify.sentinel_ok ? "OK" : "FAIL",
                            res.verify.spot.pixels_checked - res.verify.spot.pixels_mismatched,
                            res.verify.spot.pixels_checked,
                            e.sha_matches_scalar ? "SHA-MATCH" : "SHA-DIFF");
                std::fflush(stdout);
            });

        std::printf("\nGeom Hash    : 0x%016llx\n", static_cast<unsigned long long>(rep.geometry_hash));
        std::printf("Frame SHA-256: %s\n", rep.reference_sha256.c_str());
        std::printf("========================================================================\n");
        std::printf("  CROSS-ISA PARITY : %s (%zu ISAs tested, 0-byte diff)\n",
                    rep.all_passed ? "PASS" : "FAIL", rep.entries.size());
        if (!rep.entries.empty()) {
            size_t best_idx = 0u;
            for (size_t i = 1u; i < rep.entries.size(); ++i) {
                const double cur_ms = rep.entries[i].result.render_ms;
                const double best_ms = rep.entries[best_idx].result.render_ms;
                if (cur_ms > 0.0 && (best_ms <= 0.0 || cur_ms < best_ms)) {
                    best_idx = i;
                }
            }
            const zapt::BenchResult& best_r = rep.entries[best_idx].result;
            std::printf("  FASTEST ISA      : %s | %s pts | %.2f MRays/s | %.2f s\n",
                        best_r.isa_name.c_str(),
                        format_u32_commas(best_r.score_pts).c_str(),
                        best_r.primary_mrays_s,
                        best_r.render_ms / 1000.0);
        }
        std::printf("========================================================================\n");
        return rep.all_passed ? 0 : 1;
    }

    const zapt::IsaPath used_isa = zapt::resolve_isa(req, cpu);

    // Pre-run Golden Sentinel verification (strictly outside QPC render timer)
    std::printf("[1/3] Running Golden Sentinel pre-check (%s)...\n", zapt::isa_path_name(used_isa));
    std::fflush(stdout);
    std::string sentinel_sha;
    double sentinel_ms = 0.0;
    const bool sentinel_ok = zapt::run_golden_sentinel(used_isa, sentinel_sha, sentinel_ms);

    std::vector<uint8_t> rgb;
    std::printf("[2/3] Running %s | %ux%u @ %u spp | D%u | %u bounces | %uC/%uT [%s] | %ux%u bkt | %s | Ramp %ums\n",
                zapt::official_preset_code(req.official_preset),
                req.cfg.width, req.cfg.height, req.cfg.spp,
                req.cfg.scene_detail, req.cfg.max_bounces,
                cores_used, static_cast<uint32_t>(slots.size()),
                pin_desc.c_str(),
                bucket_size, bucket_size,
                zapt::isa_path_name(used_isa),
                req.ramp_ms);
    std::fflush(stdout);

    std::atomic<uint32_t> done_buckets{0u};
    std::atomic<uint32_t> live_pass{1u};
    ProgressSpinnerGuard spinner;
    spinner.start("Rendering", &done_buckets, total_buckets, &live_pass, req.duration_sec);

    uint32_t first_pts = 0u;
    uint32_t last_pts = 0u;
    const zapt::SoakRenderResult soak = zapt::render_soak_mt(
        scene, req.cfg, used_isa, slots, rgb,
        req.duration_sec, req.ramp_ms,
        &done_buckets, nullptr, nullptr, bucket_size, &live_pass, nullptr,
        [&](uint32_t pass_idx, const zapt::BucketRenderStats& pst, double wall_ms, uint32_t sha_diff) {
            const double pass_mrays = (pst.render_ms > 0.0)
                ? (static_cast<double>(pst.primary_rays) / (pst.render_ms / 1000.0)) / 1.0e6
                : 0.0;
            const uint32_t pass_pts = zapt::compute_score_pts(pass_mrays, req.cfg.scene_detail, req.cfg.max_bounces);
            if (pass_idx == 1u) first_pts = pass_pts;
            last_pts = pass_pts;
            if (is_stdout_tty()) {
                std::printf("\r                                                                        \r");
            }
            std::printf("  Pass %2u | %8.2f ms | %6u pts | %6.2f MRays/s | Elapsed %5.1fs | %s\n",
                        pass_idx, pst.render_ms, pass_pts, pass_mrays, wall_ms / 1000.0,
                        (sha_diff == 0u) ? "SHA-OK" : "SHA-DIFF!");
            std::fflush(stdout);
        });
    spinner.finish();

    if (first_pts == 0u && soak.first_pass_ms > 0.0) {
        const double mr1 = (static_cast<double>(soak.agg_stats.primary_rays) / (soak.first_pass_ms / 1000.0)) / 1.0e6;
        first_pts = zapt::compute_score_pts(mr1, req.cfg.scene_detail, req.cfg.max_bounces);
    }
    if (last_pts == 0u && soak.last_pass_ms > 0.0) {
        const double mrn = (static_cast<double>(soak.agg_stats.primary_rays) / (soak.last_pass_ms / 1000.0)) / 1.0e6;
        last_pts = zapt::compute_score_pts(mrn, req.cfg.scene_detail, req.cfg.max_bounces);
    }

    // Post-run 64-pixel independent Scalar Spot-Verify + live debugger check (outside QPC timer)
    std::printf("[3/3] Verifying 64-pixel Scalar Spot-Check & SHA-256 digest...\n");
    std::fflush(stdout);
    const zapt::SpotVerifyStats spot = zapt::spot_verify_framebuffer(scene, req.cfg, rgb, 8u);
    const bool dbg_post = zapt::check_debugger_live();

    const zapt::BenchResult res = zapt::finalize_bench_result(
        cpu, req, used_isa, cores_used, bucket_size, scene, gen_ms, bvh_ms, soak.agg_stats, rgb, soak.cancelled,
        sentinel_ok, sentinel_sha, sentinel_ms, spot, dbg_post,
        soak.passes_completed, soak.total_wall_ms, first_pts, last_pts, soak.sha_mismatches);
    print_result_cli(cpu, res);

    bool ok = res.valid_score;
    if (!json_path.empty()) {
        const bool j_ok = zapt::write_result_json(json_path, cpu, res);
        std::printf("JSON Export       : %s (%s)\n", j_ok ? "OK" : "FAILED", json_path.c_str());
        if (!j_ok) ok = false;
    }
    if (!bmp_path.empty()) {
        const bool b_ok = zapt::write_bmp24(bmp_path, res.width, res.height, rgb);
        std::printf("BMP Output        : %s (%s)\n", b_ok ? "OK" : "FAILED", bmp_path.c_str());
        if (!b_ok) ok = false;
    }
    return ok ? 0 : 1;
}

std::string trim_line(const std::string& s) {
    size_t a = 0u;
    while (a < s.size() && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    size_t b = s.size();
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1u]))) --b;
    return s.substr(a, b - a);
}

bool prompt_line(const char* prompt, std::string& out) {
    std::printf("%s", prompt);
    std::fflush(stdout);
    if (!std::getline(std::cin, out)) {
        return false;
    }
    out = trim_line(out);
    return true;
}

void pause_for_enter() {
#if defined(_WIN32)
    if (_isatty(_fileno(stdin)) == 0) return;
#else
    if (!isatty(STDIN_FILENO)) return;
#endif
    std::printf("\nPress Enter to return to menu...");
    std::fflush(stdout);
    std::string dummy;
    (void)std::getline(std::cin, dummy);
}

const char* cli_binary_label() {
#if defined(_WIN32) && defined(_M_ARM64)
    return "ZeoAcinuzPathTracer_V20_ARM64.exe";
#elif defined(_WIN32)
    return "ZeoAcinuzPathTracer_V20.exe";
#elif defined(__ANDROID__)
    return "./zapt_v20_arm64";
#elif defined(__APPLE__)
    return "./zapt_v20_macos_arm64";
#elif defined(__x86_64__)
    return "./zapt_v20_linux_x64";
#else
    return "./zapt_v20_linux_arm64";
#endif
}

std::string build_equivalent_cli_cmd(const zapt::BenchRequest& req,
                                     const zapt::CpuInfo& cpu,
                                     const std::string& json_path,
                                     const std::string& bmp_path) {
    std::string cmd = std::string(cli_binary_label()) + " --cli";
    switch (req.official_preset) {
        case zapt::OfficialPreset::Xtreme4K:     cmd += " --preset xtreme4k"; break;
        case zapt::OfficialPreset::Xtreme8K:     cmd += " --preset xtreme8k"; break;
        case zapt::OfficialPreset::Xtreme16K:    cmd += " --preset xtreme16k"; break;
        case zapt::OfficialPreset::Xtreme32K:    cmd += " --preset xtreme32k"; break;
        case zapt::OfficialPreset::Classic1080p: cmd += " --preset classic"; break;
        case zapt::OfficialPreset::Custom:
        default:
            cmd += " --width " + std::to_string(req.cfg.width)
                +  " --height " + std::to_string(req.cfg.height)
                +  " --spp " + std::to_string(req.cfg.spp)
                +  " --bounces " + std::to_string(req.cfg.max_bounces)
                +  " --detail " + std::to_string(req.cfg.scene_detail);
            break;
    }
    if (req.pin_mode == zapt::PinMode::Cores && !req.pinned_indices.empty()) {
        cmd += " --pin-cores " + zapt::format_index_list(req.pinned_indices);
    } else if (req.pin_mode == zapt::PinMode::Threads && !req.pinned_indices.empty()) {
        cmd += " --pin-threads " + zapt::format_index_list(req.pinned_indices);
    } else {
        switch (req.thread_mode) {
            case zapt::ThreadMode::AllCore: break;
            case zapt::ThreadMode::SingleCore:   cmd += " --mode single-core"; break;
            case zapt::ThreadMode::SingleThread: cmd += " --mode single-thread"; break;
            case zapt::ThreadMode::Custom:
                if (req.requested_cores == cpu.physical_cores && req.requested_threads == cpu.physical_cores &&
                    cpu.logical_threads > cpu.physical_cores) {
                    cmd += " --mode nosmt";
                } else {
                    cmd += " --cores " + std::to_string(req.requested_cores)
                        +  " --threads " + std::to_string(req.requested_threads);
                }
                break;
        }
    }
    if (!req.auto_isa) {
        switch (req.isa) {
            case zapt::IsaPath::AVX512: cmd += " --isa avx512"; break;
            case zapt::IsaPath::AVX2:   cmd += " --isa avx2"; break;
            case zapt::IsaPath::SSE42:  cmd += " --isa sse42"; break;
            case zapt::IsaPath::SVE:    cmd += " --isa sve"; break;
            case zapt::IsaPath::NEON:   cmd += " --isa neon"; break;
            case zapt::IsaPath::Scalar: cmd += " --isa scalar"; break;
        }
    }
    if (req.bucket_size != 0u) cmd += " --bucket " + std::to_string(req.bucket_size);
    if (req.duration_sec > 0u) cmd += " --duration " + std::to_string(req.duration_sec);
    if (req.ramp_ms != zapt::kDefaultRampMs) cmd += " --ramp-ms " + std::to_string(req.ramp_ms);
    if (!json_path.empty()) cmd += " --json \"" + json_path + "\"";
    if (!bmp_path.empty())  cmd += " --bmp \"" + bmp_path + "\"";
    return cmd;
}

void menu_topology(const zapt::CpuInfo& cpu, zapt::BenchRequest& req) {
    for (;;) {
        zapt::sanitize_request(req, cpu);
        uint32_t c_used = 1u;
        const std::vector<zapt::ThreadSlot> sl = zapt::resolve_thread_slots(cpu, req, c_used);
        const std::string pdesc = zapt::format_pin_summary(req.pin_mode, req.pinned_indices);

        std::printf("\n--- Topology & Threading (Current: %s | %uC/%uT | Pin: %s) ---\n",
                    zapt::thread_mode_name(req.thread_mode),
                    c_used, static_cast<uint32_t>(sl.size()), pdesc.c_str());
        std::printf("  1) All-Core            (%uC / %uT) [Official]\n", cpu.physical_cores, cpu.logical_threads);
        std::printf("  2) Single-Core         (1C / %uT SMT) [Official]\n", std::max(1u, cpu.single_core_threads));
        std::printf("  3) Single-Thread       (1C / 1T) [Official]\n");
        std::printf("  4) All-Core No-SMT     (%uC / %uT) [Custom]\n", cpu.physical_cores, cpu.physical_cores);
        std::printf("  5) Custom Cores/Threads\n");
        std::printf("  6) Pin Exact Cores     (0..%u, e.g. 0,2,4-7) [Custom]\n",
                    cpu.physical_cores > 0u ? cpu.physical_cores - 1u : 0u);
        std::printf("  7) Pin Exact Threads   (0..%u, e.g. 0,1,4-7) [Custom]\n",
                    cpu.logical_threads > 0u ? cpu.logical_threads - 1u : 0u);
        std::printf("  0) Back to Main Menu\n");

        std::string sel;
        if (!prompt_line("Topology [0-7]: ", sel) || sel == "0") return;
        if (sel.empty()) continue;

        if (sel == "1") {
            req.pin_mode = zapt::PinMode::Auto;
            req.pinned_indices.clear();
            req.thread_mode = zapt::ThreadMode::AllCore;
            std::printf("  [Updated: All-Core]\n");
        } else if (sel == "2") {
            req.pin_mode = zapt::PinMode::Auto;
            req.pinned_indices.clear();
            req.thread_mode = zapt::ThreadMode::SingleCore;
            std::printf("  [Updated: Single-Core]\n");
        } else if (sel == "3") {
            req.pin_mode = zapt::PinMode::Auto;
            req.pinned_indices.clear();
            req.thread_mode = zapt::ThreadMode::SingleThread;
            std::printf("  [Updated: Single-Thread]\n");
        } else if (sel == "4") {
            req.pin_mode = zapt::PinMode::Auto;
            req.pinned_indices.clear();
            req.thread_mode = zapt::ThreadMode::Custom;
            req.requested_cores = cpu.physical_cores;
            req.requested_threads = cpu.physical_cores;
            req.official_preset = zapt::OfficialPreset::Custom;
            std::printf("  [Updated: All-Core No-SMT]\n");
        } else if (sel == "5") {
            std::string sc, st;
            uint32_t c_val = 0u, t_val = 0u;
            if (!prompt_line("  Physical cores (1..N): ", sc) || !parse_u32_strict(sc.c_str(), c_val) || c_val == 0u) {
                std::printf("  [Invalid core count]\n");
                continue;
            }
            if (!prompt_line("  Worker threads (1..2048, or 0 for auto): ", st) || !parse_u32_strict(st.c_str(), t_val)) {
                std::printf("  [Invalid thread count]\n");
                continue;
            }
            req.pin_mode = zapt::PinMode::Auto;
            req.pinned_indices.clear();
            req.thread_mode = zapt::ThreadMode::Custom;
            req.requested_cores = c_val;
            req.requested_threads = t_val;
            req.official_preset = zapt::OfficialPreset::Custom;
            std::printf("  [Updated: %uC / %uT]\n", c_val, t_val);
        } else if (sel == "6") {
            std::string spec;
            if (!prompt_line("  Core indices (e.g. 0,2,4-7): ", spec)) return;
            std::vector<uint32_t> parsed;
            if (!zapt::parse_index_list(spec, parsed)) {
                std::printf("  [Invalid index list]\n");
                continue;
            }
            req.pin_mode = zapt::PinMode::Cores;
            req.pinned_indices = std::move(parsed);
            req.thread_mode = zapt::ThreadMode::Custom;
            req.official_preset = zapt::OfficialPreset::Custom;
            std::printf("  [Updated: Pin Cores %s]\n", spec.c_str());
        } else if (sel == "7") {
            std::string spec;
            if (!prompt_line("  Thread indices (e.g. 0,2,4,6): ", spec)) return;
            std::vector<uint32_t> parsed;
            if (!zapt::parse_index_list(spec, parsed)) {
                std::printf("  [Invalid index list]\n");
                continue;
            }
            req.pin_mode = zapt::PinMode::Threads;
            req.pinned_indices = std::move(parsed);
            req.thread_mode = zapt::ThreadMode::Custom;
            req.official_preset = zapt::OfficialPreset::Custom;
            std::printf("  [Updated: Pin Threads %s]\n", spec.c_str());
        } else {
            std::printf("  [Unknown option '%s' - enter 0-7]\n", sel.c_str());
        }
    }
}

void menu_isa_bucket(const zapt::CpuInfo& cpu, zapt::BenchRequest& req) {
    struct IsaOpt { const char* label; bool auto_flag; zapt::IsaPath path; };
    std::vector<IsaOpt> opts;
    opts.push_back({"Auto (Best Supported)", true, cpu.best_isa});
    if (cpu.has_avx512) opts.push_back({"AVX-512 [Custom]", false, zapt::IsaPath::AVX512});
    if (cpu.has_avx2)   opts.push_back({"AVX2 [Custom]", false, zapt::IsaPath::AVX2});
    if (cpu.has_sse42)  opts.push_back({"SSE4.2 [Custom]", false, zapt::IsaPath::SSE42});
    if (cpu.has_sve)    opts.push_back({"SVE [Custom]", false, zapt::IsaPath::SVE});
    if (cpu.has_neon)   opts.push_back({"NEON [Custom]", false, zapt::IsaPath::NEON});
    opts.push_back({"Scalar [Custom]", false, zapt::IsaPath::Scalar});

    for (;;) {
        zapt::sanitize_request(req, cpu);
        const zapt::IsaPath cur_isa = zapt::resolve_isa(req, cpu);
        std::printf("\n--- ISA Path & Bucket Size (Current: %s%s | Bucket: %s) ---\n",
                    zapt::isa_path_name(cur_isa), req.auto_isa ? " (Auto)" : "",
                    req.bucket_size == 0u ? "Auto" : (std::to_string(req.bucket_size) + "x" + std::to_string(req.bucket_size)).c_str());
        for (size_t i = 0u; i < opts.size(); ++i) {
            std::printf("  %zu) ISA: %s\n", i + 1u, opts[i].label);
        }
        std::printf("  b) Change Bucket Size (auto, 8, 16, 32, 64, 128, 256)\n");
        std::printf("  0) Back to Main Menu\n");

        std::string sel;
        if (!prompt_line("ISA/Bucket [0..b]: ", sel) || sel == "0") return;
        if (sel.empty()) continue;
        const std::string low = to_lower(sel);
        if (low == "b") {
            std::string bs;
            if (!prompt_line("  Bucket size (auto, 8, 16, 32, 64, 128, 256): ", bs)) return;
            const std::string bl = to_lower(bs);
            if (bl == "auto" || bl == "0") {
                req.bucket_size = 0u;
                std::printf("  [Updated: Bucket = Auto]\n");
            } else {
                uint32_t bval = 0u;
                if (!parse_u32_strict(bs.c_str(), bval) || !zapt::is_valid_bucket_size(bval)) {
                    std::printf("  [Invalid bucket size - use auto, 8, 16, 32, 64, 128, or 256]\n");
                    continue;
                }
                req.bucket_size = bval;
                req.official_preset = zapt::OfficialPreset::Custom;
                std::printf("  [Updated: Bucket = %ux%u]\n", bval, bval);
            }
        } else {
            uint32_t idx = 0u;
            if (parse_u32_strict(sel.c_str(), idx) && idx >= 1u && idx <= opts.size()) {
                const IsaOpt& o = opts[idx - 1u];
                req.auto_isa = o.auto_flag;
                req.isa = o.path;
                if (!o.auto_flag) {
                    req.official_preset = zapt::OfficialPreset::Custom;
                }
                std::printf("  [Updated: ISA = %s]\n", o.label);
            } else {
                std::printf("  [Unknown option '%s']\n", sel.c_str());
            }
        }
    }
}

void menu_workload_soak(const zapt::CpuInfo& cpu, zapt::BenchRequest& req) {
    for (;;) {
        zapt::sanitize_request(req, cpu);
        std::printf("\n--- Custom Workload, Detail & Thermal Soak ---\n");
        std::printf("  1) Resolution    (current: %ux%u)\n", req.cfg.width, req.cfg.height);
        std::printf("  2) Samples/Pixel (current: %u spp)\n", req.cfg.spp);
        std::printf("  3) Max Bounces   (current: %u)\n", req.cfg.max_bounces);
        std::printf("  4) Scene Detail  (current: D%u | 1=L1D, 2=L2, 3=L3, 4=DRAM)\n", req.cfg.scene_detail);
        std::printf("  5) Thermal Soak  (current: %u sec | 0=Single Pass)\n", req.duration_sec);
        std::printf("  6) Soft-Start    (current: %u ms | Default=160, 0=Hard)\n", req.ramp_ms);
        std::printf("  0) Back to Main Menu\n");

        std::string sel;
        if (!prompt_line("Workload [0-6]: ", sel) || sel == "0") return;
        if (sel.empty()) continue;

        std::string val;
        if (sel == "1") {
            if (!prompt_line("  Preset (1080p, 2k, 4k, 8k, 16k, 32k) or WxH (e.g. 2048x1152): ", val)) return;
            const std::string rl = to_lower(val);
            if (rl == "1080p")      { req.res_preset = zapt::ResPreset::Res1080p; }
            else if (rl == "2k")    { req.res_preset = zapt::ResPreset::Res2K; }
            else if (rl == "4k")    { req.res_preset = zapt::ResPreset::Res4K; }
            else if (rl == "8k")    { req.res_preset = zapt::ResPreset::Res8K; }
            else if (rl == "16k")   { req.res_preset = zapt::ResPreset::Res16K; }
            else if (rl == "32k")   { req.res_preset = zapt::ResPreset::Res32K; }
            else {
                const size_t xp = rl.find('x');
                uint32_t w = 0u, h = 0u;
                if (xp == std::string::npos ||
                    !parse_u32_strict(rl.substr(0u, xp).c_str(), w) ||
                    !parse_u32_strict(rl.substr(xp + 1u).c_str(), h) ||
                    w < zapt::kMinRenderWidth || w > zapt::kMaxRenderWidth ||
                    h < zapt::kMinRenderHeight || h > zapt::kMaxRenderHeight) {
                    std::printf("  [Invalid resolution]\n");
                    continue;
                }
                req.res_preset = zapt::ResPreset::Custom;
                req.cfg.width = w;
                req.cfg.height = h;
            }
            req.official_preset = zapt::OfficialPreset::Custom;
            std::printf("  [Updated: Resolution = %s]\n", val.c_str());
        } else if (sel == "2") {
            uint32_t spp = 0u;
            if (!prompt_line("  SPP (1..16384): ", val) || !parse_u32_strict(val.c_str(), spp) || spp == 0u || spp > zapt::kMaxBenchSpp) {
                std::printf("  [Invalid SPP]\n");
                continue;
            }
            req.cfg.spp = spp;
            req.official_preset = zapt::OfficialPreset::Custom;
            std::printf("  [Updated: SPP = %u]\n", spp);
        } else if (sel == "3") {
            uint32_t bnc = 0u;
            if (!prompt_line("  Max bounces (1..16): ", val) || !parse_u32_strict(val.c_str(), bnc) || bnc == 0u || bnc > 16u) {
                std::printf("  [Invalid bounce count]\n");
                continue;
            }
            req.cfg.max_bounces = bnc;
            req.official_preset = zapt::OfficialPreset::Custom;
            std::printf("  [Updated: Bounces = %u]\n", bnc);
        } else if (sel == "4") {
            uint32_t d = 0u;
            if (!prompt_line("  Scene detail (1..4): ", val) || !parse_u32_strict(val.c_str(), d) || d < 1u || d > 4u) {
                std::printf("  [Invalid detail level]\n");
                continue;
            }
            req.cfg.scene_detail = d;
            req.official_preset = zapt::OfficialPreset::Custom;
            std::printf("  [Updated: Detail = D%u]\n", d);
        } else if (sel == "5") {
            uint32_t sec = 0u;
            if (!prompt_line("  Soak duration seconds (0..86400, 0=Single Pass): ", val) ||
                !parse_u32_strict(val.c_str(), sec) || sec > zapt::kMaxDurationSec) {
                std::printf("  [Invalid soak duration]\n");
                continue;
            }
            req.duration_sec = sec;
            req.official_preset = zapt::OfficialPreset::Custom;
            std::printf("  [Updated: Soak = %us]\n", sec);
        } else if (sel == "6") {
            uint32_t rms = 0u;
            if (!prompt_line("  Soft-start ramp ms (0..2000, default 160): ", val) ||
                !parse_u32_strict(val.c_str(), rms) || rms > zapt::kMaxRampMs) {
                std::printf("  [Invalid ramp ms]\n");
                continue;
            }
            req.ramp_ms = rms;
            req.official_preset = zapt::OfficialPreset::Custom;
            std::printf("  [Updated: Ramp = %ums]\n", rms);
        } else {
            std::printf("  [Unknown option '%s' - enter 0-6]\n", sel.c_str());
        }
    }
}

void menu_outputs(std::string& json_path, std::string& bmp_path) {
    for (;;) {
        std::printf("\n--- Output Files (leave blank to disable) ---\n");
        std::printf("  1) JSON Verification File : %s\n", json_path.empty() ? "(disabled)" : json_path.c_str());
        std::printf("  2) 24-bit BMP Image File  : %s\n", bmp_path.empty() ? "(disabled)" : bmp_path.c_str());
        std::printf("  0) Back to Main Menu\n");

        std::string sel;
        if (!prompt_line("Outputs [0-2]: ", sel) || sel == "0") return;
        if (sel.empty()) continue;
        if (sel == "1") {
            std::string p;
            if (!prompt_line("  JSON path (empty to disable, e.g. result.json): ", p)) return;
            json_path = p;
            std::printf("  [Updated: JSON = %s]\n", json_path.empty() ? "(disabled)" : json_path.c_str());
        } else if (sel == "2") {
            std::string p;
            if (!prompt_line("  BMP path (empty to disable, e.g. render.bmp): ", p)) return;
            bmp_path = p;
            std::printf("  [Updated: BMP = %s]\n", bmp_path.empty() ? "(disabled)" : bmp_path.c_str());
        } else {
            std::printf("  [Unknown option '%s' - enter 0-2]\n", sel.c_str());
        }
    }
}

std::string executable_dir() {
    std::string full_path;
#if defined(_WIN32)
    std::string wbuf(MAX_PATH, '\0');
    while (true) {
        const DWORD cap = static_cast<DWORD>(wbuf.size());
        const DWORD len = GetModuleFileNameA(nullptr, wbuf.data(), cap);
        if (len == 0u) break;
        if (len < cap) {
            full_path.assign(wbuf.data(), static_cast<size_t>(len));
            break;
        }
        if (wbuf.size() >= 32768u) break;
        wbuf.resize(wbuf.size() * 2u, '\0');
    }
#elif defined(__linux__) || defined(__ANDROID__)
    char buf[4096]{};
    const ssize_t n = readlink("/proc/self/exe", buf, sizeof(buf) - 1u);
    if (n > 0) {
        buf[n] = '\0';
        full_path = buf;
    }
#elif defined(__APPLE__)
    uint32_t sz = 0u;
    _NSGetExecutablePath(nullptr, &sz);
    if (sz > 0u && sz < 4096u) {
        std::string tmp(sz, '\0');
        if (_NSGetExecutablePath(tmp.data(), &sz) == 0) {
            full_path = tmp.c_str();
        }
    }
#endif
    if (full_path.empty()) return ".";
    const size_t pos = full_path.find_last_of("/\\");
    if (pos == std::string::npos) return ".";
    return (pos == 0u) ? "/" : full_path.substr(0u, pos);
}

std::string join_path(const std::string& dir, const char* name) {
    if (dir.empty() || dir == ".") return std::string(name);
#if defined(_WIN32)
    const char sep = '\\';
#else
    const char sep = '/';
#endif
    if (dir.back() == '/' || dir.back() == '\\') return dir + name;
    return dir + sep + name;
}

int run_builtin_validation(const zapt::CpuInfo& cpu, bool quick_mode) {
    const bool tty = is_stdout_tty();
    const std::string out_dir = executable_dir();
    const zapt::IsaPath best_isa = cpu.best_isa;

    std::printf("\n========================================================================\n");
    std::printf(" Zeo_Acinuz Path Tracer Benchmark %s - Built-In 10-Gate Validator (%s)\n",
                zapt::kBenchVersion, quick_mode ? "QUICK" : "FULL");
    std::printf(" CPU : %s (%.1f GB RAM)\n", cpu.brand.c_str(), static_cast<double>(cpu.ram_mb) / 1024.0);
    std::printf("========================================================================\n");
    std::fflush(stdout);

    bool g_ok[10]{};
    std::string fail_msg;

    auto run_quick_sha = [&](const zapt::BenchRequest& raw_req,
                             std::string& out_sha,
                             uint32_t* out_pinned_ok = nullptr) -> bool {
        zapt::BenchRequest r = raw_req;
        zapt::sanitize_request(r, cpu);
        uint32_t c_used = 1u;
        const std::vector<zapt::ThreadSlot> sl = zapt::resolve_thread_slots(cpu, r, c_used);
        const uint32_t bkt = zapt::resolve_bucket_size(r, cpu, static_cast<uint32_t>(sl.size()));
        const zapt::IsaPath isa = zapt::resolve_isa(r, cpu);
        double gm = 0.0, bm = 0.0;
        zapt::Scene sc = zapt::generate_benchmark_geometry(r.cfg.scene_detail, gm);
        zapt::build_scene_bvh(sc, bm);
        if (sc.geometry_hash != zapt::kExpectedGeomHash[r.cfg.scene_detail - 1u]) return false;
        std::vector<uint8_t> rgb;
        const zapt::BucketRenderStats st =
            zapt::render_tiled_mt(sc, r.cfg, isa, sl, rgb, nullptr, nullptr, nullptr, bkt, r.ramp_ms);
        if (!st.all_tiles_completed) return false;
        if (out_pinned_ok != nullptr) *out_pinned_ok = st.pinned_ok;
        out_sha = zapt::sha256_hex(rgb);
        return !out_sha.empty();
    };

    // Gate 1: Binary Identity, CPU/Topology/Guard
    std::printf("[Gate  1/10] Binary Identity, CPU Topology & Guard...\n");
    std::fflush(stdout);
    g_ok[0] = (cpu.physical_cores >= 1u && cpu.logical_threads >= 1u && !cpu.guard.exe_sha256.empty());
    if (!g_ok[0]) fail_msg = "Gate 1: Invalid CPU topology or binary identity";

    // Gate 2: Cross-ISA 0-Byte SHA-256 Parity (CLASSIC-1080P, D2, 16 spp, 6b)
    std::vector<std::string> gate2_rows;
    uint64_t gate2_geom = 0ull;
    if (g_ok[0]) {
        std::printf("[Gate  2/10] Cross-ISA 0-Byte Parity (CLASSIC-1080P, D2 128KB L2)...\n");
        std::fflush(stdout);
        zapt::BenchRequest r = zapt::make_default_request(cpu);
        r.official_preset = zapt::OfficialPreset::Classic1080p;
        zapt::apply_official_preset(r, cpu);
        zapt::sanitize_request(r, cpu);
        uint32_t c_used = 1u;
        const std::vector<zapt::ThreadSlot> sl = zapt::resolve_thread_slots(cpu, r, c_used);
        const uint32_t bkt = zapt::resolve_bucket_size(r, cpu, static_cast<uint32_t>(sl.size()));
        const uint32_t tx = (r.cfg.width + bkt - 1u) / bkt;
        const uint32_t ty = (r.cfg.height + bkt - 1u) / bkt;
        const uint32_t tot_bkt = std::max(1u, tx * ty);

        double gm = 0.0, bm = 0.0;
        zapt::Scene sc = zapt::generate_benchmark_geometry(2u, gm);
        zapt::build_scene_bvh(sc, bm);

        std::atomic<uint32_t> done_b{0u};
        ProgressSpinnerGuard sp;
        const zapt::IsaParityReport rep = zapt::run_4isa_parity_suite(
            cpu, r, sc, gm, bm, sl, c_used, bkt, &done_b,
            [&](uint32_t idx, uint32_t tot, zapt::IsaPath isa) {
                char lbl[48]{};
                std::snprintf(lbl, sizeof(lbl), "Gate2 [%u/%u] %s", idx, tot, zapt::isa_path_name(isa));
                if (tty) sp.start(lbl, &done_b, tot_bkt, nullptr, 0u);
            },
            [&](uint32_t, uint32_t, const zapt::IsaParityEntry& e) {
                sp.finish();
                char row[160]{};
                std::snprintf(row, sizeof(row),
                    "%-7s | %8.2f ms | %5.2fx | %6u pts | %6.2f MRays/s | %s",
                    e.result.isa_name.c_str(), e.result.render_ms, e.speedup_vs_scalar,
                    e.result.score_pts, e.result.primary_mrays_s,
                    e.all_checks_passed ? "SHA-MATCH" : "FAIL!");
                std::printf("  %s\n", row);
                std::fflush(stdout);
                gate2_rows.emplace_back(row);
            });
        gate2_geom = rep.geometry_hash;
        g_ok[1] = rep.all_passed &&
                  (rep.geometry_hash == zapt::kExpectedGeomHash[1]) &&
                  (rep.reference_sha256 == zapt::kGoldenClassic1080pSha256);
        if (!g_ok[1]) fail_msg = "Gate 2: CLASSIC-1080P Cross-ISA parity or canonical SHA mismatch";
    }

    // Gate 3: Soft-Start/Stop Ramp Parity (--ramp-ms 0 vs 160 vs 320)
    if (fail_msg.empty()) {
        std::printf("[Gate  3/10] Soft-Start/Stop Ramp Parity (0 vs 160 vs 320 ms)...\n");
        std::fflush(stdout);
        zapt::BenchRequest r = zapt::make_default_request(cpu);
        r.official_preset = zapt::OfficialPreset::Custom;
        r.res_preset = zapt::ResPreset::Res1080p;
        r.cfg.spp = 1u; r.cfg.max_bounces = 6u; r.cfg.scene_detail = 2u;
        std::string s0, s160, s320;
        r.ramp_ms = 0u;   const bool ok0 = run_quick_sha(r, s0);
        r.ramp_ms = 160u; const bool ok1 = run_quick_sha(r, s160);
        r.ramp_ms = 320u; const bool ok2 = run_quick_sha(r, s320);
        g_ok[2] = ok0 && ok1 && ok2 && (s0 == s160) && (s0 == s320);
        if (!g_ok[2]) fail_msg = "Gate 3: Ramp SHA mismatch across 0/160/320 ms";
    }

    // Gate 4: Bucket Size Sweep (auto, 8, 16, 32, 64, 128, 256) + D1 & D3 check
    if (fail_msg.empty()) {
        std::printf("[Gate  4/10] Bucket Sweep (auto, 8..256 SHA-locked) + D1/D3...\n");
        std::fflush(stdout);
        zapt::BenchRequest r = zapt::make_default_request(cpu);
        r.official_preset = zapt::OfficialPreset::Custom;
        r.res_preset = zapt::ResPreset::Res1080p;
        r.cfg.spp = 1u; r.cfg.max_bounces = 6u; r.cfg.scene_detail = 2u; r.ramp_ms = 0u;
        std::string ref_sha;
        bool ok = run_quick_sha(r, ref_sha);
        const uint32_t bkts[6] = {8u, 16u, 32u, 64u, 128u, 256u};
        for (uint32_t b : bkts) {
            if (!ok) break;
            r.bucket_size = b;
            std::string bsha;
            ok = run_quick_sha(r, bsha) && (bsha == ref_sha);
        }
        if (ok) {
            r.bucket_size = 0u;
            std::string d1s, d3s;
            r.cfg.scene_detail = 1u; ok = ok && run_quick_sha(r, d1s);
            r.cfg.scene_detail = 3u; ok = ok && run_quick_sha(r, d3s);
        }
        g_ok[3] = ok;
        if (!g_ok[3]) fail_msg = "Gate 4: Bucket size sweep or D1/D3 check failed";
    }

    // Gate 5: Strict-LCD Detail Ladder Cross-ISA Parity (D1..D3, plus D4 if RAM >= 4 GB)
    const bool run_d4 = (cpu.ram_mb == 0ull || cpu.ram_mb >= 4096ull);
    const char* g5_label = run_d4 ? "D1..D4" : "D1..D3";
    if (fail_msg.empty()) {
        std::printf("[Gate  5/10] Strict-LCD Detail Ladder ISA Parity (%s @ 1080p 1spp)...\n", g5_label);
        std::fflush(stdout);
        bool ok = true;
        const uint32_t max_d = run_d4 ? 4u : 3u;
        for (uint32_t d = 1u; d <= max_d && ok; ++d) {
            zapt::BenchRequest r = zapt::make_default_request(cpu);
            r.official_preset = zapt::OfficialPreset::Custom;
            r.res_preset = zapt::ResPreset::Res1080p;
            r.cfg.spp = 1u; r.cfg.max_bounces = 6u; r.cfg.scene_detail = d; r.ramp_ms = 0u;
            zapt::sanitize_request(r, cpu);
            uint32_t c_used = 1u;
            const std::vector<zapt::ThreadSlot> sl = zapt::resolve_thread_slots(cpu, r, c_used);
            const uint32_t bkt = zapt::resolve_bucket_size(r, cpu, static_cast<uint32_t>(sl.size()));
            double gm = 0.0, bm = 0.0;
            zapt::Scene sc = zapt::generate_benchmark_geometry(d, gm);
            zapt::build_scene_bvh(sc, bm);
            const zapt::IsaParityReport rep = zapt::run_4isa_parity_suite(cpu, r, sc, gm, bm, sl, c_used, bkt);
            ok = rep.all_passed && (rep.geometry_hash == zapt::kExpectedGeomHash[d - 1u]);
            std::printf("  Detail %u (%zu tris): %s (Geom 0x%016llx)\n",
                        d, sc.triangles.size(), ok ? "PASS" : "FAIL",
                        static_cast<unsigned long long>(rep.geometry_hash));
            std::fflush(stdout);
        }
        g_ok[4] = ok;
        if (!g_ok[4]) fail_msg = "Gate 5: Detail ladder cross-ISA parity failed";
    }

    // Gate 6: Resolution Ladder (1080p..8K [+16K/32K], 2048x1152, odd 1921x1081 ISA) + Bounce Ladder (1/6/8/10/16)
    if (fail_msg.empty()) {
        std::printf("[Gate  6/10] Resolution Ladder (incl. odd 1921x1081 ISA) & Bounces...\n");
        std::fflush(stdout);
        bool ok = true;
        std::vector<zapt::ResPreset> ress = {
            zapt::ResPreset::Res1080p, zapt::ResPreset::Res2K,
            zapt::ResPreset::Res4K, zapt::ResPreset::Res8K
        };
        if (cpu.ram_mb == 0ull || cpu.ram_mb >= 4096ull) ress.push_back(zapt::ResPreset::Res16K);
        if (!quick_mode && (cpu.ram_mb == 0ull || cpu.ram_mb >= 12288ull)) ress.push_back(zapt::ResPreset::Res32K);

        zapt::BenchRequest r = zapt::make_default_request(cpu);
        r.official_preset = zapt::OfficialPreset::Custom;
        r.cfg.spp = 1u; r.cfg.max_bounces = 6u; r.cfg.scene_detail = 2u; r.ramp_ms = 0u;
        for (zapt::ResPreset rp : ress) {
            if (!ok) break;
            r.res_preset = rp;
            std::string sha;
            ok = run_quick_sha(r, sha);
        }
        if (ok) {
            r.res_preset = zapt::ResPreset::Custom;
            r.cfg.width = 2048u; r.cfg.height = 1152u;
            std::string sha;
            ok = run_quick_sha(r, sha);
        }
        if (ok) {
            // Odd 1921x1081 cross-ISA parity
            r.res_preset = zapt::ResPreset::Custom;
            r.cfg.width = 1921u; r.cfg.height = 1081u;
            zapt::sanitize_request(r, cpu);
            uint32_t c_used = 1u;
            const std::vector<zapt::ThreadSlot> sl = zapt::resolve_thread_slots(cpu, r, c_used);
            const uint32_t bkt = zapt::resolve_bucket_size(r, cpu, static_cast<uint32_t>(sl.size()));
            double gm = 0.0, bm = 0.0;
            zapt::Scene sc = zapt::generate_benchmark_geometry(2u, gm);
            zapt::build_scene_bvh(sc, bm);
            const zapt::IsaParityReport rep = zapt::run_4isa_parity_suite(cpu, r, sc, gm, bm, sl, c_used, bkt);
            ok = rep.all_passed;
        }
        const uint32_t bounces[5] = {1u, 6u, 8u, 10u, 16u};
        for (uint32_t bnc : bounces) {
            if (!ok) break;
            r.res_preset = zapt::ResPreset::Res1080p;
            r.cfg.spp = 2u; r.cfg.max_bounces = bnc;
            std::string sha;
            ok = run_quick_sha(r, sha);
        }
        g_ok[5] = ok;
        if (!g_ok[5]) fail_msg = "Gate 6: Resolution or bounce ladder failed";
    }

    // Gate 7: Topology & Manual Pinning Matrix (All, 1C/SMT, 1C/1T, No-SMT, Pin Core 0, Pin Thread 0)
    if (fail_msg.empty()) {
        std::printf("[Gate  7/10] Topology & Pinning Matrix (All, 1C/SMT, 1C/1T, No-SMT, Pin)...\n");
        std::fflush(stdout);
        zapt::BenchRequest base = zapt::make_default_request(cpu);
        base.official_preset = zapt::OfficialPreset::Custom;
        base.res_preset = zapt::ResPreset::Res1080p;
        base.cfg.spp = 2u; base.cfg.max_bounces = 6u; base.cfg.scene_detail = 2u; base.ramp_ms = 0u;

        std::string s_all, s_sc, s_st, s_nosmt, s_pc0, s_pt0;
        uint32_t pin_c0_ok = 0u, pin_t0_ok = 0u;
        bool ok = true;

        { zapt::BenchRequest r = base; r.thread_mode = zapt::ThreadMode::AllCore;      ok = ok && run_quick_sha(r, s_all); }
        { zapt::BenchRequest r = base; r.thread_mode = zapt::ThreadMode::SingleCore;   ok = ok && run_quick_sha(r, s_sc); }
        { zapt::BenchRequest r = base; r.thread_mode = zapt::ThreadMode::SingleThread; ok = ok && run_quick_sha(r, s_st); }
        { zapt::BenchRequest r = base; r.thread_mode = zapt::ThreadMode::Custom; r.requested_cores = cpu.physical_cores; r.requested_threads = cpu.physical_cores; ok = ok && run_quick_sha(r, s_nosmt); }
        { zapt::BenchRequest r = base; r.pin_mode = zapt::PinMode::Cores;   r.pinned_indices = {0u}; ok = ok && run_quick_sha(r, s_pc0, &pin_c0_ok); }
        { zapt::BenchRequest r = base; r.pin_mode = zapt::PinMode::Threads; r.pinned_indices = {0u}; ok = ok && run_quick_sha(r, s_pt0, &pin_t0_ok); }

        std::vector<uint32_t> parsed_range;
        const bool range_ok = zapt::parse_index_list("0-0,0", parsed_range) &&
                              parsed_range.size() == 1u && parsed_range[0] == 0u;
        g_ok[6] = ok && range_ok && !s_all.empty() &&
                  (s_all == s_sc) && (s_all == s_st) && (s_all == s_nosmt) &&
                  (s_all == s_pc0) && (s_all == s_pt0);
        if (!g_ok[6]) fail_msg = "Gate 7: Topology/pinning SHA mismatch";
    }

    // Gate 8: 5s Persistent Zero-Spike Soak + JSON & 24-bit BMP Export Verification
    std::string soak_summary = "N/A";
    if (fail_msg.empty()) {
        std::printf("[Gate  8/10] 5s Persistent Zero-Spike Soak + JSON/BMP Export Check...\n");
        std::fflush(stdout);
        zapt::BenchRequest r = zapt::make_default_request(cpu);
        r.official_preset = zapt::OfficialPreset::Custom;
        r.res_preset = zapt::ResPreset::Res1080p;
        r.cfg.spp = 2u; r.cfg.max_bounces = 6u; r.cfg.scene_detail = 2u;
        r.duration_sec = 5u; r.ramp_ms = zapt::kDefaultRampMs;
        zapt::sanitize_request(r, cpu);
        uint32_t c_used = 1u;
        const std::vector<zapt::ThreadSlot> sl = zapt::resolve_thread_slots(cpu, r, c_used);
        const uint32_t bkt = zapt::resolve_bucket_size(r, cpu, static_cast<uint32_t>(sl.size()));
        const uint32_t tx = (r.cfg.width + bkt - 1u) / bkt;
        const uint32_t ty = (r.cfg.height + bkt - 1u) / bkt;
        const uint32_t tot_bkt = std::max(1u, tx * ty);

        double gm = 0.0, bm = 0.0;
        zapt::Scene sc = zapt::generate_benchmark_geometry(2u, gm);
        zapt::build_scene_bvh(sc, bm);

        std::vector<uint8_t> rgb;
        std::atomic<uint32_t> done_b{0u}, live_p{1u};
        ProgressSpinnerGuard sp;
        sp.start("Gate8 Soak", &done_b, tot_bkt, &live_p, 5u);
        const zapt::SoakRenderResult soak = zapt::render_soak_mt(
            sc, r.cfg, best_isa, sl, rgb, 5u, r.ramp_ms,
            &done_b, nullptr, nullptr, bkt, &live_p, nullptr, nullptr);
        sp.finish();

        std::string s_sha; double s_ms = 0.0;
        const bool sent_ok = zapt::run_golden_sentinel(best_isa, s_sha, s_ms);
        const zapt::SpotVerifyStats spot = zapt::spot_verify_framebuffer(sc, r.cfg, rgb, 8u);
        const uint32_t p1 = (soak.first_pass_ms > 0.0)
            ? zapt::compute_score_pts((static_cast<double>(soak.agg_stats.primary_rays) / (soak.first_pass_ms / 1000.0)) / 1.0e6, 2u, 6u) : 0u;
        const uint32_t pn = (soak.last_pass_ms > 0.0)
            ? zapt::compute_score_pts((static_cast<double>(soak.agg_stats.primary_rays) / (soak.last_pass_ms / 1000.0)) / 1.0e6, 2u, 6u) : 0u;
        const zapt::BenchResult bres = zapt::finalize_bench_result(
            cpu, r, best_isa, c_used, bkt, sc, gm, bm, soak.agg_stats, rgb, soak.cancelled,
            sent_ok, s_sha, s_ms, spot, zapt::check_debugger_live(),
            soak.passes_completed, soak.total_wall_ms, p1, pn, soak.sha_mismatches);

        // Verify JSON & BMP write cleanly to a writable temp folder (exe dir -> CWD -> system temp)
        std::vector<std::string> temp_dirs;
        temp_dirs.push_back(out_dir);
        temp_dirs.push_back(".");
#if defined(_WIN32)
        const DWORD need_tmp = GetTempPathA(0u, nullptr);
        if (need_tmp > 0u && need_tmp <= 32768u) {
            std::string win_tmp(static_cast<size_t>(need_tmp), '\0');
            const DWORD tlen = GetTempPathA(need_tmp, win_tmp.data());
            if (tlen > 0u && tlen < need_tmp) {
                temp_dirs.emplace_back(win_tmp.data(), static_cast<size_t>(tlen));
            }
        }
#else
        const char* env_tmp = std::getenv("TMPDIR");
        if (env_tmp != nullptr && env_tmp[0] != '\0') temp_dirs.emplace_back(env_tmp);
        temp_dirs.emplace_back("/tmp");
#endif
        bool j_ok = false;
        bool b_ok = false;
        std::streamoff bmp_sz = 0;
        for (const std::string& td : temp_dirs) {
            const std::string tmp_json = join_path(td, "_zapt_val_tmp.json");
            const std::string tmp_bmp  = join_path(td, "_zapt_val_tmp.bmp");
            const bool tj = zapt::write_result_json(tmp_json, cpu, bres);
            const bool tb = zapt::write_bmp24(tmp_bmp, bres.width, bres.height, rgb);
            std::streamoff tsz = 0;
            bool j_fields_ok = false;
            if (tj) {
                std::ifstream jfs(tmp_json);
                std::ostringstream jss;
                jss << jfs.rdbuf();
                const std::string jstr = jss.str();
                j_fields_ok = (jstr.find("\"valid_score\": true") != std::string::npos) &&
                              (jstr.find(zapt::kGoldenSentinelSha256) != std::string::npos) &&
                              (jstr.find("\"sha_mismatches\": 0") != std::string::npos) &&
                              (jstr.find(bres.frame_sha256) != std::string::npos);
            }
            char bmagic[2]{};
            if (tb) {
                std::ifstream bfs(tmp_bmp, std::ios::binary | std::ios::ate);
                if (bfs) {
                    tsz = bfs.tellg();
                    bfs.seekg(0, std::ios::beg);
                    bfs.read(bmagic, 2);
                }
            }
            (void)std::remove(tmp_json.c_str());
            (void)std::remove(tmp_bmp.c_str());
            if (j_fields_ok && tb && tsz == 6220854 && bmagic[0] == 'B' && bmagic[1] == 'M') {
                j_ok = true;
                b_ok = true;
                bmp_sz = tsz;
                break;
            }
        }

        // Verify mid-run cancel_flag stops persistent worker pool cleanly without hang
        std::atomic<bool> test_cancel{false};
        std::thread cancel_trigger([&test_cancel]() {
            std::this_thread::sleep_for(std::chrono::milliseconds(150));
            test_cancel.store(true, std::memory_order_release);
        });
        std::vector<uint8_t> cancel_rgb;
        const zapt::SoakRenderResult cancel_res = zapt::render_soak_mt(
            sc, r.cfg, best_isa, sl, cancel_rgb, 10u, 0u,
            nullptr, nullptr, &test_cancel, bkt, nullptr, nullptr, nullptr);
        if (cancel_trigger.joinable()) cancel_trigger.join();

        g_ok[7] = bres.valid_score && (soak.sha_mismatches == 0u) && (soak.passes_completed >= 1u) &&
                  j_ok && b_ok && (bmp_sz == 6220854) && cancel_res.cancelled;
        char sbuf[160]{};
        std::snprintf(sbuf, sizeof(sbuf), "%u passes in %.1fs (1st %u -> Last %u, Droop %.2f%%, SHA-Diff %u) | BMP %lldB",
                      soak.passes_completed, soak.total_wall_ms / 1000.0,
                      p1, pn, bres.thermal_droop_pct, soak.sha_mismatches,
                      static_cast<long long>(bmp_sz));
        soak_summary = sbuf;
        if (!g_ok[7]) fail_msg = "Gate 8: Soak SHA-diff or JSON/BMP verification failed";
    }

    // Gate 9: Guard, Golden Sentinel & Input Sanitizer Checks
    if (fail_msg.empty()) {
        std::printf("[Gate  9/10] Guard, Golden Sentinel & Input Sanitizer Checks...\n");
        std::fflush(stdout);
        std::string sent_sha;
        double sent_ms = 0.0;
        const bool sent_ok = zapt::run_golden_sentinel(best_isa, sent_sha, sent_ms);
        std::vector<uint32_t> bad_idx;
        const bool rej_idx = !zapt::parse_index_list("abc", bad_idx);
        const bool rej_bkt = !zapt::is_valid_bucket_size(12u) && zapt::is_valid_bucket_size(32u);
        const char* c1080 = zapt::expected_full_frame_sha256(1920u, 1080u, 16u, 6u, 2u);
        const char* c4k   = zapt::expected_full_frame_sha256(3840u, 2160u, 512u, 8u, 2u);
        g_ok[8] = sent_ok && (sent_sha == zapt::kGoldenSentinelSha256) &&
                  rej_idx && rej_bkt &&
                  (c1080 != nullptr && std::string(c1080) == zapt::kGoldenClassic1080pSha256) &&
                  (c4k   != nullptr && std::string(c4k)   == zapt::kGoldenXtreme4kD2Sha256);
        if (!g_ok[8]) fail_msg = "Gate 9: Golden Sentinel or sanitizer check failed";
    }

    // Gate 10: Official Locked XTREME-4K (4K @ 512 spp, D2, 8b)
    std::string g10_line = "SKIPPED (Quick Mode)";
    if (fail_msg.empty()) {
        if (quick_mode) {
            std::printf("[Gate 10/10] Skipped full XTREME-4K (Quick Mode).\n");
            g_ok[9] = true;
        } else {
            std::printf("[Gate 10/10] Official Locked XTREME-4K (4K 512spp D2 8b)...\n");
            std::fflush(stdout);
            zapt::BenchRequest r = zapt::make_default_request(cpu);
            r.official_preset = zapt::OfficialPreset::Xtreme4K;
            zapt::apply_official_preset(r, cpu);
            zapt::sanitize_request(r, cpu);
            uint32_t c_used = 1u;
            const std::vector<zapt::ThreadSlot> sl = zapt::resolve_thread_slots(cpu, r, c_used);
            const uint32_t bkt = zapt::resolve_bucket_size(r, cpu, static_cast<uint32_t>(sl.size()));
            const uint32_t tx = (r.cfg.width + bkt - 1u) / bkt;
            const uint32_t ty = (r.cfg.height + bkt - 1u) / bkt;
            const uint32_t tot_bkt = std::max(1u, tx * ty);

            double gm = 0.0, bm = 0.0;
            zapt::Scene sc = zapt::generate_benchmark_geometry(2u, gm);
            zapt::build_scene_bvh(sc, bm);

            std::string s_sha; double s_ms = 0.0;
            const bool sent_ok = zapt::run_golden_sentinel(best_isa, s_sha, s_ms);

            std::vector<uint8_t> rgb;
            std::atomic<uint32_t> done_b{0u}, live_p{1u};
            ProgressSpinnerGuard sp;
            sp.start("XTREME-4K", &done_b, tot_bkt, &live_p, 0u);
            const zapt::SoakRenderResult soak = zapt::render_soak_mt(
                sc, r.cfg, best_isa, sl, rgb, 0u, r.ramp_ms,
                &done_b, nullptr, nullptr, bkt, &live_p, nullptr, nullptr);
            sp.finish();

            const zapt::SpotVerifyStats spot = zapt::spot_verify_framebuffer(sc, r.cfg, rgb, 8u);
            const zapt::BenchResult bres = zapt::finalize_bench_result(
                cpu, r, best_isa, c_used, bkt, sc, gm, bm, soak.agg_stats, rgb, soak.cancelled,
                sent_ok, s_sha, s_ms, spot, zapt::check_debugger_live(),
                soak.passes_completed, soak.total_wall_ms, 0u, 0u, soak.sha_mismatches);

            const bool g10_math_ok =
                !bres.cancelled && bres.verify.geom_hash_ok && bres.verify.tiles_complete_ok &&
                bres.verify.sentinel_ok && bres.verify.spot.passed &&
                bres.verify.timer_skew_ok && bres.verify.debugger_clean &&
                bres.verify.canonical_frame_ok &&
                (bres.frame_sha256 == zapt::kGoldenXtreme4kD2Sha256);
            g_ok[9] = g10_math_ok;
            const uint32_t disp_pts = (bres.score_pts > 0u)
                ? bres.score_pts
                : zapt::compute_score_pts(bres.primary_mrays_s, 2u, 8u);
            char gbuf[192]{};
            std::snprintf(gbuf, sizeof(gbuf), "%s%s | %s pts | %.2f MRays/s | %.2fs | SHA %s",
                          g_ok[9] ? "PASS" : "FAIL",
                          cpu.guard.guest_vm_detected ? " (VM)" : "",
                          format_u32_commas(disp_pts).c_str(),
                          bres.primary_mrays_s,
                          bres.render_ms / 1000.0,
                          short_sha(bres.frame_sha256).c_str());
            g10_line = gbuf;
            if (!g_ok[9]) fail_msg = "Gate 10: Official XTREME-4K failed canonical verification";
        }
    }

    const bool all_pass = fail_msg.empty();
    std::ostringstream oss;
    oss << "========================================================================\n";
    oss << " ZAPT V2.01 VALIDATION SUMMARY - "
        << (all_pass ? "ALL 10 GATES PASSED (EXIT=0)" : "FAILED") << "\n";
    oss << "========================================================================\n";
    oss << " CPU   : " << cpu.brand << " (" << cpu.ram_mb << " MB RAM)\n";
    oss << " Topo  : " << cpu.topology_summary << " | NUMA: " << cpu.numa_nodes << "\n";
    oss << " Guard : " << cpu.guard.env_summary << " | " << cpu.guard.timer_source << "\n";
#if defined(__aarch64__) || defined(_M_ARM64)
    oss << " ISA   : NEON=" << (cpu.has_neon ? "Y" : "N")
        << " SVE=" << (cpu.has_sve ? "Y" : "N") << "(VL=" << (cpu.sve_vl_bytes * 8u)
        << "b) Best=" << zapt::isa_path_name(cpu.best_isa) << "\n";
#else
    oss << " ISA   : SSE4.2=" << (cpu.has_sse42 ? "Y" : "N")
        << " AVX2=" << (cpu.has_avx2 ? "Y" : "N")
        << " AVX-512=" << (cpu.has_avx512 ? "Y" : "N")
        << " Best=" << zapt::isa_path_name(cpu.best_isa) << "\n";
#endif
    oss << " EXE   : " << cpu.guard.exe_sha256 << "\n";
    oss << "------------------------------------------------------------------------\n";
    oss << " G1:" << (g_ok[0] ? "OK" : "FAIL")
        << " G2:" << (g_ok[1] ? "OK" : "FAIL")
        << " G3:" << (g_ok[2] ? "OK" : "FAIL")
        << " G4:" << (g_ok[3] ? "OK" : "FAIL")
        << " G5:" << (g_ok[4] ? "OK" : "FAIL") << "(" << g5_label << ")"
        << " G6:" << (g_ok[5] ? "OK" : "FAIL")
        << " G7:" << (g_ok[6] ? "OK" : "FAIL")
        << " G8:" << (g_ok[7] ? "OK" : "FAIL")
        << " G9:" << (g_ok[8] ? "OK" : "FAIL") << "\n";
    oss << " G10 XTREME-4K: " << g10_line << "\n";
    if (!fail_msg.empty()) {
        oss << " ERROR : " << fail_msg << "\n";
    }
    oss << "------------------------------------------------------------------------\n";
    char g2hdr[128]{};
    std::snprintf(g2hdr, sizeof(g2hdr), " Gate 2 CLASSIC-1080P (Geom 0x%016llx, SHA 5e341cbd..a85191):\n",
                  static_cast<unsigned long long>(gate2_geom));
    oss << g2hdr;
    for (const std::string& row : gate2_rows) {
        oss << " " << row << "\n";
    }
    oss << "------------------------------------------------------------------------\n";
    oss << " Gate 8 Soak: " << soak_summary << "\n";

    // Save 1-screen summary .txt right next to the executable (fallback to cwd)
    std::string saved_path = join_path(out_dir, "v20_validation_summary.txt");
    bool saved_ok = false;
    {
        std::ofstream ofs(saved_path, std::ios::binary | std::ios::trunc);
        if (ofs) {
            ofs << oss.str() << "========================================================================\n";
            saved_ok = ofs.good();
        }
    }
    if (!saved_ok) {
        saved_path = "v20_validation_summary.txt";
        std::ofstream ofs(saved_path, std::ios::binary | std::ios::trunc);
        if (ofs) {
            ofs << oss.str() << "========================================================================\n";
            saved_ok = ofs.good();
        }
    }
    oss << " Saved File : " << (saved_ok ? saved_path : "(write failed - read-only folder)") << "\n";
    oss << "========================================================================\n";

    std::printf("\n%s", oss.str().c_str());
    std::fflush(stdout);
    return all_pass ? 0 : 1;
}

int run_interactive_menu(const zapt::CpuInfo& cpu) {
    zapt::BenchRequest req = zapt::make_default_request(cpu);
    std::string json_path;
    std::string bmp_path;

    for (;;) {
        zapt::sanitize_request(req, cpu);
        uint32_t preview_cores = 1u;
        const std::vector<zapt::ThreadSlot> preview_slots = zapt::resolve_thread_slots(cpu, req, preview_cores);
        const uint32_t preview_bkt = zapt::resolve_bucket_size(req, cpu, static_cast<uint32_t>(preview_slots.size()));
        const zapt::IsaPath preview_isa = zapt::resolve_isa(req, cpu);
        const std::string pin_desc = zapt::format_pin_summary(req.pin_mode, req.pinned_indices);

        // Compact 18-line layout so the entire menu fits on 480p / 80x24 screens without scrolling
        std::printf("\n========================================================================\n");
        std::printf(" %s %s | %s (%.0f GB)\n",
                    zapt::kBenchName, zapt::kBenchVersion,
                    cpu.brand.c_str(), static_cast<double>(cpu.ram_mb) / 1024.0);
        std::printf(" Topo: %s | Env: %s\n", cpu.topology_summary.c_str(), cpu.guard.env_summary.c_str());
#if defined(__aarch64__) || defined(_M_ARM64)
        std::printf(" ISA : NEON=%s SVE=%s(VL=%ub) Best=%s | Cfg: %s %ux%u@%u D%u %ub\n",
                    cpu.has_neon ? "Y" : "N", cpu.has_sve ? "Y" : "N", cpu.sve_vl_bytes * 8u,
                    zapt::isa_path_name(cpu.best_isa), zapt::official_preset_code(req.official_preset),
                    req.cfg.width, req.cfg.height, req.cfg.spp, req.cfg.scene_detail, req.cfg.max_bounces);
#else
        std::printf(" ISA : SSE4.2=%s AVX2=%s AVX-512=%s Best=%s | Cfg: %s %ux%u@%u D%u %ub\n",
                    cpu.has_sse42 ? "Y" : "N", cpu.has_avx2 ? "Y" : "N", cpu.has_avx512 ? "Y" : "N",
                    zapt::isa_path_name(cpu.best_isa), zapt::official_preset_code(req.official_preset),
                    req.cfg.width, req.cfg.height, req.cfg.spp, req.cfg.scene_detail, req.cfg.max_bounces);
#endif
        std::printf(" Run : %uC/%uT(%s) | %s | Bkt:%u | Soak:%us | Ramp:%ums\n",
                    preview_cores, static_cast<uint32_t>(preview_slots.size()), pin_desc.c_str(),
                    zapt::isa_path_name(preview_isa), preview_bkt, req.duration_sec, req.ramp_ms);
        std::printf("------------------------------------------------------------------------\n");
        std::printf("  1) Quick Run: CLASSIC-1080P (1080p @ 16 spp, D2, 6b - Fast Golden)\n");
        std::printf("  2) Quick Run: XTREME-4K     (4K @ 512 spp, D2, 8b - Official)\n");
        std::printf("  3) Quick Run: XTREME-8K / 16K / 32K (High-Res Tiers)\n");
        std::printf("  4) Verify All ISAs          (0-Byte SHA-256 Parity Sweep)\n");
        std::printf("  5) BUILT-IN 10-GATE VALIDATOR (Quick/Full -> saves summary .txt)\n");
        std::printf("  6) Topology & Threading     (All, 1C/SMT, 1C/1T, No-SMT, Pin)\n");
        std::printf("  7) ISA Path & Bucket Size   (Auto/Manual ISA, 8..256 Bucket)\n");
        std::printf("  8) Custom Workload & Soak   (Res, SPP, Bounces, D1..D4, Soak)\n");
        std::printf("  9) RUN CURRENT CONFIGURATION\n");
        std::printf("  o) Outputs (JSON:%s BMP:%s) | r) Reset | h) Help | 0) Exit\n",
                    json_path.empty() ? "Off" : "On", bmp_path.empty() ? "Off" : "On");
        std::printf("========================================================================\n");

        std::string choice;
        if (!prompt_line("Select [0-9,o,r,h]: ", choice)) {
            return 0;
        }
        const std::string low = to_lower(choice);
        if (low.empty()) continue;

        if (low == "0" || low == "q" || low == "exit" || low == "quit") {
            return 0;
        } else if (low == "h" || low == "help") {
            std::printf("\n");
            print_usage(cpu);
            pause_for_enter();
        } else if (low == "r" || low == "reset") {
            req = zapt::make_default_request(cpu);
            json_path.clear();
            bmp_path.clear();
            std::printf("  [Reset to Official XTREME-4K defaults]\n");
        } else if (low == "o" || low == "outputs") {
            menu_outputs(json_path, bmp_path);
        } else if (low == "1") {
            zapt::BenchRequest run_req = req;
            run_req.official_preset = zapt::OfficialPreset::Classic1080p;
            zapt::apply_official_preset(run_req, cpu);
            if (run_req.pin_mode != zapt::PinMode::Auto || run_req.thread_mode == zapt::ThreadMode::Custom) {
                run_req.pin_mode = zapt::PinMode::Auto;
                run_req.pinned_indices.clear();
                run_req.thread_mode = zapt::ThreadMode::AllCore;
            }
            (void)execute_bench_request(cpu, run_req, false, json_path, bmp_path);
            pause_for_enter();
        } else if (low == "2") {
            zapt::BenchRequest run_req = req;
            run_req.official_preset = zapt::OfficialPreset::Xtreme4K;
            zapt::apply_official_preset(run_req, cpu);
            if (run_req.pin_mode != zapt::PinMode::Auto || run_req.thread_mode == zapt::ThreadMode::Custom) {
                run_req.pin_mode = zapt::PinMode::Auto;
                run_req.pinned_indices.clear();
                run_req.thread_mode = zapt::ThreadMode::AllCore;
            }
            (void)execute_bench_request(cpu, run_req, false, json_path, bmp_path);
            pause_for_enter();
        } else if (low == "3") {
            for (;;) {
                std::printf("\n--- Official XTREME High-Resolution Tiers (D2 128KB L2, 8 bounces) ---\n");
                std::printf("  1) XTREME-8K   (7680x4320   @ 1024 spp, ~272B rays)\n");
                std::printf("  2) XTREME-16K  (15360x8640  @ 2048 spp, ~2.17T rays)\n");
                std::printf("  3) XTREME-32K  (30720x17280 @ 4096 spp, ~17.4T rays)\n");
                std::printf("  0) Back to Main Menu\n");
                std::string tier;
                if (!prompt_line("Select tier [0-3]: ", tier) || tier == "0") break;
                if (tier == "1" || tier == "2" || tier == "3") {
                    zapt::BenchRequest run_req = req;
                    if (tier == "1")      run_req.official_preset = zapt::OfficialPreset::Xtreme8K;
                    else if (tier == "2") run_req.official_preset = zapt::OfficialPreset::Xtreme16K;
                    else                  run_req.official_preset = zapt::OfficialPreset::Xtreme32K;
                    zapt::apply_official_preset(run_req, cpu);
                    if (run_req.pin_mode != zapt::PinMode::Auto || run_req.thread_mode == zapt::ThreadMode::Custom) {
                        run_req.pin_mode = zapt::PinMode::Auto;
                        run_req.pinned_indices.clear();
                        run_req.thread_mode = zapt::ThreadMode::AllCore;
                    }
                    (void)execute_bench_request(cpu, run_req, false, json_path, bmp_path);
                    pause_for_enter();
                } else if (!tier.empty()) {
                    std::printf("  [Unknown tier '%s' - enter 0-3]\n", tier.c_str());
                }
            }
        } else if (low == "4") {
            zapt::BenchRequest parity_req = zapt::make_default_request(cpu);
            parity_req.official_preset = zapt::OfficialPreset::Classic1080p;
            zapt::apply_official_preset(parity_req, cpu);
            (void)execute_bench_request(cpu, parity_req, true, "", "");
            pause_for_enter();
        } else if (low == "5") {
            for (;;) {
                std::printf("\n--- Built-In 10-Gate Validation Suite (Zero Scripts Required) ---\n");
                std::printf("  1) Quick Validation (Gates 1-9, skips 512-spp 4K, saves summary .txt)\n");
                std::printf("  2) Full Validation  (Gates 1-10, includes Official XTREME-4K)\n");
                std::printf("  0) Back to Main Menu\n");
                std::string vsel;
                if (!prompt_line("Validation [0-2]: ", vsel) || vsel == "0") break;
                if (vsel == "1" || vsel == "2") {
                    (void)run_builtin_validation(cpu, vsel == "1");
                    pause_for_enter();
                } else if (!vsel.empty()) {
                    std::printf("  [Unknown option '%s' - enter 0-2]\n", vsel.c_str());
                }
            }
        } else if (low == "6") {
            menu_topology(cpu, req);
        } else if (low == "7") {
            menu_isa_bucket(cpu, req);
        } else if (low == "8") {
            menu_workload_soak(cpu, req);
        } else if (low == "9") {
            const std::string eq = build_equivalent_cli_cmd(req, cpu, json_path, bmp_path);
            std::printf("\nEquivalent CLI: %s\n\n", eq.c_str());
            (void)execute_bench_request(cpu, req, false, json_path, bmp_path);
            pause_for_enter();
        } else {
            std::printf("  [Unknown selection '%s' - enter 0-9, o, r, or h]\n", choice.c_str());
        }
    }
}

} // namespace

int main(int argc, char** argv) {
    const zapt::CpuInfo cpu = zapt::query_cpu_info();
#if defined(_WIN32)
    if (argc <= 1) {
        DWORD pids[2]{};
        if (GetConsoleProcessList(pids, 2u) == 1u) {
            FreeConsole();
        }
        return zapt::run_gui(cpu);
    }
#else
    if (argc <= 1) {
        return run_interactive_menu(cpu);
    }
#endif

    zapt::BenchRequest req = zapt::make_default_request(cpu);
    std::string json_path;
    std::string bmp_path;
    bool force_gui = false;
    bool force_menu = false;
    bool run_self_test = false;
    bool self_test_quick = false;
    bool run_gui_test = false;
    bool gui_test_quick = false;
    bool verify_isa = false;
    bool saw_pin_cores = false;
    bool saw_pin_threads = false;

    for (int i = 1; i < argc; ++i) {
        const std::string arg = to_lower(argv[i]);
        auto need_val = [&](const char* flag) -> const char* {
            if (i + 1 >= argc) {
                std::fprintf(stderr, "[ERROR] Missing value for %s\n", flag);
                return nullptr;
            }
            return argv[++i];
        };

        if (arg == "--help" || arg == "-h") {
            print_usage(cpu);
            return 0;
        } else if (arg == "--gui") {
            force_gui = true;
        } else if (arg == "--gui-selftest") {
            run_gui_test = true;
            gui_test_quick = false;
        } else if (arg == "--gui-selftest-quick") {
            run_gui_test = true;
            gui_test_quick = true;
        } else if (arg == "--menu") {
            force_menu = true;
        } else if (arg == "--self-test") {
            run_self_test = true;
            self_test_quick = false;
        } else if (arg == "--self-test-quick") {
            run_self_test = true;
            self_test_quick = true;
        } else if (arg == "--cli") {
            // Explicit CLI trigger
        } else if (arg == "--verify-isa") {
            verify_isa = true;
        } else if (arg == "--preset") {
            const char* v = need_val("--preset");
            if (!v) return 2;
            const std::string p = to_lower(v);
            if (p == "xtreme4k" || p == "xtreme-4k" || p == "4k" || p == "default") {
                req.official_preset = zapt::OfficialPreset::Xtreme4K;
                zapt::apply_official_preset(req, cpu);
            } else if (p == "xtreme8k" || p == "xtreme-8k" || p == "8k") {
                req.official_preset = zapt::OfficialPreset::Xtreme8K;
                zapt::apply_official_preset(req, cpu);
            } else if (p == "xtreme16k" || p == "xtreme-16k" || p == "16k") {
                req.official_preset = zapt::OfficialPreset::Xtreme16K;
                zapt::apply_official_preset(req, cpu);
            } else if (p == "xtreme32k" || p == "xtreme-32k" || p == "32k") {
                req.official_preset = zapt::OfficialPreset::Xtreme32K;
                zapt::apply_official_preset(req, cpu);
            } else if (p == "classic" || p == "classic1080p" || p == "classic-1080p" || p == "classic-check") {
                req.official_preset = zapt::OfficialPreset::Classic1080p;
                zapt::apply_official_preset(req, cpu);
            } else if (p == "custom" || p == "diag") {
                req.official_preset = zapt::OfficialPreset::Custom;
            } else {
                std::fprintf(stderr, "[ERROR] Unknown --preset value: %s (use xtreme4k, xtreme8k, xtreme16k, xtreme32k, classic, custom)\n", v);
                return 2;
            }
        } else if (arg == "--res") {
            const char* v = need_val("--res");
            if (!v) return 2;
            req.official_preset = zapt::OfficialPreset::Custom;
            const std::string r = to_lower(v);
            if (r == "1080p" || r == "fhd")      req.res_preset = zapt::ResPreset::Res1080p;
            else if (r == "2k" || r == "1440p")  req.res_preset = zapt::ResPreset::Res2K;
            else if (r == "4k" || r == "2160p")  req.res_preset = zapt::ResPreset::Res4K;
            else if (r == "8k")                  req.res_preset = zapt::ResPreset::Res8K;
            else if (r == "16k")                 req.res_preset = zapt::ResPreset::Res16K;
            else if (r == "32k")                 req.res_preset = zapt::ResPreset::Res32K;
            else {
                std::fprintf(stderr, "[ERROR] Unknown --res value: %s\n", v);
                return 2;
            }
        } else if (arg == "--width") {
            const char* v = need_val("--width");
            if (!v) return 2;
            uint32_t wv = 0u;
            if (!parse_u32_strict(v, wv) || wv == 0u) {
                std::fprintf(stderr, "[ERROR] Invalid --width value: %s (expected %u..%u)\n",
                             v, zapt::kMinRenderWidth, zapt::kMaxRenderWidth);
                return 2;
            }
            req.official_preset = zapt::OfficialPreset::Custom;
            req.res_preset = zapt::ResPreset::Custom;
            req.cfg.width = wv;
        } else if (arg == "--height") {
            const char* v = need_val("--height");
            if (!v) return 2;
            uint32_t hv = 0u;
            if (!parse_u32_strict(v, hv) || hv == 0u) {
                std::fprintf(stderr, "[ERROR] Invalid --height value: %s (expected %u..%u)\n",
                             v, zapt::kMinRenderHeight, zapt::kMaxRenderHeight);
                return 2;
            }
            req.official_preset = zapt::OfficialPreset::Custom;
            req.res_preset = zapt::ResPreset::Custom;
            req.cfg.height = hv;
        } else if (arg == "--mode") {
            const char* v = need_val("--mode");
            if (!v) return 2;
            const std::string m = to_lower(v);
            req.pin_mode = zapt::PinMode::Auto;
            req.pinned_indices.clear();
            if (m == "all" || m == "all-core" || m == "mc")          req.thread_mode = zapt::ThreadMode::AllCore;
            else if (m == "single-core" || m == "sc" || m == "1c")   req.thread_mode = zapt::ThreadMode::SingleCore;
            else if (m == "single-thread" || m == "st" || m == "1t") req.thread_mode = zapt::ThreadMode::SingleThread;
            else if (m == "nosmt" || m == "all-nosmt" || m == "smt-off") {
                req.official_preset = zapt::OfficialPreset::Custom;
                req.thread_mode = zapt::ThreadMode::Custom;
                req.requested_cores = cpu.physical_cores;
                req.requested_threads = cpu.physical_cores;
            } else if (m == "custom") {
                req.official_preset = zapt::OfficialPreset::Custom;
                req.thread_mode = zapt::ThreadMode::Custom;
            } else {
                std::fprintf(stderr, "[ERROR] Unknown --mode value: %s\n", v);
                return 2;
            }
        } else if (arg == "--pin-cores") {
            const char* v = need_val("--pin-cores");
            if (!v) return 2;
            if (saw_pin_threads) {
                std::fprintf(stderr, "[ERROR] Cannot combine --pin-cores and --pin-threads in the same run.\n");
                return 2;
            }
            std::vector<uint32_t> parsed;
            if (!zapt::parse_index_list(v, parsed)) {
                std::fprintf(stderr, "[ERROR] Invalid --pin-cores list: %s (expected e.g. 0,2,4-7)\n", v);
                return 2;
            }
            size_t valid_cnt = 0u;
            for (uint32_t idx : parsed) {
                if (static_cast<size_t>(idx) < cpu.cores.size()) ++valid_cnt;
            }
            if (valid_cnt == 0u) {
                std::fprintf(stderr, "[ERROR] --pin-cores list '%s' has no valid indices for this CPU (valid: 0..%zu)\n",
                             v, cpu.cores.empty() ? 0u : (cpu.cores.size() - 1u));
                return 2;
            }
            if (valid_cnt < parsed.size()) {
                std::fprintf(stderr, "[WARN] Ignoring out-of-range --pin-cores indices (valid: 0..%zu)\n",
                             cpu.cores.size() - 1u);
            }
            saw_pin_cores = true;
            req.official_preset = zapt::OfficialPreset::Custom;
            req.thread_mode = zapt::ThreadMode::Custom;
            req.pin_mode = zapt::PinMode::Cores;
            req.pinned_indices = std::move(parsed);
        } else if (arg == "--pin-threads") {
            const char* v = need_val("--pin-threads");
            if (!v) return 2;
            if (saw_pin_cores) {
                std::fprintf(stderr, "[ERROR] Cannot combine --pin-cores and --pin-threads in the same run.\n");
                return 2;
            }
            std::vector<uint32_t> parsed;
            if (!zapt::parse_index_list(v, parsed)) {
                std::fprintf(stderr, "[ERROR] Invalid --pin-threads list: %s (expected e.g. 0,2,4-7)\n", v);
                return 2;
            }
            size_t valid_cnt = 0u;
            for (uint32_t idx : parsed) {
                if (static_cast<size_t>(idx) < cpu.all_slots.size()) ++valid_cnt;
            }
            if (valid_cnt == 0u) {
                std::fprintf(stderr, "[ERROR] --pin-threads list '%s' has no valid indices for this CPU (valid: 0..%zu)\n",
                             v, cpu.all_slots.empty() ? 0u : (cpu.all_slots.size() - 1u));
                return 2;
            }
            if (valid_cnt < parsed.size()) {
                std::fprintf(stderr, "[WARN] Ignoring out-of-range --pin-threads indices (valid: 0..%zu)\n",
                             cpu.all_slots.size() - 1u);
            }
            saw_pin_threads = true;
            req.official_preset = zapt::OfficialPreset::Custom;
            req.thread_mode = zapt::ThreadMode::Custom;
            req.pin_mode = zapt::PinMode::Threads;
            req.pinned_indices = std::move(parsed);
        } else if (arg == "--cores") {
            const char* v = need_val("--cores");
            if (!v) return 2;
            uint32_t cv = 0u;
            if (!parse_u32_strict(v, cv) || cv == 0u) {
                std::fprintf(stderr, "[ERROR] Invalid --cores value: %s (expected 1..%u)\n", v, cpu.physical_cores);
                return 2;
            }
            req.official_preset = zapt::OfficialPreset::Custom;
            req.thread_mode = zapt::ThreadMode::Custom;
            req.pin_mode = zapt::PinMode::Auto;
            req.pinned_indices.clear();
            req.requested_cores = cv;
        } else if (arg == "--threads") {
            const char* v = need_val("--threads");
            if (!v) return 2;
            uint32_t tv = 0u;
            if (!parse_u32_strict(v, tv) || tv == 0u) {
                std::fprintf(stderr, "[ERROR] Invalid --threads value: %s (expected 1..%u)\n", v, zapt::kMaxBenchThreads);
                return 2;
            }
            req.official_preset = zapt::OfficialPreset::Custom;
            req.thread_mode = zapt::ThreadMode::Custom;
            req.pin_mode = zapt::PinMode::Auto;
            req.pinned_indices.clear();
            req.requested_threads = tv;
        } else if (arg == "--isa") {
            const char* v = need_val("--isa");
            if (!v) return 2;
            const std::string s = to_lower(v);
            if (s == "auto") {
                req.auto_isa = true;
            } else {
                req.official_preset = zapt::OfficialPreset::Custom;
                req.auto_isa = false;
                if (s == "avx512" || s == "avx-512")      req.isa = zapt::IsaPath::AVX512;
                else if (s == "avx2")                     req.isa = zapt::IsaPath::AVX2;
                else if (s == "sse42" || s == "sse4.2")   req.isa = zapt::IsaPath::SSE42;
                else if (s == "neon" || s == "asimd")     req.isa = zapt::IsaPath::NEON;
                else if (s == "sve" || s == "sve2")       req.isa = zapt::IsaPath::SVE;
                else if (s == "scalar")                   req.isa = zapt::IsaPath::Scalar;
                else {
                    std::fprintf(stderr, "[ERROR] Unknown --isa value: %s\n", v);
                    return 2;
                }
            }
        } else if (arg == "--bucket") {
            const char* v = need_val("--bucket");
            if (!v) return 2;
            const std::string b = to_lower(v);
            if (b == "auto") {
                req.bucket_size = 0u;
            } else {
                uint32_t bkt = 0u;
                if (!parse_u32_strict(v, bkt) || !zapt::is_valid_bucket_size(bkt)) {
                    std::fprintf(stderr, "[ERROR] Invalid --bucket value: %s (use auto, 8, 16, 32, 64, 128, or 256)\n", v);
                    return 2;
                }
                req.official_preset = zapt::OfficialPreset::Custom;
                req.bucket_size = bkt;
            }
        } else if (arg == "--spp") {
            const char* v = need_val("--spp");
            if (!v) return 2;
            uint32_t sv = 0u;
            if (!parse_u32_strict(v, sv) || sv == 0u || sv > zapt::kMaxBenchSpp) {
                std::fprintf(stderr, "[ERROR] Invalid --spp value: %s (expected 1..%u)\n", v, zapt::kMaxBenchSpp);
                return 2;
            }
            req.official_preset = zapt::OfficialPreset::Custom;
            req.cfg.spp = sv;
        } else if (arg == "--bounces") {
            const char* v = need_val("--bounces");
            if (!v) return 2;
            uint32_t bv = 0u;
            if (!parse_u32_strict(v, bv) || bv < 1u || bv > 16u) {
                std::fprintf(stderr, "[ERROR] Invalid --bounces value: %s (expected 1..16)\n", v);
                return 2;
            }
            req.official_preset = zapt::OfficialPreset::Custom;
            req.cfg.max_bounces = bv;
        } else if (arg == "--detail") {
            const char* v = need_val("--detail");
            if (!v) return 2;
            uint32_t dv = 0u;
            if (!parse_u32_strict(v, dv) || dv < 1u || dv > 4u) {
                std::fprintf(stderr, "[ERROR] Invalid --detail value: %s (expected 1..4)\n", v);
                return 2;
            }
            req.official_preset = zapt::OfficialPreset::Custom;
            req.cfg.scene_detail = dv;
        } else if (arg == "--duration" || arg == "--loop") {
            const char* v = need_val("--duration");
            if (!v) return 2;
            uint32_t d = 0u;
            if (!parse_u32_strict(v, d) || d > zapt::kMaxDurationSec) {
                std::fprintf(stderr, "[ERROR] Invalid --duration value: %s (expected 0..%u)\n", v, zapt::kMaxDurationSec);
                return 2;
            }
            if (d > 0u) req.official_preset = zapt::OfficialPreset::Custom;
            req.duration_sec = d;
        } else if (arg == "--ramp-ms" || arg == "--ramp") {
            const char* v = need_val("--ramp-ms");
            if (!v) return 2;
            uint32_t r_ms = 0u;
            if (!parse_u32_strict(v, r_ms) || r_ms > zapt::kMaxRampMs) {
                std::fprintf(stderr, "[ERROR] Invalid --ramp-ms value: %s (expected 0..%u)\n", v, zapt::kMaxRampMs);
                return 2;
            }
            if (r_ms != zapt::kDefaultRampMs) req.official_preset = zapt::OfficialPreset::Custom;
            req.ramp_ms = r_ms;
        } else if (arg == "--json") {
            const char* v = need_val("--json");
            if (!v) return 2;
            json_path = v;
        } else if (arg == "--bmp") {
            const char* v = need_val("--bmp");
            if (!v) return 2;
            bmp_path = v;
        } else {
            std::fprintf(stderr, "[ERROR] Unrecognized argument: %s (use --help)\n", argv[i]);
            return 2;
        }
    }

    if (run_gui_test) {
#if defined(_WIN32)
        return zapt::run_gui_selftest(cpu, gui_test_quick);
#else
        (void)gui_test_quick;
        std::fprintf(stderr, "[ERROR] Native Win32 GUI self-test is only available on Windows.\n");
        return 2;
#endif
    }
    if (run_self_test) {
        return run_builtin_validation(cpu, self_test_quick);
    }
    if (force_menu) {
        return run_interactive_menu(cpu);
    }
    if (force_gui) {
#if defined(_WIN32)
        return zapt::run_gui(cpu);
#else
        std::fprintf(stderr, "[ERROR] Native Win32 GUI is only available on Windows.\n");
        return 2;
#endif
    }

    return execute_bench_request(cpu, req, verify_isa, json_path, bmp_path);
}
