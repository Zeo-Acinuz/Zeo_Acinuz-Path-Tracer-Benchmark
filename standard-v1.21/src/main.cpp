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
#include "bench_core.h"
#include "gui_win32.h"
#include "sha256.h"
#include <algorithm>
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

uint32_t parse_u32(const char* text, uint32_t fallback) {
    if (text == nullptr || *text == '\0') {
        return fallback;
    }
    char* end_ptr = nullptr;
    const unsigned long val = std::strtoul(text, &end_ptr, 10);
    if (end_ptr == text) {
        return fallback;
    }
    return static_cast<uint32_t>(val);
}

void print_usage(const zapt::CpuInfo& cpu) {
    std::printf("Zeo_Acinuz Path Tracer Benchmark %s - Deterministic CPU Path Tracing Benchmark\n", zapt::kBenchVersion);
    std::printf("CPU : %s\n", cpu.brand.c_str());
    std::printf("Topo: %s | NUMA: %u | EcoQoS Opt-Out: %s\n",
                cpu.topology_summary.c_str(),
                cpu.numa_nodes,
                cpu.eco_qos_disabled ? "Active (HighQoS)" : "OS Default");
    std::printf("ISA : SSE4.2=%s | AVX2=%s | AVX-512=%s | Best=%s\n\n",
                cpu.has_sse42 ? "Yes" : "No",
                cpu.has_avx2 ? "Yes" : "No",
                cpu.has_avx512 ? "Yes" : "No",
                zapt::isa_path_name(cpu.best_isa));
    std::printf("Usage:\n");
    std::printf("  ZeoAcinuzPathTracer_V121.exe                      Launch native Win32 GUI\n");
    std::printf("  ZeoAcinuzPathTracer_V121.exe --cli [options]      Run headless CLI benchmark\n\n");
    std::printf("Options:\n");
    std::printf("  --res <1080p|2k|4k|8k|16k|32k>    Resolution preset (1080p min, 32K max)\n");
    std::printf("  --width <1920..30720>             Custom width (sets Custom resolution)\n");
    std::printf("  --height <1080..17280>            Custom height (sets Custom resolution)\n");
    std::printf("  --mode <all|nosmt|single-core|single-thread|custom>\n");
    std::printf("                                    Topology preset (single-core = 1C/SMT, single-thread = 1C/1T)\n");
    std::printf("  --cores <1..N>                    Physical core count (sets Custom topology)\n");
    std::printf("  --threads <1..2048>               Thread count (sets Custom topology)\n");
    std::printf("  --isa <auto|avx512|avx2|sse42|scalar>\n");
    std::printf("  --bucket <auto|16|32|64>          Bucket tile size (auto = 32x32 symmetric, 16x16 hybrid/>256T)\n");
    std::printf("  --spp <1..1024>                   Samples per pixel (default: 16)\n");
    std::printf("  --detail <1|2|3>                  Procedural scene detail (default: 1)\n");
    std::printf("  --duration <0..3600>              Sustained thermal loop seconds (0 = single pass, 60/600 = loop)\n");
    std::printf("  --json <path>                     Export signed JSON verification result\n");
    std::printf("  --bmp <path>                      Save rendered 24-bit BMP\n");
    std::printf("  --verify-isa                      Run all supported ISAs and verify SHA-256 parity\n");
    std::printf("  --gui                             Force launch GUI\n");
    std::printf("  --help, -h                        Show this help message\n");
}

