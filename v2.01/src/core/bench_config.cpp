#include "core/bench_config.h"
#include "contracts/sha256.h"
#include "core/cpu_topology.h"
#include "core/thread_scheduler.h"
#include "guard/verify_guard.h"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <set>
#include <string>

namespace zapt {
namespace {

void append_reason(std::string& dst, const char* msg) {
    if (!dst.empty()) dst += "; ";
    dst += msg;
}

bool parse_u32_strict(const std::string& tok, uint32_t& out_val) {
    size_t start = 0;
    while (start < tok.size() && std::isspace(static_cast<unsigned char>(tok[start]))) ++start;
    size_t end = tok.size();
    while (end > start && std::isspace(static_cast<unsigned char>(tok[end - 1]))) --end;
    if (start >= end) return false;
    uint64_t acc = 0u;
    for (size_t i = start; i < end; ++i) {
        const unsigned char ch = static_cast<unsigned char>(tok[i]);
        if (!std::isdigit(ch)) return false;
        acc = acc * 10ull + static_cast<uint64_t>(ch - '0');
        if (acc > 0xFFFFFFFFull) return false;
    }
    out_val = static_cast<uint32_t>(acc);
    return true;
}

} // namespace

const char* official_preset_name(OfficialPreset p) {
    switch (p) {
        case OfficialPreset::Xtreme4K:     return "Official Extreme 4K (4K 512spp D2 8b - 128KB L2, 34B Rays)";
        case OfficialPreset::Xtreme8K:     return "Official Extreme 8K (8K 1024spp D2 8b - 128KB L2, 272B Rays)";
        case OfficialPreset::Xtreme16K:    return "Official Extreme 16K (16K 2048spp D2 8b - 128KB L2, 2.17T Rays)";
        case OfficialPreset::Xtreme32K:    return "Official Extreme 32K (32K 4096spp D2 8b - 128KB L2, 17.4T Rays)";
        case OfficialPreset::Classic1080p: return "Official Classic 1080p (1080p 16spp D2 6b - 128KB L2 Golden SHA)";
        case OfficialPreset::Custom:
        default:                           return "Custom / Diagnostic (UNOFFICIAL)";
    }
}

const char* official_preset_code(OfficialPreset p) {
    switch (p) {
        case OfficialPreset::Xtreme4K:     return "XTREME-4K";
        case OfficialPreset::Xtreme8K:     return "XTREME-8K";
        case OfficialPreset::Xtreme16K:    return "XTREME-16K";
        case OfficialPreset::Xtreme32K:    return "XTREME-32K";
        case OfficialPreset::Classic1080p: return "CLASSIC-1080P";
        case OfficialPreset::Custom:
        default:                           return "CUSTOM-DIAG";
    }
}

const char* official_status_label(OfficialStatus st) {
    switch (st) {
        case OfficialStatus::VerifiedOfficial: return "OFFICIAL [VERIFIED]";
        case OfficialStatus::CustomDiagnostic: return "CUSTOM / DIAGNOSTIC (UNOFFICIAL)";
        case OfficialStatus::InvalidCorrupted:
        default:                               return "INVALID RUN (REJECTED)";
    }
}

const char* res_preset_name(ResPreset preset) {
    switch (preset) {
        case ResPreset::Res1080p: return "1080p (1920x1080)";
        case ResPreset::Res2K:    return "2K (2560x1440)";
        case ResPreset::Res4K:    return "4K (3840x2160)";
        case ResPreset::Res8K:    return "8K (7680x4320)";
        case ResPreset::Res16K:   return "16K (15360x8640)";
        case ResPreset::Res32K:   return "32K (30720x17280)";
        case ResPreset::Custom:   return "Custom";
        default:                  return "Unknown";
    }
}

const char* thread_mode_name(ThreadMode mode) {
    switch (mode) {
        case ThreadMode::AllCore:      return "All-Core";
        case ThreadMode::SingleCore:   return "Single-Core (SMT)";
        case ThreadMode::SingleThread: return "Single-Thread (1T)";
        case ThreadMode::Custom:       return "Custom";
        default:                       return "Unknown";
    }
}

const char* pin_mode_name(PinMode mode) {
    switch (mode) {
        case PinMode::Cores:   return "Pinned Cores";
        case PinMode::Threads: return "Pinned Threads";
        case PinMode::Auto:
        default:               return "Auto";
    }
}

bool parse_index_list(const std::string& spec, std::vector<uint32_t>& out_indices) {
    out_indices.clear();
    if (spec.empty()) return false;

    std::vector<uint32_t> parsed;
    size_t pos = 0;
    while (pos <= spec.size()) {
        const size_t comma = spec.find(',', pos);
        const std::string part = (comma == std::string::npos)
            ? spec.substr(pos)
            : spec.substr(pos, comma - pos);
        const size_t dash = part.find('-');
        if (dash == std::string::npos) {
            uint32_t idx = 0u;
            if (!parse_u32_strict(part, idx)) return false;
            parsed.push_back(idx);
        } else {
            if (part.find('-', dash + 1u) != std::string::npos) return false;
            uint32_t lo = 0u, hi = 0u;
            if (!parse_u32_strict(part.substr(0, dash), lo)) return false;
            if (!parse_u32_strict(part.substr(dash + 1u), hi)) return false;
            if (hi < lo || (hi - lo) >= kMaxBenchThreads) return false;
            for (uint32_t v = lo; v <= hi; ++v) {
                parsed.push_back(v);
                if (v == hi) break;
            }
        }
        if (comma == std::string::npos) break;
        pos = comma + 1u;
    }

    if (parsed.empty()) return false;
    std::sort(parsed.begin(), parsed.end());
    parsed.erase(std::unique(parsed.begin(), parsed.end()), parsed.end());
    out_indices = std::move(parsed);
    return true;
}

std::string format_index_list(const std::vector<uint32_t>& indices) {
    if (indices.empty()) return "";
    std::vector<uint32_t> sorted = indices;
    std::sort(sorted.begin(), sorted.end());
    sorted.erase(std::unique(sorted.begin(), sorted.end()), sorted.end());

    std::string out;
    size_t i = 0;
    while (i < sorted.size()) {
        const uint32_t start = sorted[i];
        uint32_t end = start;
        while (i + 1u < sorted.size() && sorted[i + 1u] == end + 1u) {
            ++i;
            end = sorted[i];
        }
        if (!out.empty()) out.push_back(',');
        char buf[32]{};
        if (end == start) {
            std::snprintf(buf, sizeof(buf), "%u", start);
        } else if (end == start + 1u) {
            std::snprintf(buf, sizeof(buf), "%u,%u", start, end);
        } else {
            std::snprintf(buf, sizeof(buf), "%u-%u", start, end);
        }
        out += buf;
        ++i;
    }
    return out;
}

std::string format_pin_summary(PinMode mode, const std::vector<uint32_t>& indices) {
    if (mode == PinMode::Auto || indices.empty()) {
        return "Auto";
    }
    const std::string list = format_index_list(indices);
    if (mode == PinMode::Cores) {
        return std::string("Cores: ") + list;
    }
    return std::string("Threads: ") + list;
}

void res_preset_dimensions(ResPreset preset, uint32_t& out_w, uint32_t& out_h) {
    switch (preset) {
        case ResPreset::Res1080p: out_w = 1920u;  out_h = 1080u;  break;
        case ResPreset::Res2K:    out_w = 2560u;  out_h = 1440u;  break;
        case ResPreset::Res4K:    out_w = 3840u;  out_h = 2160u;  break;
        case ResPreset::Res8K:    out_w = 7680u;  out_h = 4320u;  break;
        case ResPreset::Res16K:   out_w = 15360u; out_h = 8640u;  break;
        case ResPreset::Res32K:   out_w = 30720u; out_h = 17280u; break;
        case ResPreset::Custom:
        default:
            out_w = std::clamp(out_w, kMinRenderWidth, kMaxRenderWidth);
            out_h = std::clamp(out_h, kMinRenderHeight, kMaxRenderHeight);
            break;
    }
}

uint64_t estimate_framebuffer_bytes(uint32_t width, uint32_t height) {
    return static_cast<uint64_t>(width) * static_cast<uint64_t>(height) * 3ull;
}

void apply_official_preset(BenchRequest& req, const CpuInfo& cpu) {
    auto lock_official_defaults = [&]() {
        req.auto_isa = true;
        req.isa = cpu.best_isa;
        req.bucket_size = 0u;
        req.duration_sec = 0u;
        req.ramp_ms = kDefaultRampMs;
        req.pin_mode = PinMode::Auto;
        req.pinned_indices.clear();
        if (req.thread_mode == ThreadMode::Custom) {
            req.thread_mode = ThreadMode::AllCore;
        }
    };

    switch (req.official_preset) {
        case OfficialPreset::Xtreme4K:
            req.res_preset = ResPreset::Res4K;
            req.cfg.width = 3840u;
            req.cfg.height = 2160u;
            req.cfg.spp = 512u;
            req.cfg.max_bounces = 8u;
            req.cfg.scene_detail = 2u;
            lock_official_defaults();
            break;
        case OfficialPreset::Xtreme8K:
            req.res_preset = ResPreset::Res8K;
            req.cfg.width = 7680u;
            req.cfg.height = 4320u;
            req.cfg.spp = 1024u;
            req.cfg.max_bounces = 8u;
            req.cfg.scene_detail = 2u;
            lock_official_defaults();
            break;
        case OfficialPreset::Xtreme16K:
            req.res_preset = ResPreset::Res16K;
            req.cfg.width = 15360u;
            req.cfg.height = 8640u;
            req.cfg.spp = 2048u;
            req.cfg.max_bounces = 8u;
            req.cfg.scene_detail = 2u;
            lock_official_defaults();
            break;
        case OfficialPreset::Xtreme32K:
            req.res_preset = ResPreset::Res32K;
            req.cfg.width = 30720u;
            req.cfg.height = 17280u;
            req.cfg.spp = 4096u;
            req.cfg.max_bounces = 8u;
            req.cfg.scene_detail = 2u;
            lock_official_defaults();
            break;
        case OfficialPreset::Classic1080p:
            req.res_preset = ResPreset::Res1080p;
            req.cfg.width = 1920u;
            req.cfg.height = 1080u;
            req.cfg.spp = 16u;
            req.cfg.max_bounces = 6u;
            req.cfg.scene_detail = 2u;
            lock_official_defaults();
            break;
        case OfficialPreset::Custom:
        default:
            break;
    }
}

BenchRequest make_default_request(const CpuInfo& cpu) {
    BenchRequest req{};
    req.official_preset = OfficialPreset::Xtreme4K;
    req.thread_mode = ThreadMode::AllCore;
    apply_official_preset(req, cpu);
    req.requested_cores = cpu.physical_cores;
    req.requested_threads = cpu.logical_threads;
    return req;
}

void sanitize_request(BenchRequest& req, const CpuInfo& cpu) {
    const bool has_manual_pin = (req.pin_mode != PinMode::Auto && !req.pinned_indices.empty());
    if (req.official_preset != OfficialPreset::Custom) {
        const PinMode saved_pin_mode = req.pin_mode;
        const std::vector<uint32_t> saved_pins = req.pinned_indices;
        apply_official_preset(req, cpu);
        if (has_manual_pin) {
            req.official_preset = OfficialPreset::Custom;
            req.pin_mode = saved_pin_mode;
            req.pinned_indices = saved_pins;
        }
    } else {
        if (req.res_preset != ResPreset::Custom) {
            res_preset_dimensions(req.res_preset, req.cfg.width, req.cfg.height);
        } else {
            req.cfg.width = std::clamp(req.cfg.width, kMinRenderWidth, kMaxRenderWidth);
            req.cfg.height = std::clamp(req.cfg.height, kMinRenderHeight, kMaxRenderHeight);
        }
        req.cfg.spp = std::clamp(req.cfg.spp, 1u, kMaxBenchSpp);
        req.cfg.max_bounces = std::clamp(req.cfg.max_bounces, 1u, 16u);
        req.cfg.scene_detail = std::clamp(req.cfg.scene_detail, 1u, 4u);
        req.duration_sec = std::min(req.duration_sec, kMaxDurationSec);
        req.ramp_ms = std::min(req.ramp_ms, kMaxRampMs);
        if (req.bucket_size != 0u && !is_valid_bucket_size(req.bucket_size)) {
            req.bucket_size = 0u;
        }
    }

    // Sanitize manual affinity selection if active (always Custom/Unofficial)
    if (req.pin_mode != PinMode::Auto) {
        const size_t limit = (req.pin_mode == PinMode::Cores)
            ? cpu.cores.size()
            : cpu.all_slots.size();
        std::vector<uint32_t> cleaned;
        cleaned.reserve(req.pinned_indices.size());
        for (uint32_t idx : req.pinned_indices) {
            if (static_cast<size_t>(idx) < limit) {
                cleaned.push_back(idx);
            }
        }
        std::sort(cleaned.begin(), cleaned.end());
        cleaned.erase(std::unique(cleaned.begin(), cleaned.end()), cleaned.end());
        req.pinned_indices = std::move(cleaned);

        if (req.pinned_indices.empty()) {
            req.pin_mode = PinMode::Auto;
        } else {
            req.official_preset = OfficialPreset::Custom;
            req.thread_mode = ThreadMode::Custom;
            if (req.pin_mode == PinMode::Cores) {
                uint32_t thread_sum = 0u;
                for (uint32_t ci : req.pinned_indices) {
                    thread_sum += static_cast<uint32_t>(cpu.cores[ci].slots.size());
                }
                req.requested_cores = static_cast<uint32_t>(req.pinned_indices.size());
                req.requested_threads = std::clamp(thread_sum, 1u, kMaxBenchThreads);
            } else {
                // Map logical thread indices (ordered by cpu.cores[c].slots) back to distinct physical cores
                std::set<uint32_t> distinct_cores;
                std::vector<uint32_t> slot_to_core;
                slot_to_core.reserve(cpu.all_slots.size());
                for (uint32_t c = 0u; c < cpu.cores.size(); ++c) {
                    for (size_t s = 0u; s < cpu.cores[c].slots.size(); ++s) {
                        slot_to_core.push_back(c);
                    }
                }
                for (uint32_t ti : req.pinned_indices) {
                    if (ti < slot_to_core.size()) {
                        distinct_cores.insert(slot_to_core[ti]);
                    }
                }
                req.requested_cores = std::max(1u, static_cast<uint32_t>(distinct_cores.size()));
                req.requested_threads = std::clamp(
                    static_cast<uint32_t>(req.pinned_indices.size()), 1u, kMaxBenchThreads);
            }
            return;
        }
    }

    req.pinned_indices.clear();
    const uint32_t max_cores = std::max(1u, cpu.physical_cores);
    switch (req.thread_mode) {
        case ThreadMode::AllCore:
            req.requested_cores = max_cores;
            req.requested_threads = std::clamp(cpu.logical_threads, 1u, kMaxBenchThreads);
            break;
        case ThreadMode::SingleCore:
            req.requested_cores = 1u;
            req.requested_threads = std::max(1u, cpu.single_core_threads);
            break;
        case ThreadMode::SingleThread:
            req.requested_cores = 1u;
            req.requested_threads = 1u;
            break;
        case ThreadMode::Custom:
        default: {
            uint32_t c = (req.requested_cores == 0u) ? max_cores : req.requested_cores;
            req.requested_cores = std::clamp(c, 1u, max_cores);
            uint32_t t = (req.requested_threads == 0u)
                ? hw_threads_in_first_n_cores(cpu, req.requested_cores)
                : req.requested_threads;
            req.requested_threads = std::clamp(t, 1u, kMaxBenchThreads);
            break;
        }
    }
}

IsaPath resolve_isa(const BenchRequest& req, const CpuInfo& cpu) {
    if (req.auto_isa) return cpu.best_isa;
    switch (req.isa) {
        case IsaPath::AVX512: return cpu.has_avx512 ? IsaPath::AVX512 : cpu.best_isa;
        case IsaPath::AVX2:   return cpu.has_avx2   ? IsaPath::AVX2   : cpu.best_isa;
        case IsaPath::SSE42:  return cpu.has_sse42  ? IsaPath::SSE42  : IsaPath::Scalar;
        case IsaPath::SVE:    return cpu.has_sve    ? IsaPath::SVE    : (cpu.has_neon ? IsaPath::NEON : IsaPath::Scalar);
        case IsaPath::NEON:   return cpu.has_neon   ? IsaPath::NEON   : IsaPath::Scalar;
        case IsaPath::Scalar:
        default:              return IsaPath::Scalar;
    }
}

uint32_t resolve_bucket_size(const BenchRequest& req, const CpuInfo& cpu, uint32_t threads_used) {
    if (is_valid_bucket_size(req.bucket_size)) {
        return req.bucket_size;
    }
    auto tile_count_for = [&](uint32_t bkt) -> uint64_t {
        const uint64_t tx = (static_cast<uint64_t>(req.cfg.width) + static_cast<uint64_t>(bkt) - 1ull) / static_cast<uint64_t>(bkt);
        const uint64_t ty = (static_cast<uint64_t>(req.cfg.height) + static_cast<uint64_t>(bkt) - 1ull) / static_cast<uint64_t>(bkt);
        return tx * ty;
    };
    const bool three_tier_hybrid = (cpu.core_tiers >= 3u) || (cpu.l3_less_cores > 0u);
    const uint64_t balance_mult = (three_tier_hybrid && threads_used > 1u) ? 24ull : 16ull;
    const uint64_t min_tiles_for_balance = static_cast<uint64_t>(std::max(1u, threads_used)) * balance_mult;

    // 1. D1 (32 KB L1D LCD) caps auto-bucket at 16x16 (768 B local_rgb vs 3,072 B at 32x32)
    //    so thread-local buffers leave maximum L1D room for the 15 KB scene.
    // 2. Hybrid P/E/LP-E CPUs start at 16x16 (with 24x balance factor on 3-tier hybrids).
    // 3. Many-core servers up to 2,048 cores / 2,048 threads cascade 32 -> 16 -> 8 automatically.
    uint32_t bkt = (req.cfg.scene_detail == 1u || (cpu.is_hybrid && threads_used > 1u)) ? 16u : 32u;
    if (threads_used > 1u && bkt == 32u && tile_count_for(32u) < min_tiles_for_balance) {
        bkt = 16u;
    }
    if (threads_used > 1u && bkt == 16u && tile_count_for(16u) < min_tiles_for_balance) {
        bkt = 8u;
    }
    return bkt;
}

uint32_t compute_score_pts(double primary_mrays_s, uint32_t scene_detail, uint32_t max_bounces) {
    // V2.0 Final Empirical Calibration (base = 500.0, anchored to Official D2 6b = 1.0000x):
    // - Bounce work curve calibrated on D2 (8b = 1.1100x, 10b = 1.1841x) with smooth monotonic
    //   Monte Carlo ray-decay so CLASSIC-1080P and XTREME-4K..32K align on one unified scale.
    // - Strict-LCD cache-tier multipliers calibrated across sustained 4K D1..D4 runs so all 4 tiers
    //   report comparable compute-equivalent pts while preserving raw MRays/s telemetry.
    static constexpr double kEmpiricalBounceScale[16] = {
        0.4200, // 1b (primary only)
        0.6400, // 2b
        0.7700, // 3b
        0.8600, // 4b
        0.9350, // 5b
        1.0000, // 6b (CLASSIC-1080P anchor)
        1.0590, // 7b
        1.1100, // 8b (XTREME-4K..32K measured D2 work ratio)
        1.1500, // 9b
        1.1841, // 10b (measured D2 work ratio)
        1.2110, // 11b
        1.2320, // 12b
        1.2490, // 13b
        1.2620, // 14b
        1.2720, // 15b
        1.2800  // 16b
    };
    static constexpr double kEmpiricalDetailScale[4] = {
        0.5508, // D1 (32 KB L1D LCD, 118 tris)
        1.0000, // D2 (128 KB L2 LCD, 582 tris) [Official Anchor]
        1.3856, // D3 (4 MB L3 LCD, 21,592 tris)
        2.6435  // D4 (>512 MB DRAM spill, 4,481,048 tris)
    };
    if (!std::isfinite(primary_mrays_s) || primary_mrays_s <= 0.0) {
        return 0u;
    }
    const uint32_t d_idx = std::clamp(scene_detail, 1u, 4u) - 1u;
    const uint32_t b_idx = std::clamp(max_bounces, 1u, 16u) - 1u;
    const double detail_scale = kEmpiricalDetailScale[d_idx];
    const double bounce_scale = kEmpiricalBounceScale[b_idx];
    const double scaled = primary_mrays_s * 500.0 * detail_scale * bounce_scale;
    if (!std::isfinite(scaled) || scaled <= 0.0) {
        return 0u;
    }
    if (scaled >= static_cast<double>(0xFFFFFFFFu)) {
        return 0xFFFFFFFFu;
    }
    return static_cast<uint32_t>(std::llround(scaled));
}

BenchResult finalize_bench_result(
    const CpuInfo& cpu,
    const BenchRequest& req,
    IsaPath used_isa,
    uint32_t cores_used,
    uint32_t bucket_size,
    const Scene& scene,
    double scene_gen_ms,
    double bvh_ms,
    const BucketRenderStats& stats,
    const std::vector<uint8_t>& rgb24,
    bool cancelled,
    bool sentinel_ok,
    const std::string& sentinel_sha,
    double sentinel_ms,
    const SpotVerifyStats& spot_stats,
    bool debugger_seen_post,
    uint32_t passes_completed,
    double total_elapsed_ms,
    uint32_t first_pass_pts,
    uint32_t last_pass_pts,
    uint32_t sha_mismatches) {
    BenchResult res{};
    res.official_preset = req.official_preset;
    res.preset_name = official_preset_name(req.official_preset);
    res.preset_code = official_preset_code(req.official_preset);
    res.res_preset_name = res_preset_name(req.res_preset);
    res.pin_mode = req.pin_mode;
    res.pinned_indices = req.pinned_indices;
    res.pin_summary = format_pin_summary(req.pin_mode, req.pinned_indices);
    res.thread_mode_name = (req.pin_mode != PinMode::Auto)
        ? pin_mode_name(req.pin_mode)
        : thread_mode_name(req.thread_mode);
    res.isa_name = isa_path_name(used_isa);
    res.kernel_tag = isa_kernel_tag(used_isa);
    res.width = req.cfg.width;
    res.height = req.cfg.height;
    res.spp = req.cfg.spp;
    res.max_bounces = req.cfg.max_bounces;
    res.scene_detail = req.cfg.scene_detail;
    res.bucket_size = bucket_size;
    res.duration_sec = req.duration_sec;
    res.ramp_ms = req.ramp_ms;
    res.passes_completed = std::max(1u, passes_completed);
    res.sha_mismatches = sha_mismatches;
    res.cores_used = cores_used;
    res.threads_used = stats.threads_used;
    res.pinned_ok = stats.pinned_ok;
    res.numa_nodes_used = stats.numa_nodes_used;
    res.total_buckets = stats.total_buckets;
    res.buckets_done = stats.buckets_done;
    res.triangles = scene.triangles.size();
    res.bvh_nodes = scene.bvh_nodes.size();
    res.framebuffer_mb = static_cast<double>(estimate_framebuffer_bytes(res.width, res.height)) / (1024.0 * 1024.0);
    uint64_t scene_tex_bytes = 0u;
    for (const auto& tx : scene.textures) {
        scene_tex_bytes += static_cast<uint64_t>(tx.rgb.size());
    }
    res.accel_tree_mb = static_cast<double>(stats.accel_tree_bytes) / (1024.0 * 1024.0);
    res.accel_hot_mb = static_cast<double>(stats.accel_hot_bytes) / (1024.0 * 1024.0);
    res.accel_cold_mb = static_cast<double>(stats.accel_cold_bytes) / (1024.0 * 1024.0);
    res.accel_tex_mb = static_cast<double>(scene_tex_bytes) / (1024.0 * 1024.0);
    res.working_set_mb = static_cast<double>(stats.accel_hot_bytes + stats.accel_cold_bytes + scene_tex_bytes) / (1024.0 * 1024.0);
    res.cache_advisory = classify_cache_advisory(
        cpu, cores_used, stats.accel_tree_bytes, stats.accel_hot_bytes,
        stats.accel_cold_bytes + scene_tex_bytes, req.pin_mode, &req.pinned_indices);
    res.scene_gen_ms = scene_gen_ms;
    res.bvh_ms = bvh_ms;
    res.render_ms = stats.render_ms;
    res.total_elapsed_ms = (total_elapsed_ms > 0.0) ? total_elapsed_ms : stats.render_ms;
    res.geometry_hash = scene.geometry_hash;
    res.exe_sha256 = cpu.guard.exe_sha256;
    res.cancelled = cancelled;

    VerificationReport& vr = res.verify;
    vr.sentinel_ok = sentinel_ok;
    vr.sentinel_sha256 = sentinel_sha;
    vr.sentinel_ms = sentinel_ms;
    vr.spot = spot_stats;
    vr.qpc_ms = stats.render_ms;
    vr.tick64_ms = stats.tick64_ms;
    vr.tsc_delta = stats.tsc_delta;
    vr.timer_skew_pct = stats.timer_skew_pct;
    vr.timer_skew_ok = !stats.timer_skew_flagged;
    vr.tiles_complete_ok = stats.all_tiles_completed;
    vr.vm_eligible = !cpu.guard.guest_vm_detected;
    vr.debugger_clean = (!cpu.guard.debugger_detected) && (!debugger_seen_post);

    const uint32_t d_idx = std::clamp(req.cfg.scene_detail, 1u, 4u) - 1u;
    vr.geom_hash_ok = (scene.geometry_hash == kExpectedGeomHash[d_idx]);

    if (cancelled) {
        res.frame_sha256 = "CANCELLED";
        res.result_sha256 = "CANCELLED";
        res.official_status = OfficialStatus::InvalidCorrupted;
        res.status_badge = "CANCELLED";
        res.valid_score = false;
        return res;
    }
    if (stats.render_ms <= 0.0) {
        append_reason(vr.invalid_reason, "TIMER ERROR");
        res.frame_sha256 = "INVALID";
        res.result_sha256 = "INVALID";
        res.official_status = OfficialStatus::InvalidCorrupted;
        res.status_badge = "INVALID RUN - TIMER ERROR";
        res.valid_score = false;
        return res;
    }

    res.frame_sha256 = sha256_hex(rgb24);
    const char* exp_full = expected_full_frame_sha256(
        req.cfg.width, req.cfg.height, req.cfg.spp, req.cfg.max_bounces, req.cfg.scene_detail);
    if (exp_full != nullptr) {
        vr.canonical_frame_checked = true;
        vr.canonical_frame_ok = (res.frame_sha256 == exp_full);
    }

    const bool is_official_cfg =
        (req.official_preset != OfficialPreset::Custom) &&
        (req.pin_mode == PinMode::Auto) &&
        (req.thread_mode == ThreadMode::AllCore ||
         req.thread_mode == ThreadMode::SingleCore ||
         req.thread_mode == ThreadMode::SingleThread) &&
        (req.duration_sec == 0u);

    // Zero-Mercy Integrity Gate
    if (!vr.geom_hash_ok)      append_reason(vr.invalid_reason, "GEOMETRY TAMPERED");
    if (!vr.tiles_complete_ok) append_reason(vr.invalid_reason, "DROPPED/INCOMPLETE TILES");
    if (!vr.sentinel_ok)       append_reason(vr.invalid_reason, "GOLDEN SENTINEL SHA MISMATCH");
    if (!vr.spot.passed)       append_reason(vr.invalid_reason, "SCALAR SPOT-VERIFY CORRUPTION");
    if (vr.canonical_frame_checked && !vr.canonical_frame_ok) {
        append_reason(vr.invalid_reason, "CANONICAL FRAME SHA MISMATCH");
    }
    if (sha_mismatches > 0u)   append_reason(vr.invalid_reason, "MULTI-PASS SHA DRIFT");
    if (!vr.timer_skew_ok)     append_reason(vr.invalid_reason, "QPC/TICK64 TIMER SKEW");
    if (!vr.debugger_clean)    append_reason(vr.invalid_reason, "DEBUGGER ATTACHED");
    if (is_official_cfg && !vr.vm_eligible) {
        append_reason(vr.invalid_reason, "GUEST VM DETECTED");
    }

    const double render_sec = stats.render_ms / 1000.0;
    res.primary_mrays_s = (static_cast<double>(stats.primary_rays) / render_sec) / 1.0e6;
    const uint32_t raw_pts = compute_score_pts(res.primary_mrays_s, req.cfg.scene_detail, req.cfg.max_bounces);

    if (!vr.invalid_reason.empty()) {
        res.valid_score = false;
        res.score_pts = 0u;
        res.official_status = OfficialStatus::InvalidCorrupted;
        res.status_badge = std::string("INVALID RUN - ") + vr.invalid_reason;
    } else {
        res.valid_score = true;
        res.score_pts = raw_pts;
        res.first_pass_pts = (first_pass_pts > 0u) ? first_pass_pts : res.score_pts;
        res.last_pass_pts = (last_pass_pts > 0u) ? last_pass_pts : res.score_pts;
        if (res.first_pass_pts > 0u && res.passes_completed > 1u) {
            res.thermal_droop_pct =
                (static_cast<double>(res.first_pass_pts) - static_cast<double>(res.last_pass_pts)) * 100.0 /
                static_cast<double>(res.first_pass_pts);
        }
        res.official_status = is_official_cfg
            ? OfficialStatus::VerifiedOfficial
            : OfficialStatus::CustomDiagnostic;
        res.status_badge = official_status_label(res.official_status);
    }

    char num_part[192]{};
    std::snprintf(
        num_part, sizeof(num_part),
        "|%ux%u|%u|%u|%u|%uC|%uT|%.3f|%u|%016llx|",
        res.width, res.height, res.spp, res.max_bounces, res.scene_detail,
        res.cores_used, res.threads_used,
        res.render_ms, res.score_pts,
        static_cast<unsigned long long>(res.geometry_hash));
    std::string canonical;
    canonical.reserve(512u + res.pin_summary.size());
    canonical += "ZeoAcinuzPathTracerX|";
    canonical += kBenchVersion;
    canonical += '|';
    canonical += res.preset_code;
    canonical += '|';
    canonical += official_status_label(res.official_status);
    canonical += '|';
    canonical += cpu.brand;
    canonical += '|';
    canonical += res.thread_mode_name;
    canonical += '|';
    canonical += res.pin_summary;
    canonical += '|';
    canonical += res.isa_name;
    canonical += num_part;
    canonical += res.frame_sha256;
    canonical += '|';
    canonical += vr.sentinel_sha256;
    canonical += '|';
    canonical += res.exe_sha256;
    res.result_sha256 = sha256_hex(reinterpret_cast<const uint8_t*>(canonical.data()), canonical.size());
    return res;
}

} // namespace zapt
