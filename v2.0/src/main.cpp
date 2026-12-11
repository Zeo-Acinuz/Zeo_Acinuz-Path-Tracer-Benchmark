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
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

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
#if defined(_WIN32)
    std::printf("  ZeoAcinuzPathTracer_V20.exe                    Launch compact verified Win32 GUI\n");
    std::printf("  ZeoAcinuzPathTracer_V20.exe --cli [options]    Run headless CLI benchmark\n\n");
#else
    std::printf("  ./zapt_v20_arm64 --cli [options]               Run headless CLI benchmark\n");
    std::printf("  ./zapt_v20_arm64 --cli --preset classic --verify-isa   Verify 0-byte ISA parity\n\n");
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
    std::printf("  --gui                               Force launch GUI\n");
    std::printf("  --help, -h                          Show this help message\n");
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
    std::printf("TOPOLOGY          : %uC / %uT (%s, pinned %u/%u, NUMA %u)\n",
                r.cores_used, r.threads_used, r.thread_mode_name.c_str(),
                r.pinned_ok, r.threads_used, r.numa_nodes_used);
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
    std::printf("========================================================================\n");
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
        print_usage(cpu);
        return 0;
    }
#endif

    zapt::BenchRequest req = zapt::make_default_request(cpu);
    std::string json_path;
    std::string bmp_path;
    bool force_gui = false;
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

    if (force_gui) {
#if defined(_WIN32)
        return zapt::run_gui(cpu);
#else
        std::fprintf(stderr, "[ERROR] Native Win32 GUI is only available on Windows.\n");
        return 2;
#endif
    }

    zapt::sanitize_request(req, cpu);
    uint32_t cores_used = 1u;
    const std::vector<zapt::ThreadSlot> slots = zapt::resolve_thread_slots(cpu, req, cores_used);
    const uint32_t bucket_size = zapt::resolve_bucket_size(req, cpu, static_cast<uint32_t>(slots.size()));
    const uint64_t fb_mb = zapt::estimate_framebuffer_bytes(req.cfg.width, req.cfg.height) / (1024ull * 1024ull);
    const std::string pin_desc = zapt::format_pin_summary(req.pin_mode, req.pinned_indices);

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
        const zapt::IsaParityReport rep =
            zapt::run_4isa_parity_suite(cpu, req, scene, gen_ms, bvh_ms, slots, cores_used, bucket_size);
        for (const zapt::IsaParityEntry& e : rep.entries) {
            const zapt::BenchResult& res = e.result;
            std::printf("%-7s | %8.2f ms | %5.2fx | %5u pts | %6.2f MRays/s | Sent:%s | Spot:%u/%u | %s\n",
                        res.isa_name.c_str(), res.render_ms, e.speedup_vs_scalar, res.score_pts,
                        res.primary_mrays_s,
                        res.verify.sentinel_ok ? "OK" : "FAIL",
                        res.verify.spot.pixels_checked - res.verify.spot.pixels_mismatched,
                        res.verify.spot.pixels_checked,
                        e.sha_matches_scalar ? "SHA-MATCH" : "SHA-DIFF");
        }
        std::printf("\nGeom Hash    : 0x%016llx\n", static_cast<unsigned long long>(rep.geometry_hash));
        std::printf("Frame SHA-256: %s\n", rep.reference_sha256.c_str());
        return rep.all_passed ? 0 : 1;
    }

    const zapt::IsaPath used_isa = zapt::resolve_isa(req, cpu);

    // Pre-run Golden Sentinel verification (strictly outside QPC render timer)
    std::string sentinel_sha;
    double sentinel_ms = 0.0;
    const bool sentinel_ok = zapt::run_golden_sentinel(used_isa, sentinel_sha, sentinel_ms);

    std::vector<uint8_t> rgb;
    std::printf("Run    : %s | %ux%u @ %u spp | D%u | %u bounces | %uC/%uT [%s] | %ux%u bkt | %s | Ramp %ums\n",
                zapt::official_preset_code(req.official_preset),
                req.cfg.width, req.cfg.height, req.cfg.spp,
                req.cfg.scene_detail, req.cfg.max_bounces,
                cores_used, static_cast<uint32_t>(slots.size()),
                pin_desc.c_str(),
                bucket_size, bucket_size,
                zapt::isa_path_name(used_isa),
                req.ramp_ms);
    std::fflush(stdout);

    uint32_t first_pts = 0u;
    uint32_t last_pts = 0u;
    const zapt::SoakRenderResult soak = zapt::render_soak_mt(
        scene, req.cfg, used_isa, slots, rgb,
        req.duration_sec, req.ramp_ms,
        nullptr, nullptr, nullptr, bucket_size, nullptr, nullptr,
        [&](uint32_t pass_idx, const zapt::BucketRenderStats& pst, double wall_ms, uint32_t sha_diff) {
            const double pass_mrays = (pst.render_ms > 0.0)
                ? (static_cast<double>(pst.primary_rays) / (pst.render_ms / 1000.0)) / 1.0e6
                : 0.0;
            const uint32_t pass_pts = zapt::compute_score_pts(pass_mrays, req.cfg.scene_detail, req.cfg.max_bounces);
            if (pass_idx == 1u) first_pts = pass_pts;
            last_pts = pass_pts;
            std::printf("  Pass %2u | %8.2f ms | %5u pts | %6.2f MRays/s | Elapsed %5.1fs | %s\n",
                        pass_idx, pst.render_ms, pass_pts, pass_mrays, wall_ms / 1000.0,
                        (sha_diff == 0u) ? "SHA-OK" : "SHA-DIFF!");
            std::fflush(stdout);
        });

    if (first_pts == 0u && soak.first_pass_ms > 0.0) {
        const double mr1 = (static_cast<double>(soak.agg_stats.primary_rays) / (soak.first_pass_ms / 1000.0)) / 1.0e6;
        first_pts = zapt::compute_score_pts(mr1, req.cfg.scene_detail, req.cfg.max_bounces);
    }
    if (last_pts == 0u && soak.last_pass_ms > 0.0) {
        const double mrn = (static_cast<double>(soak.agg_stats.primary_rays) / (soak.last_pass_ms / 1000.0)) / 1.0e6;
        last_pts = zapt::compute_score_pts(mrn, req.cfg.scene_detail, req.cfg.max_bounces);
    }

    // Post-run 64-pixel independent Scalar Spot-Verify + live debugger check (outside QPC timer)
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