void print_result_cli(const zapt::BenchResult& r) {
    std::printf("------------------------------------------------------------------------\n");
    std::printf("Score             : %u pts\n", r.score_pts);
    std::printf("Render Time       : %.2f ms (%.3f s)%s\n",
                r.render_ms, r.render_ms / 1000.0,
                (r.passes_completed > 1u) ? " [avg/pass]" : "");
    std::printf("Primary Rate      : %.2f MRays/s\n", r.primary_mrays_s);
    if (r.duration_sec > 0u || r.passes_completed > 1u) {
        std::printf("Sustained Loop    : %u passes in %.2f s (target %us)\n",
                    r.passes_completed, r.total_elapsed_ms / 1000.0, r.duration_sec);
        std::printf("Thermal Droop     : First %u pts -> Last %u pts (%.2f%% droop)\n",
                    r.first_pass_pts, r.last_pass_pts, r.thermal_droop_pct);
        std::printf("Loop Stability    : %s (mismatches: %u)\n",
                    (r.sha_mismatches == 0u) ? "PASS (100% SHA-MATCH)" : "FAIL (SHA-DIFF!)",
                    r.sha_mismatches);
    }
    std::printf("Resolution        : %ux%u (%s, %.1f MB FB) @ %u spp | Detail %u\n",
                r.width, r.height, r.res_preset_name.c_str(), r.framebuffer_mb, r.spp, r.scene_detail);
    std::printf("Topology          : %uC / %uT (%s, pinned %u/%u, NUMA %u)\n",
                r.cores_used, r.threads_used, r.thread_mode_name.c_str(),
                r.pinned_ok, r.threads_used, r.numa_nodes_used);
    std::printf("Engine            : %s | %ux%u spiral (%u/%u)\n",
                r.kernel_tag.c_str(), r.bucket_size, r.bucket_size, r.buckets_done, r.total_buckets);
    std::printf("Working Set       : Tree %.2f MB | Hot %.2f MB | ColdShade %.2f MB\n",
                r.accel_tree_mb, r.accel_hot_mb, r.accel_cold_mb);
    std::printf("Cache Advisory    : %s\n", r.cache_advisory.c_str());
    std::printf("Scene / BVH       : %zu tris, %zu nodes (Gen %.1f ms, BVH %.1f ms)\n",
                r.triangles, r.bvh_nodes, r.scene_gen_ms, r.bvh_ms);
    std::printf("Geometry Hash     : 0x%016llx\n", static_cast<unsigned long long>(r.geometry_hash));
    std::printf("Frame SHA-256     : %s\n", r.frame_sha256.c_str());
    std::printf("Result SHA-256    : %s\n", r.result_sha256.c_str());
    std::printf("------------------------------------------------------------------------\n");
}

} // namespace

