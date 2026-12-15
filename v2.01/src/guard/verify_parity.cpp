#include "guard/verify_parity.h"
#include "contracts/accel_types.h"
#include "contracts/det_math.h"
#include "contracts/sha256.h"
#include "core/bench_config.h"
#include "core/bvh_builder.h"
#include "core/bvh_wide.h"
#include "core/scene_generator.h"
#include "core/shader_bsdf.h"
#include "core/thread_scheduler.h"
#include "guard/verify_guard.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <mutex>
#include <string>
#include <vector>

#if defined(_MSC_VER)
#pragma fp_contract(off)
#elif defined(__clang__)
#pragma STDC FP_CONTRACT OFF
#endif

namespace zapt {
namespace {

std::mutex g_sentinel_mutex;
bool g_sentinel_ready = false;
Scene g_sentinel_scene;
FastAccel g_sentinel_accel;

} // namespace

SpotVerifyStats spot_verify_framebuffer(
    const Scene& scene,
    const RenderConfig& cfg,
    const std::vector<uint8_t>& rgb24,
    uint32_t grid_dim) {
    using Clock = std::chrono::steady_clock;
    const auto t0 = Clock::now();
    SpotVerifyStats out{};
    const uint32_t w = cfg.width;
    const uint32_t h = cfg.height;
    if (w == 0u || h == 0u || rgb24.size() < static_cast<size_t>(w) * static_cast<size_t>(h) * 3u) {
        return out;
    }

    ScopedCachedAccel cached = acquire_cached_accel(scene, IsaPath::Scalar);
    const AccelView view = cached.view;
    const ColdShade* cold_shade = cached.cold_shade;
    if (view.bvh2 == nullptr || cold_shade == nullptr) {
        return out;
    }

    const CameraBasis cam = make_camera_basis(w, h);
    const float inv_spp = 1.0f / static_cast<float>(cfg.spp);
    const uint32_t dim = std::clamp(grid_dim, 4u, 16u);

    for (uint32_t gy = 0u; gy < dim; ++gy) {
        for (uint32_t gx = 0u; gx < dim; ++gx) {
            // Stratified deterministic pixel selection spanning hero center, glass, columns, and borders
            const uint32_t cell_w = std::max(1u, w / dim);
            const uint32_t cell_h = std::max(1u, h / dim);
            const uint32_t jitter = (gx * 73856093u) ^ (gy * 19349663u) ^ 0x5A3C9E1Du;
            const uint32_t px = std::min(w - 1u, gx * cell_w + (jitter % cell_w));
            const uint32_t py = std::min(h - 1u, gy * cell_h + ((jitter >> 8u) % cell_h));
            const uint64_t pid = static_cast<uint64_t>(py) * static_cast<uint64_t>(w) + static_cast<uint64_t>(px);

            Vec3 accum{0.0f, 0.0f, 0.0f};
            for (uint32_t s = 0u; s < cfg.spp; ++s) {
                Pcg32 rng{};
                rng.seed(pid * 0x9E3779B97F4A7C15ull + static_cast<uint64_t>(s) * 0xBF58476D1CE4E5B9ull,
                         static_cast<uint64_t>(s) + 1u);
                const float u = (static_cast<float>(px) + rng.next_float()) * cam.inv_w;
                const float v = (static_cast<float>(py) + rng.next_float()) * cam.inv_h;
                const float sx = (2.0f * u - 1.0f) * cam.half_w;
                const float sy = (1.0f - 2.0f * v) * cam.half_h;
                Ray ray = make_ray(cam.pos, cam.fwd + cam.right * sx + cam.up * sy);
                Vec3 throughput{1.0f, 1.0f, 1.0f};
                for (uint32_t bounce = 0u; bounce < cfg.max_bounces; ++bounce) {
                    CompactHit hit{};
                    intersect_single_hot_scalar(view, to_single_ray(ray), hit);
                    if (hit.tri_id == 0xFFFFFFFFu) {
                        accum += throughput * env_background(ray.dir);
                        break;
                    }
                    Vec3 emission{};
                    Ray next_ray{};
                    if (!shade_hit_cold(scene, cold_shade, ray, hit, throughput, rng, emission, next_ray)) {
                        accum += emission;
                        break;
                    }
                    ray = next_ray;
                }
            }

            uint8_t exp_r = 0u, exp_g = 0u, exp_b = 0u;
            encode_pixel_rgb24(accum, inv_spp, exp_r, exp_g, exp_b);
            const size_t idx = static_cast<size_t>(pid) * 3u;
            ++out.pixels_checked;
            if (rgb24[idx + 0u] != exp_r || rgb24[idx + 1u] != exp_g || rgb24[idx + 2u] != exp_b) {
                ++out.pixels_mismatched;
            }
        }
    }

    const auto t1 = Clock::now();
    out.verify_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
    out.passed = (out.pixels_checked > 0u && out.pixels_mismatched == 0u);
    return out;
}

bool run_golden_sentinel(IsaPath isa, std::string& out_sha256, double& out_ms) {
    using Clock = std::chrono::steady_clock;
    const auto t0 = Clock::now();
    std::lock_guard<std::mutex> lock(g_sentinel_mutex);
    if (!g_sentinel_ready) {
        double gm = 0.0, bm = 0.0;
        g_sentinel_scene = generate_benchmark_geometry(2u, gm);
        build_scene_bvh(g_sentinel_scene, bm);
        g_sentinel_accel = build_fast_accel(g_sentinel_scene);
        g_sentinel_ready = true;
    }
    if (isa == IsaPath::SSE42 || isa == IsaPath::NEON) {
        ensure_qbvh4(g_sentinel_accel);
    } else if (isa == IsaPath::AVX2 || isa == IsaPath::AVX512) {
        ensure_qbvh8(g_sentinel_accel);
    } else if (isa == IsaPath::SVE) {
        ensure_qbvh4(g_sentinel_accel);
        ensure_qbvh8(g_sentinel_accel);
    }

    RenderConfig scfg{};
    scfg.width = 64u;
    scfg.height = 36u;
    scfg.spp = 4u;
    scfg.max_bounces = 8u;
    scfg.scene_detail = 2u;

    std::vector<uint8_t> rgb;
    render_frame_single_thread(g_sentinel_scene, g_sentinel_accel, scfg, isa, rgb, 32u);
    out_sha256 = sha256_hex(rgb);

    const auto t1 = Clock::now();
    out_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
    return (out_sha256 == kGoldenSentinelSha256);
}

IsaParityReport run_4isa_parity_suite(
    const CpuInfo& cpu,
    const BenchRequest& req,
    const Scene& scene,
    double gen_ms,
    double bvh_ms,
    const std::vector<ThreadSlot>& slots,
    uint32_t cores_used,
    uint32_t bucket_size,
    std::atomic<uint32_t>* completed_buckets,
    IsaStartCallback on_isa_start,
    IsaDoneCallback on_isa_done) {
    IsaParityReport report{};
    report.geometry_hash = scene.geometry_hash;
    report.all_passed = true;

    std::vector<IsaPath> paths;
    paths.push_back(IsaPath::Scalar);
    if (cpu.has_sse42)  paths.push_back(IsaPath::SSE42);
    if (cpu.has_avx2)   paths.push_back(IsaPath::AVX2);
    if (cpu.has_avx512) paths.push_back(IsaPath::AVX512);
    if (cpu.has_neon)   paths.push_back(IsaPath::NEON);
    if (cpu.has_sve)    paths.push_back(IsaPath::SVE);

    const uint32_t total_paths = static_cast<uint32_t>(paths.size());
    double scalar_ms = 0.0;
    for (uint32_t pi = 0u; pi < total_paths; ++pi) {
        const IsaPath isa = paths[pi];
        if (completed_buckets != nullptr) {
            completed_buckets->store(0u, std::memory_order_relaxed);
        }
        if (on_isa_start) {
            on_isa_start(pi + 1u, total_paths, isa);
        }

        std::string sent_sha;
        double sent_ms = 0.0;
        const bool sent_ok = run_golden_sentinel(isa, sent_sha, sent_ms);

        std::vector<uint8_t> rgb;
        const BucketRenderStats st =
            render_tiled_mt(scene, req.cfg, isa, slots, rgb, completed_buckets, nullptr, nullptr, bucket_size);
        const SpotVerifyStats spot = spot_verify_framebuffer(scene, req.cfg, rgb, 8u);
        const bool dbg_post = check_debugger_live();

        BenchResult res = finalize_bench_result(
            cpu, req, isa, cores_used, bucket_size, scene, gen_ms, bvh_ms, st, rgb, false,
            sent_ok, sent_sha, sent_ms, spot, dbg_post);

        if (isa == IsaPath::Scalar) {
            report.reference_sha256 = res.frame_sha256;
            scalar_ms = res.render_ms;
        }

        IsaParityEntry entry{};
        entry.isa = isa;
        entry.sha_matches_scalar = (res.frame_sha256 == report.reference_sha256);
        entry.all_checks_passed = entry.sha_matches_scalar && sent_ok && spot.passed && st.all_tiles_completed;
        entry.speedup_vs_scalar = (res.render_ms > 0.0) ? (scalar_ms / res.render_ms) : 0.0;
        entry.result = std::move(res);
        if (!entry.all_checks_passed) {
            report.all_passed = false;
        }
        if (on_isa_done) {
            on_isa_done(pi + 1u, total_paths, entry);
        }
        report.entries.push_back(std::move(entry));
    }
    return report;
}

} // namespace zapt