int main(int argc, char** argv) {
    const zapt::CpuInfo cpu = zapt::query_cpu_info();
    if (argc <= 1) {
        DWORD pids[2]{};
        if (GetConsoleProcessList(pids, 2u) == 1u) {
            FreeConsole();
        }
        return zapt::run_gui(cpu);
    }

    zapt::BenchRequest req = zapt::make_default_request(cpu);
    std::string json_path;
    std::string bmp_path;
    bool force_gui = false;
    bool verify_isa = false;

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
        } else if (arg == "--res") {
            const char* v = need_val("--res");
            if (!v) return 2;
            const std::string r = to_lower(v);
            if (r == "1080p" || r == "fhd")      req.res_preset = zapt::ResPreset::Res1080p;
            else if (r == "2k" || r == "1440p")  req.res_preset = zapt::ResPreset::Res2K;
            else if (r == "4k" || r == "2160p")  req.res_preset = zapt::ResPreset::Res4K;
            else if (r == "8k")                  req.res_preset = zapt::ResPreset::Res8K;
            else if (r == "16k")                 req.res_preset = zapt::ResPreset::Res16K;
            else if (r == "32k")                 req.res_preset = zapt::ResPreset::Res32K;
            else {
                std::fprintf(stderr, "[ERROR] Unknown --res value: %s (use 1080p, 2k, 4k, 8k, 16k, 32k)\n", v);
                return 2;
            }
        } else if (arg == "--width") {
            const char* v = need_val("--width");
            if (!v) return 2;
            req.res_preset = zapt::ResPreset::Custom;
            req.cfg.width = parse_u32(v, zapt::kMinRenderWidth);
        } else if (arg == "--height") {
            const char* v = need_val("--height");
            if (!v) return 2;
            req.res_preset = zapt::ResPreset::Custom;
            req.cfg.height = parse_u32(v, zapt::kMinRenderHeight);
        } else if (arg == "--mode") {
            const char* v = need_val("--mode");
            if (!v) return 2;
            const std::string m = to_lower(v);
            if (m == "all" || m == "all-core" || m == "mc")          req.thread_mode = zapt::ThreadMode::AllCore;
            else if (m == "nosmt" || m == "all-nosmt" || m == "smt-off") {
                req.thread_mode = zapt::ThreadMode::Custom;
                req.requested_cores = cpu.physical_cores;
                req.requested_threads = cpu.physical_cores;
            }
            else if (m == "single-core" || m == "sc" || m == "1c")   req.thread_mode = zapt::ThreadMode::SingleCore;
            else if (m == "single-thread" || m == "st" || m == "1t") req.thread_mode = zapt::ThreadMode::SingleThread;
            else if (m == "custom")                                  req.thread_mode = zapt::ThreadMode::Custom;
            else {
                std::fprintf(stderr, "[ERROR] Unknown --mode value: %s\n", v);
                return 2;
            }
        } else if (arg == "--cores") {
            const char* v = need_val("--cores");
            if (!v) return 2;
            req.thread_mode = zapt::ThreadMode::Custom;
            req.requested_cores = parse_u32(v, cpu.physical_cores);
        } else if (arg == "--threads") {
            const char* v = need_val("--threads");
            if (!v) return 2;
            req.thread_mode = zapt::ThreadMode::Custom;
            req.requested_threads = parse_u32(v, cpu.logical_threads);
        } else if (arg == "--isa") {
            const char* v = need_val("--isa");
            if (!v) return 2;
            const std::string s = to_lower(v);
            if (s == "auto") {
                req.auto_isa = true;
            } else if (s == "avx512" || s == "avx-512") {
                req.auto_isa = false;
                req.isa = zapt::IsaPath::AVX512;
            } else if (s == "avx2") {
                req.auto_isa = false;
                req.isa = zapt::IsaPath::AVX2;
            } else if (s == "sse42" || s == "sse4.2") {
                req.auto_isa = false;
                req.isa = zapt::IsaPath::SSE42;
            } else if (s == "scalar") {
                req.auto_isa = false;
                req.isa = zapt::IsaPath::Scalar;
            } else {
                std::fprintf(stderr, "[ERROR] Unknown --isa value: %s\n", v);
                return 2;
            }
        } else if (arg == "--bucket") {
            const char* v = need_val("--bucket");
            if (!v) return 2;
            const std::string b = to_lower(v);
            req.bucket_size = (b == "auto") ? 0u : parse_u32(v, 0u);
        } else if (arg == "--spp") {
            const char* v = need_val("--spp");
            if (!v) return 2;
            req.cfg.spp = parse_u32(v, 16u);
        } else if (arg == "--detail") {
            const char* v = need_val("--detail");
            if (!v) return 2;
            req.cfg.scene_detail = parse_u32(v, 1u);
        } else if (arg == "--duration" || arg == "--loop") {
            const char* v = need_val("--duration");
            if (!v) return 2;
            req.duration_sec = parse_u32(v, 0u);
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
        return zapt::run_gui(cpu);
    }

    zapt::sanitize_request(req, cpu);
    uint32_t cores_used = 1u;
    const std::vector<zapt::ThreadSlot> slots =
        zapt::build_thread_slots(cpu, req.requested_cores, req.requested_threads, cores_used);
    const uint32_t bucket_size = zapt::resolve_bucket_size(req, cpu, static_cast<uint32_t>(slots.size()));
    const uint64_t fb_mb = zapt::estimate_framebuffer_bytes(req.cfg.width, req.cfg.height) / (1024ull * 1024ull);

    std::printf("=== Zeo_Acinuz Path Tracer Benchmark %s CLI ===\n", zapt::kBenchVersion);
    std::printf("System : %s (%.1f GB RAM)\n",
                cpu.brand.c_str(), static_cast<double>(cpu.ram_mb) / 1024.0);
    std::printf("Topo   : %s | NUMA: %u | EcoQoS Opt-Out: %s\n",
                cpu.topology_summary.c_str(),
                cpu.numa_nodes,
                cpu.eco_qos_disabled ? "Active" : "OS Default");
    if (cpu.avail_ram_mb > 0u && fb_mb + 256ull > cpu.avail_ram_mb) {
        std::printf("[WARN] Framebuffer requires %llu MB, available RAM is %llu MB.\n",
                    static_cast<unsigned long long>(fb_mb),
                    static_cast<unsigned long long>(cpu.avail_ram_mb));
    }

    double gen_ms = 0.0;
    double bvh_ms = 0.0;
    const zapt::Scene scene = zapt::build_benchmark_scene(req.cfg.scene_detail, gen_ms, bvh_ms);

    if (verify_isa) {
        std::vector<zapt::IsaPath> paths;
        paths.push_back(zapt::IsaPath::Scalar);
        if (cpu.has_sse42)  paths.push_back(zapt::IsaPath::SSE42);
        if (cpu.has_avx2)   paths.push_back(zapt::IsaPath::AVX2);
        if (cpu.has_avx512) paths.push_back(zapt::IsaPath::AVX512);
        std::printf("Verify : %ux%u @ %u spp | %uC / %uT | %ux%u spiral | Detail %u (Gen %.1f + BVH %.1f ms)\n\n",
                    req.cfg.width, req.cfg.height, req.cfg.spp,
                    cores_used, static_cast<uint32_t>(slots.size()),
                    bucket_size, bucket_size, req.cfg.scene_detail, gen_ms, bvh_ms);
        std::string ref_sha;
        double scalar_ms = 0.0;
        bool all_match = true;
        for (zapt::IsaPath isa : paths) {
            std::vector<uint8_t> rgb;
            const zapt::BucketRenderStats st =
                zapt::render_tiled_mt(scene, req.cfg, isa, slots, rgb, nullptr, nullptr, nullptr, bucket_size);
            const zapt::BenchResult res =
                zapt::finalize_bench_result(cpu, req, isa, cores_used, bucket_size, scene, gen_ms, bvh_ms, st, rgb, false);
            if (isa == zapt::IsaPath::Scalar) {
                ref_sha = res.frame_sha256;
                scalar_ms = res.render_ms;
            }
            const bool match = (res.frame_sha256 == ref_sha);
            if (!match) all_match = false;
            const double speedup = (res.render_ms > 0.0) ? (scalar_ms / res.render_ms) : 0.0;
            std::printf("%-7s | %8.2f ms | %5.2fx | %5u pts | %6.2f MRays/s | Tree %4.1f MB | Pinned %u/%u | %s\n",
                        res.isa_name.c_str(), res.render_ms, speedup, res.score_pts,
                        res.primary_mrays_s, res.accel_tree_mb, res.pinned_ok, res.threads_used,
                        match ? "SHA-MATCH" : "SHA-DIFF");
        }
        std::printf("\nGeom Hash    : 0x%016llx\n", static_cast<unsigned long long>(scene.geometry_hash));
        std::printf("Frame SHA-256: %s\n", ref_sha.c_str());
        return all_match ? 0 : 1;
    }

    const zapt::IsaPath used_isa = zapt::resolve_isa(req, cpu);
    std::vector<uint8_t> rgb;
    using Clock = std::chrono::steady_clock;
    const auto loop_t0 = Clock::now();
    const double target_ms = static_cast<double>(req.duration_sec) * 1000.0;

    uint32_t passes = 0u;
    double sum_render_ms = 0.0;
    uint32_t first_pts = 0u;
    uint32_t last_pts = 0u;
    uint32_t sha_mismatches = 0u;
    std::string pass1_sha;
    zapt::BucketRenderStats last_stats{};

    if (req.duration_sec > 0u) {
        std::printf("Loop   : Sustained %us thermal soak (%ux%u @ %u spp | %uC/%uT | %s)\n",
                    req.duration_sec, req.cfg.width, req.cfg.height, req.cfg.spp,
                    cores_used, static_cast<uint32_t>(slots.size()), zapt::isa_path_name(used_isa));
    }

    while (true) {
        last_stats = zapt::render_tiled_mt(
            scene, req.cfg, used_isa, slots, rgb, nullptr, nullptr, nullptr, bucket_size);
        ++passes;
        sum_render_ms += last_stats.render_ms;
        const double pass_mrays = (last_stats.render_ms > 0.0)
            ? (static_cast<double>(last_stats.primary_rays) / (last_stats.render_ms / 1000.0)) / 1.0e6
            : 0.0;
        const uint32_t pass_pts = zapt::compute_score_pts(pass_mrays, req.cfg.scene_detail);
        if (passes == 1u) {
            first_pts = pass_pts;
            if (req.duration_sec > 0u) {
                pass1_sha = zapt::sha256_hex(rgb);
            }
        } else if (req.duration_sec > 0u) {
            const std::string cur_sha = zapt::sha256_hex(rgb);
            if (cur_sha != pass1_sha) {
                ++sha_mismatches;
            }
        }
        last_pts = pass_pts;

        if (req.duration_sec == 0u) {
            break;
        }
        const double wall_ms = std::chrono::duration<double, std::milli>(Clock::now() - loop_t0).count();
        std::printf("  Pass %2u | %8.2f ms | %5u pts | %6.2f MRays/s | Elapsed %5.1fs | %s\n",
                    passes, last_stats.render_ms, pass_pts, pass_mrays, wall_ms / 1000.0,
                    (sha_mismatches == 0u) ? "SHA-OK" : "SHA-DIFF!");
        std::fflush(stdout);
        if (wall_ms >= target_ms) {
            break;
        }
    }

    const double total_wall_ms = std::chrono::duration<double, std::milli>(Clock::now() - loop_t0).count();
    zapt::BucketRenderStats agg_stats = last_stats;
    if (passes > 0u) {
        agg_stats.render_ms = sum_render_ms / static_cast<double>(passes);
    }

    const zapt::BenchResult res = zapt::finalize_bench_result(
        cpu, req, used_isa, cores_used, bucket_size, scene, gen_ms, bvh_ms, agg_stats, rgb, false,
        passes, total_wall_ms, first_pts, last_pts, sha_mismatches);
    print_result_cli(res);

    bool io_ok = (sha_mismatches == 0u);
    if (!json_path.empty()) {
        const bool ok = zapt::write_result_json(json_path, cpu, res);
        std::printf("JSON Export       : %s (%s)\n", ok ? "OK" : "FAILED", json_path.c_str());
        if (!ok) io_ok = false;
    }
    if (!bmp_path.empty()) {
        const bool ok = zapt::write_bmp24(bmp_path, res.width, res.height, rgb);
        std::printf("BMP Output        : %s (%s)\n", ok ? "OK" : "FAILED", bmp_path.c_str());
        if (!ok) io_ok = false;
    }
    return io_ok ? 0 : 1;
}
