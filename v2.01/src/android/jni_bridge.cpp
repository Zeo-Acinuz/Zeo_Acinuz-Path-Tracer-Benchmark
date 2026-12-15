// ============================================================================
// Zeo_Acinuz Path Tracer Benchmark V2.01 - Android ARM64 JNI Bridge (Layer 4)
// Zero third-party dependencies. Uses Layers 0-3 only (strict one-way graph).
// ============================================================================
#include <jni.h>

#include "contracts/sha256.h"
#include "contracts/types.h"
#include "core/bench_config.h"
#include "core/bvh_builder.h"
#include "core/cpu_topology.h"
#include "core/io_export.h"
#include "core/scene_generator.h"
#include "core/thread_scheduler.h"
#include "guard/verify_guard.h"
#include "guard/verify_parity.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <exception>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace zapt::android {
namespace {

inline int64_t steady_now_ns() {
    using namespace std::chrono;
    return duration_cast<nanoseconds>(steady_clock::now().time_since_epoch()).count();
}

std::string jstring_to_std(JNIEnv* env, jstring js) {
    if (env == nullptr || js == nullptr) return {};
    const char* utf = env->GetStringUTFChars(js, nullptr);
    if (utf == nullptr) return {};
    std::string out(utf);
    env->ReleaseStringUTFChars(js, utf);
    return out;
}

jstring std_to_jstring(JNIEnv* env, const std::string& s) {
    return (env != nullptr) ? env->NewStringUTF(s.c_str()) : nullptr;
}

const char* tier_short_name(const CpuInfo& cpu, uint8_t eff_class) {
    if (!cpu.is_hybrid || cpu.core_tiers <= 1u) return "Core";
    uint8_t max_eff = 0u;
    for (const PhysicalCore& c : cpu.cores) {
        if (c.efficiency_class > max_eff) max_eff = c.efficiency_class;
    }
    if (cpu.core_tiers == 2u) {
        return (eff_class == max_eff) ? "Perf" : "Eff";
    }
    if (eff_class == max_eff) return "Prime";
    if (eff_class == 0u) return "Eff";
    return "Perf";
}

uint32_t os_cpu_id(const ThreadSlot& sl) {
    return static_cast<uint32_t>(sl.group) * 64u + static_cast<uint32_t>(sl.number);
}

uint32_t find_ranked_core_for_slot(const CpuInfo& cpu, const ThreadSlot& target) {
    for (uint32_t ci = 0u; ci < cpu.cores.size(); ++ci) {
        for (const ThreadSlot& sl : cpu.cores[ci].slots) {
            if (sl.group == target.group && sl.number == target.number) {
                return ci;
            }
        }
    }
    return 0u;
}

std::string format_core_legend(const CpuInfo& cpu) {
    std::ostringstream os;
    const size_t limit = std::min<size_t>(cpu.cores.size(), 32u);
    for (size_t i = 0u; i < limit; ++i) {
        if (i > 0u) os << " | ";
        const PhysicalCore& c = cpu.cores[i];
        os << "C" << i << "=CPU";
        if (!c.slots.empty()) {
            os << os_cpu_id(c.slots[0]);
        } else {
            os << i;
        }
        if (cpu.is_hybrid) {
            os << "(" << tier_short_name(cpu, c.efficiency_class) << ")";
        }
    }
    if (cpu.cores.size() > limit) {
        os << " | ... (" << cpu.cores.size() << " total)";
    }
    return os.str();
}

std::string format_active_slots_summary(const CpuInfo& cpu, const std::vector<ThreadSlot>& slots) {
    if (slots.empty()) return "None";
    std::vector<uint32_t> ranked_cores;
    std::vector<uint32_t> os_cpus;
    ranked_cores.reserve(slots.size());
    os_cpus.reserve(slots.size());
    for (const ThreadSlot& sl : slots) {
        ranked_cores.push_back(find_ranked_core_for_slot(cpu, sl));
        os_cpus.push_back(os_cpu_id(sl));
    }
    std::vector<uint32_t> uniq_cores = ranked_cores;
    std::sort(uniq_cores.begin(), uniq_cores.end());
    uniq_cores.erase(std::unique(uniq_cores.begin(), uniq_cores.end()), uniq_cores.end());

    std::vector<uint32_t> uniq_os = os_cpus;
    std::sort(uniq_os.begin(), uniq_os.end());
    uniq_os.erase(std::unique(uniq_os.begin(), uniq_os.end()), uniq_os.end());

    std::ostringstream os;
    os << "Ranked C[" << format_index_list(uniq_cores) << "]";
    if (cpu.is_hybrid && !uniq_cores.empty()) {
        uint32_t n_prime = 0u, n_perf = 0u, n_eff = 0u;
        for (uint32_t ci : uniq_cores) {
            if (ci < cpu.cores.size()) {
                const char* t = tier_short_name(cpu, cpu.cores[ci].efficiency_class);
                if (std::strcmp(t, "Prime") == 0) ++n_prime;
                else if (std::strcmp(t, "Perf") == 0) ++n_perf;
                else ++n_eff;
            }
        }
        os << " (";
        bool first = true;
        if (n_prime > 0u) { os << n_prime << "xPrime"; first = false; }
        if (n_perf  > 0u) { if (!first) os << "+"; os << n_perf << "xPerf"; first = false; }
        if (n_eff   > 0u) { if (!first) os << "+"; os << n_eff << "xEff"; }
        os << ")";
    }
    os << " / OS CPU[" << format_index_list(uniq_os) << "]";
    return os.str();
}

struct BridgeState {
    std::mutex init_mutex;
    bool initialized = false;
    CpuInfo cpu{};

    std::mutex worker_mutex;
    std::thread worker;

    std::atomic<bool> running{false};
    std::atomic<int32_t> active_mode{0}; // 0=idle, 1=bench, 2=verify_isa
    std::atomic<bool> cancel_flag{false};
    std::atomic<uint32_t> completed_buckets{0u};
    std::atomic<uint32_t> total_buckets{0u};
    std::atomic<uint32_t> current_pass{1u};
    std::atomic<uint32_t> active_duration_sec{0u};
    std::atomic<uint32_t> live_sha_mismatches{0u};
    std::atomic<int64_t> run_start_ns{0};
    std::atomic<uint32_t> result_seq{0u};

    std::mutex fb_mutex;
    bool fb_ready = false;
    uint32_t fb_w = 0u;
    uint32_t fb_h = 0u;
    uint32_t fb_bucket_size = 32u;
    uint32_t fb_tiles_x = 0u;
    uint32_t fb_tiles_y = 0u;
    std::vector<uint8_t> rgb24;
    std::vector<uint8_t> bucket_states;

    std::mutex result_mutex;
    bool has_result = false;
    BenchResult last_result{};
    std::string status_text = "Idle. Ready to benchmark.";
    std::string result_text;
};

BridgeState& state() {
    static BridgeState s;
    return s;
}

void ensure_initialized() {
    BridgeState& s = state();
    std::lock_guard<std::mutex> lk(s.init_mutex);
    if (!s.initialized) {
        disable_process_power_throttling();
        s.cpu = query_cpu_info();
        s.initialized = true;
    }
}

void set_status(const std::string& msg) {
    BridgeState& s = state();
    std::lock_guard<std::mutex> lk(s.result_mutex);
    s.status_text = msg;
}

BenchRequest build_request_from_args(
    const CpuInfo& cpu,
    int32_t preset_idx, int32_t thread_mode_idx, int32_t isa_idx,
    int32_t detail_level, int32_t width, int32_t height, int32_t spp, int32_t bounces,
    int32_t req_cores, int32_t req_threads, int32_t bucket_size,
    int32_t duration_sec, int32_t ramp_ms, int32_t pin_mode_idx, const std::string& pin_spec,
    bool* out_pin_fallback = nullptr) {

    if (out_pin_fallback != nullptr) *out_pin_fallback = false;
    BenchRequest req = make_default_request(cpu);
    req.official_preset = static_cast<OfficialPreset>(std::clamp(preset_idx, 0, 5));
    req.thread_mode = static_cast<ThreadMode>(std::clamp(thread_mode_idx, 0, 3));

    if (isa_idx < 0) {
        req.auto_isa = true;
        req.isa = cpu.best_isa;
    } else {
        req.auto_isa = false;
        req.isa = static_cast<IsaPath>(std::clamp(isa_idx, 0, 5));
    }

    req.bucket_size = (bucket_size > 0) ? static_cast<uint32_t>(bucket_size) : 0u;
    req.duration_sec = (duration_sec > 0) ? static_cast<uint32_t>(duration_sec) : 0u;
    req.ramp_ms = (ramp_ms >= 0) ? static_cast<uint32_t>(ramp_ms) : kDefaultRampMs;

    if (req.official_preset == OfficialPreset::Custom) {
        req.res_preset = ResPreset::Custom;
        req.cfg.width = (width > 0) ? static_cast<uint32_t>(width) : kMinRenderWidth;
        req.cfg.height = (height > 0) ? static_cast<uint32_t>(height) : kMinRenderHeight;
        req.cfg.spp = (spp > 0) ? static_cast<uint32_t>(spp) : 16u;
        req.cfg.max_bounces = (bounces > 0) ? static_cast<uint32_t>(bounces) : 6u;
        req.cfg.scene_detail = (detail_level >= 1 && detail_level <= 4) ? static_cast<uint32_t>(detail_level) : 2u;
        req.requested_cores = (req_cores > 0) ? static_cast<uint32_t>(req_cores) : cpu.physical_cores;
        req.requested_threads = (req_threads > 0) ? static_cast<uint32_t>(req_threads) : cpu.logical_threads;

        if (pin_mode_idx == 1 || pin_mode_idx == 2) {
            std::vector<uint32_t> parsed;
            if (parse_index_list(pin_spec, parsed)) {
                req.pin_mode = (pin_mode_idx == 1) ? PinMode::Cores : PinMode::Threads;
                req.pinned_indices = std::move(parsed);
                req.thread_mode = ThreadMode::Custom;
            } else {
                // Invalid or empty pin string: fall back cleanly to AllCore and flag warning in preview
                req.pin_mode = PinMode::Auto;
                req.thread_mode = ThreadMode::AllCore;
                if (out_pin_fallback != nullptr) *out_pin_fallback = true;
            }
        }
    } else {
        apply_official_preset(req, cpu);
    }

    const PinMode pre_san_pin = req.pin_mode;
    sanitize_request(req, cpu);
    if (pre_san_pin != PinMode::Auto && req.pin_mode == PinMode::Auto && out_pin_fallback != nullptr) {
        *out_pin_fallback = true;
    }
    return req;
}

std::string format_bench_report(const CpuInfo& cpu, const BenchResult& r) {
    std::ostringstream os;
    char buf[512]{};

    os << "=== " << kBenchName << " " << kBenchVersion << " ===\n";
    os << "Status      : " << r.status_badge << "\n";
    if (!r.verify.invalid_reason.empty()) {
        os << "Reason      : " << r.verify.invalid_reason << "\n";
    }
    os << "Preset      : " << r.preset_name << " (" << r.preset_code << ")\n";
    std::snprintf(buf, sizeof(buf),
        "Score       : %u pts | %.2f MRays/s\n"
        "Render Time : %.2f ms QPC (%.3f s) | Tick64: %.2f ms | Skew: %.2f%%\n",
        r.score_pts, r.primary_mrays_s,
        r.render_ms, r.render_ms / 1000.0, r.verify.tick64_ms, r.verify.timer_skew_pct);
    os << buf;

    if (r.duration_sec > 0u || r.passes_completed > 1u) {
        std::snprintf(buf, sizeof(buf),
            "Soak Mode   : %u passes in %.2f s | P1: %u pts -> Last: %u pts (Droop: %.2f%%) | SHA Drift: %u\n",
            r.passes_completed, r.total_elapsed_ms / 1000.0,
            r.first_pass_pts, r.last_pass_pts, r.thermal_droop_pct, r.sha_mismatches);
        os << buf;
    }

    std::snprintf(buf, sizeof(buf),
        "ISA Kernel  : %s (%s)\n"
        "Resolution  : %ux%u @ %u spp | Detail D%u (%zu tris) | %u bounces | Bucket %ux%u\n"
        "Topology    : %s | %uC / %uT (Pinned %u/%u) | Pin: %s\n"
        "Cache Fit   : %s\n"
        "Working Set : %.2f MB (Tree %.2f | Hot %.2f | Cold %.2f | Tex %.2f | FB %.2f MB)\n"
        "Setup Time  : Scene %.2f ms | BVH %.2f ms | Soft-Ramp %u ms\n",
        r.isa_name.c_str(), r.kernel_tag.c_str(),
        r.width, r.height, r.spp, r.scene_detail, r.triangles, r.max_bounces, r.bucket_size, r.bucket_size,
        r.thread_mode_name.c_str(), r.cores_used, r.threads_used, r.pinned_ok, r.threads_used, r.pin_summary.c_str(),
        r.cache_advisory.c_str(),
        r.working_set_mb, r.accel_tree_mb, r.accel_hot_mb, r.accel_cold_mb, r.accel_tex_mb, r.framebuffer_mb,
        r.scene_gen_ms, r.bvh_ms, r.ramp_ms);
    os << buf;

    std::snprintf(buf, sizeof(buf),
        "Hardware    : %s\n"
        "Environment : %s | Timer: %s\n"
        "Geom FNV-1a : 0x%016llx (%s)\n"
        "Sentinel    : %s (%.2f ms) %.16s...\n"
        "Spot-Verify : %u/%u px (%s, %.2f ms) | Tiles: %u/%u (%s)\n",
        cpu.brand.c_str(),
        cpu.guard.env_summary.c_str(), cpu.guard.timer_source.c_str(),
        static_cast<unsigned long long>(r.geometry_hash), r.verify.geom_hash_ok ? "OK" : "MISMATCH",
        r.verify.sentinel_ok ? "PASS" : "FAIL", r.verify.sentinel_ms, r.verify.sentinel_sha256.c_str(),
        r.verify.spot.pixels_checked - r.verify.spot.pixels_mismatched, r.verify.spot.pixels_checked,
        r.verify.spot.passed ? "0-BYTE DIFF" : "MISMATCH", r.verify.spot.verify_ms,
        r.buckets_done, r.total_buckets, r.verify.tiles_complete_ok ? "COMPLETE" : "INCOMPLETE");
    os << buf;

    os << "Frame SHA   : " << r.frame_sha256 << "\n";
    os << "Result SHA  : " << r.result_sha256 << "\n";
    os << "Engine SHA  : " << r.exe_sha256 << "\n";
    return os.str();
}

bool prepare_framebuffer(BridgeState& s, uint32_t w, uint32_t h, uint32_t bucket_size) {
    const uint64_t fb_bytes = estimate_framebuffer_bytes(w, h);
    const uint32_t tiles_x = (w + bucket_size - 1u) / bucket_size;
    const uint32_t tiles_y = (h + bucket_size - 1u) / bucket_size;
    const uint32_t tot_buckets = tiles_x * tiles_y;
    try {
        std::lock_guard<std::mutex> lk(s.fb_mutex);
        s.fb_ready = false;
        s.rgb24.assign(static_cast<size_t>(fb_bytes), 0u);
        s.bucket_states.assign(tot_buckets, 0u);
        s.fb_w = w;
        s.fb_h = h;
        s.fb_bucket_size = bucket_size;
        s.fb_tiles_x = tiles_x;
        s.fb_tiles_y = tiles_y;
        s.fb_ready = true;
    } catch (...) {
        std::lock_guard<std::mutex> lk(s.fb_mutex);
        s.fb_ready = false;
        s.rgb24.clear();
        s.bucket_states.clear();
        return false;
    }
    s.total_buckets.store(tot_buckets, std::memory_order_release);
    s.completed_buckets.store(0u, std::memory_order_release);
    return true;
}

} // namespace
} // namespace zapt::android

extern "C" {

JNIEXPORT jboolean JNICALL
Java_com_zeoacinuz_pathtracer_NativeEngine_nativeInit(JNIEnv* env, jclass clazz) {
    (void)env;
    (void)clazz;
    zapt::android::ensure_initialized();
    return JNI_TRUE;
}

JNIEXPORT jstring JNICALL
Java_com_zeoacinuz_pathtracer_NativeEngine_nativeGetDeviceSummary(JNIEnv* env, jclass clazz) {
    (void)clazz;
    zapt::android::ensure_initialized();
    const zapt::CpuInfo& c = zapt::android::state().cpu;

    char buf[1024]{};
    std::string isa_list = "Scalar";
    if (c.has_sse42)  isa_list += " | SSE4.2";
    if (c.has_avx2)   isa_list += " | AVX2";
    if (c.has_avx512) isa_list += " | AVX-512";
    if (c.has_neon)   isa_list += " | NEON";
    if (c.has_sve) {
        char sbuf[48]{};
        std::snprintf(sbuf, sizeof(sbuf), " | SVE (%u-bit)", c.sve_vl_bytes * 8u);
        isa_list += sbuf;
    }

    std::snprintf(buf, sizeof(buf),
        "SoC / CPU : %s\n"
        "Topology  : %s\n"
        "ISA Paths : %s [Best: %s]\n"
        "Cache/RAM : L1D %u KB | L2 %u KB | RAM %llu MB (%llu MB avail)\n"
        "Clock/Env : %s | %s\n"
        "Engine SHA: %.24s...",
        c.brand.c_str(),
        c.topology_summary.c_str(),
        isa_list.c_str(), zapt::isa_path_name(c.best_isa),
        c.l1d_kb, c.l2_kb,
        static_cast<unsigned long long>(c.ram_mb),
        static_cast<unsigned long long>(c.avail_ram_mb),
        c.guard.env_summary.c_str(), c.guard.timer_source.c_str(),
        c.guard.exe_sha256.c_str());

    return zapt::android::std_to_jstring(env, buf);
}

JNIEXPORT jstring JNICALL
Java_com_zeoacinuz_pathtracer_NativeEngine_nativeGetCoreLegend(JNIEnv* env, jclass clazz) {
    (void)clazz;
    zapt::android::ensure_initialized();
    return zapt::android::std_to_jstring(env, zapt::android::format_core_legend(zapt::android::state().cpu));
}

JNIEXPORT jstring JNICALL
Java_com_zeoacinuz_pathtracer_NativeEngine_nativePreviewPlan(
    JNIEnv* env, jclass clazz,
    jint presetIdx, jint threadModeIdx, jint isaIdx, jint detailLevel,
    jint width, jint height, jint spp, jint bounces,
    jint reqCores, jint reqThreads, jint bucketSize,
    jint durationSec, jint rampMs, jint pinModeIdx, jstring pinSpec) {
    (void)clazz;
    zapt::android::ensure_initialized();
    const zapt::CpuInfo& cpu = zapt::android::state().cpu;

    const std::string pin_str = zapt::android::jstring_to_std(env, pinSpec);
    bool pin_fallback = false;
    const zapt::BenchRequest req = zapt::android::build_request_from_args(
        cpu, presetIdx, threadModeIdx, isaIdx, detailLevel,
        width, height, spp, bounces, reqCores, reqThreads,
        bucketSize, durationSec, rampMs, pinModeIdx, pin_str, &pin_fallback);

    uint32_t cores_used = 1u;
    const std::vector<zapt::ThreadSlot> slots = zapt::resolve_thread_slots(cpu, req, cores_used);
    const zapt::IsaPath used_isa = zapt::resolve_isa(req, cpu);
    const uint32_t bsize = zapt::resolve_bucket_size(req, cpu, static_cast<uint32_t>(slots.size()));
    const std::string slot_map = zapt::android::format_active_slots_summary(cpu, slots);

    const bool is_official = (req.official_preset != zapt::OfficialPreset::Custom);
    char buf[768]{};
    std::snprintf(buf, sizeof(buf),
        "Mode   : %s (%s)\n"
        "ISA    : %s%s\n"
        "CPUs   : %uC / %uT [%s] -> %s\n"
        "Render : %ux%u @ %u spp | D%u | %u bounces | Bucket %ux%u\n"
        "Soak   : %s | Soft-Ramp: %u ms",
        is_official ? "OFFICIAL [LOCKED]" : "CUSTOM / DIAGNOSTIC",
        zapt::official_preset_code(req.official_preset),
        zapt::isa_path_name(used_isa), req.auto_isa ? " (Auto Best)" : " (Manual Override)",
        cores_used, static_cast<uint32_t>(slots.size()),
        zapt::thread_mode_name(req.thread_mode),
        slot_map.c_str(),
        req.cfg.width, req.cfg.height, req.cfg.spp, req.cfg.scene_detail, req.cfg.max_bounces,
        bsize, bsize,
        (req.duration_sec > 0u) ? (std::to_string(req.duration_sec) + "s continuous").c_str() : "Single Pass",
        req.ramp_ms);

    std::string out(buf);
    if (pin_fallback) {
        out += "\nNote   : Pin indices empty or out of range (0.." +
               std::to_string(cpu.physical_cores > 0u ? cpu.physical_cores - 1u : 0u) +
               ") -> fell back to All-Core.";
    }
    return zapt::android::std_to_jstring(env, out);
}

JNIEXPORT jintArray JNICALL
Java_com_zeoacinuz_pathtracer_NativeEngine_nativeGetCaps(JNIEnv* env, jclass clazz) {
    (void)clazz;
    zapt::android::ensure_initialized();
    const zapt::CpuInfo& c = zapt::android::state().cpu;

    jint caps[12]{};
    caps[0]  = static_cast<jint>(c.physical_cores);
    caps[1]  = static_cast<jint>(c.logical_threads);
    caps[2]  = static_cast<jint>(c.single_core_threads);
    caps[3]  = static_cast<jint>(c.core_tiers);
    caps[4]  = c.has_neon ? 1 : 0;
    caps[5]  = c.has_sve ? 1 : 0;
    caps[6]  = static_cast<jint>(c.sve_vl_bytes);
    caps[7]  = static_cast<jint>(c.best_isa);
    caps[8]  = static_cast<jint>(std::min<uint64_t>(c.ram_mb, 2000000000ull));
    caps[9]  = static_cast<jint>(std::min<uint64_t>(c.avail_ram_mb, 2000000000ull));
    caps[10] = c.is_hybrid ? 1 : 0;
    caps[11] = static_cast<jint>(c.l3_less_cores);

    jintArray arr = env->NewIntArray(12);
    if (arr != nullptr) env->SetIntArrayRegion(arr, 0, 12, caps);
    return arr;
}

JNIEXPORT jstring JNICALL
Java_com_zeoacinuz_pathtracer_NativeEngine_nativeRunSentinel(JNIEnv* env, jclass clazz, jint isaIdx) {
    (void)clazz;
    zapt::android::ensure_initialized();
    const zapt::CpuInfo& cpu = zapt::android::state().cpu;
    zapt::IsaPath isa = cpu.best_isa;
    if (isaIdx >= 0 && isaIdx <= 5) isa = static_cast<zapt::IsaPath>(isaIdx);
    std::string sha;
    double ms = 0.0;
    const bool ok = zapt::run_golden_sentinel(isa, sha, ms);
    char buf[256]{};
    std::snprintf(buf, sizeof(buf), "%s|%s|%.2f|%s",
        ok ? "PASS" : "FAIL", zapt::isa_path_name(isa), ms, sha.c_str());
    return zapt::android::std_to_jstring(env, buf);
}

JNIEXPORT jboolean JNICALL
Java_com_zeoacinuz_pathtracer_NativeEngine_nativeStartBenchmark(
    JNIEnv* env, jclass clazz,
    jint presetIdx, jint threadModeIdx, jint isaIdx, jint detailLevel,
    jint width, jint height, jint spp, jint bounces,
    jint reqCores, jint reqThreads, jint bucketSize,
    jint durationSec, jint rampMs, jint pinModeIdx, jstring pinSpec) {
    (void)clazz;
    zapt::android::ensure_initialized();
    zapt::android::BridgeState& s = zapt::android::state();
    const std::string pin_str = zapt::android::jstring_to_std(env, pinSpec);
    std::lock_guard<std::mutex> wlk(s.worker_mutex);
    if (s.running.load(std::memory_order_acquire)) return JNI_FALSE;
    if (s.worker.joinable()) s.worker.join();

    const zapt::BenchRequest req = zapt::android::build_request_from_args(
        s.cpu, presetIdx, threadModeIdx, isaIdx, detailLevel,
        width, height, spp, bounces, reqCores, reqThreads,
        bucketSize, durationSec, rampMs, pinModeIdx, pin_str);

    uint32_t cores_used = 1u;
    std::vector<zapt::ThreadSlot> slots = zapt::resolve_thread_slots(s.cpu, req, cores_used);
    const zapt::IsaPath used_isa = zapt::resolve_isa(req, s.cpu);
    const uint32_t bsize = zapt::resolve_bucket_size(req, s.cpu, static_cast<uint32_t>(slots.size()));
    const std::string active_slot_desc = zapt::android::format_active_slots_summary(s.cpu, slots);

    if (!zapt::android::prepare_framebuffer(s, req.cfg.width, req.cfg.height, bsize)) {
        zapt::android::set_status("OOM: Failed to allocate framebuffer memory.");
        return JNI_FALSE;
    }

    s.cancel_flag.store(false, std::memory_order_release);
    s.current_pass.store(1u, std::memory_order_release);
    s.active_duration_sec.store(req.duration_sec, std::memory_order_release);
    s.live_sha_mismatches.store(0u, std::memory_order_release);
    s.active_mode.store(1, std::memory_order_release);
    s.run_start_ns.store(zapt::android::steady_now_ns(), std::memory_order_release);
    s.running.store(true, std::memory_order_release);

    {
        char st[220]{};
        std::snprintf(st, sizeof(st), "Sentinel + D%u SAH BVH (%s | %uC/%uT)...",
                      req.cfg.scene_detail, zapt::isa_path_name(used_isa),
                      cores_used, static_cast<uint32_t>(slots.size()));
        zapt::android::set_status(st);
    }

    try {
      s.worker = std::thread([&s, req, used_isa, cores_used, bsize, active_slot_desc, slots = std::move(slots)]() {
      try {
        std::string sentinel_sha;
        double sentinel_ms = 0.0;
        bool sentinel_ok = false;
        double gen_ms = 0.0;
        double bvh_ms = 0.0;
        zapt::Scene scene{};

        if (!s.cancel_flag.load(std::memory_order_acquire))
            sentinel_ok = zapt::run_golden_sentinel(used_isa, sentinel_sha, sentinel_ms);
        if (!s.cancel_flag.load(std::memory_order_acquire))
            scene = zapt::generate_benchmark_geometry(req.cfg.scene_detail, gen_ms);
        if (!s.cancel_flag.load(std::memory_order_acquire))
            zapt::build_scene_bvh(scene, bvh_ms);

        s.run_start_ns.store(zapt::android::steady_now_ns(), std::memory_order_release);
        if (!s.cancel_flag.load(std::memory_order_acquire)) {
            char st[256]{};
            std::snprintf(st, sizeof(st), "Rendering %ux%u @ %u spp | %s | %uC/%uT (%s)...",
                          req.cfg.width, req.cfg.height, req.cfg.spp,
                          zapt::isa_path_name(used_isa), cores_used,
                          static_cast<uint32_t>(slots.size()), active_slot_desc.c_str());
            zapt::android::set_status(st);
        }

        uint32_t first_pts = 0u, last_pts = 0u;
        zapt::SoakRenderResult soak{};
        bool cancelled = s.cancel_flag.load(std::memory_order_acquire);

        if (!cancelled) {
            soak = zapt::render_soak_mt(
                scene, req.cfg, used_isa, slots, s.rgb24,
                req.duration_sec, req.ramp_ms,
                &s.completed_buckets, &s.bucket_states, &s.cancel_flag, bsize,
                &s.current_pass, &s.live_sha_mismatches,
                [&](uint32_t pass_idx, const zapt::BucketRenderStats& pst, double, uint32_t) {
                    const double pass_mrays = (pst.render_ms > 0.0)
                        ? (static_cast<double>(pst.primary_rays) / (pst.render_ms / 1000.0)) / 1.0e6
                        : 0.0;
                    const uint32_t pass_pts = zapt::compute_score_pts(
                        pass_mrays, req.cfg.scene_detail, req.cfg.max_bounces);
                    if (pass_idx == 1u) first_pts = pass_pts;
                    last_pts = pass_pts;
                });
            cancelled = soak.cancelled || s.cancel_flag.load(std::memory_order_acquire);
        }

        if (first_pts == 0u && soak.first_pass_ms > 0.0) {
            const double mr1 = (static_cast<double>(soak.agg_stats.primary_rays) / (soak.first_pass_ms / 1000.0)) / 1.0e6;
            first_pts = zapt::compute_score_pts(mr1, req.cfg.scene_detail, req.cfg.max_bounces);
        }
        if (last_pts == 0u && soak.last_pass_ms > 0.0) {
            const double mrn = (static_cast<double>(soak.agg_stats.primary_rays) / (soak.last_pass_ms / 1000.0)) / 1.0e6;
            last_pts = zapt::compute_score_pts(mrn, req.cfg.scene_detail, req.cfg.max_bounces);
        }

        zapt::SpotVerifyStats spot{};
        bool dbg_post = false;
        if (!cancelled) {
            zapt::android::set_status("Verifying 64-px Scalar Spot-Check + SHA-256...");
            spot = zapt::spot_verify_framebuffer(scene, req.cfg, s.rgb24, 8u);
            dbg_post = zapt::check_debugger_live();
        }

        zapt::BenchResult res = zapt::finalize_bench_result(
            s.cpu, req, used_isa, cores_used, bsize, scene, gen_ms, bvh_ms, soak.agg_stats,
            s.rgb24, cancelled, sentinel_ok, sentinel_sha, sentinel_ms, spot, dbg_post,
            std::max(1u, soak.passes_completed), soak.total_wall_ms, first_pts, last_pts,
            soak.sha_mismatches);

        std::string report = zapt::android::format_bench_report(s.cpu, res);
        report += "Active CPUs : " + active_slot_desc + "\n";
        {
            std::lock_guard<std::mutex> lk(s.result_mutex);
            s.last_result = std::move(res);
            s.has_result = true;
            s.result_text = report;
            if (cancelled) {
                s.status_text = "Render cancelled.";
            } else if (!s.last_result.valid_score) {
                s.status_text = s.last_result.status_badge;
            } else {
                char st[256]{};
                std::snprintf(st, sizeof(st),
                    "%s | %s | %uC/%uT | %u pts | %.2f MRays/s | %.2f s | Spot %u/%u | SHA %.10s...",
                    s.last_result.status_badge.c_str(), s.last_result.isa_name.c_str(),
                    s.last_result.cores_used, s.last_result.threads_used,
                    s.last_result.score_pts, s.last_result.primary_mrays_s,
                    s.last_result.render_ms / 1000.0,
                    s.last_result.verify.spot.pixels_checked - s.last_result.verify.spot.pixels_mismatched,
                    s.last_result.verify.spot.pixels_checked, s.last_result.frame_sha256.c_str());
                s.status_text = st;
            }
        }
      } catch (const std::exception& e) {
        std::lock_guard<std::mutex> lk(s.result_mutex);
        s.last_result = zapt::BenchResult{};
        s.last_result.cancelled = true;
        s.has_result = false;
        s.status_text = std::string("Engine Error / Out of Memory: ") + e.what();
        s.result_text = s.status_text + "\nClose background apps or select a lower Detail/Resolution preset.\n";
      } catch (...) {
        std::lock_guard<std::mutex> lk(s.result_mutex);
        s.last_result = zapt::BenchResult{};
        s.last_result.cancelled = true;
        s.has_result = false;
        s.status_text = "Engine Error / Out of Memory (allocation failed).";
        s.result_text = s.status_text + "\nClose background apps or select a lower Detail/Resolution preset.\n";
      }
      s.result_seq.fetch_add(1u, std::memory_order_acq_rel);
      s.active_mode.store(0, std::memory_order_release);
      s.running.store(false, std::memory_order_release);
    });
    } catch (...) {
        {
            std::lock_guard<std::mutex> lk(s.result_mutex);
            s.last_result = zapt::BenchResult{};
            s.last_result.cancelled = true;
            s.has_result = false;
            s.status_text = "Engine Error: Failed to spawn benchmark worker thread.";
        }
        s.active_mode.store(0, std::memory_order_release);
        s.running.store(false, std::memory_order_release);
        return JNI_FALSE;
    }
    return JNI_TRUE;
}

JNIEXPORT jboolean JNICALL
Java_com_zeoacinuz_pathtracer_NativeEngine_nativeStartVerifyIsa(
    JNIEnv* env, jclass clazz,
    jint presetIdx, jint threadModeIdx, jint detailLevel,
    jint width, jint height, jint spp, jint bounces,
    jint reqCores, jint reqThreads, jint bucketSize,
    jint pinModeIdx, jstring pinSpec) {
    (void)clazz;
    zapt::android::ensure_initialized();
    zapt::android::BridgeState& s = zapt::android::state();
    const std::string pin_str = zapt::android::jstring_to_std(env, pinSpec);
    std::lock_guard<std::mutex> wlk(s.worker_mutex);
    if (s.running.load(std::memory_order_acquire)) return JNI_FALSE;
    if (s.worker.joinable()) s.worker.join();

    zapt::BenchRequest req = zapt::android::build_request_from_args(
        s.cpu, presetIdx, threadModeIdx, -1, detailLevel,
        width, height, spp, bounces, reqCores, reqThreads,
        bucketSize, 0, 0, pinModeIdx, pin_str);
    req.duration_sec = 0u;

    uint32_t cores_used = 1u;
    std::vector<zapt::ThreadSlot> slots = zapt::resolve_thread_slots(s.cpu, req, cores_used);
    const uint32_t bsize = zapt::resolve_bucket_size(req, s.cpu, static_cast<uint32_t>(slots.size()));
    const std::string active_slot_desc = zapt::android::format_active_slots_summary(s.cpu, slots);

    if (!zapt::android::prepare_framebuffer(s, req.cfg.width, req.cfg.height, bsize)) {
        zapt::android::set_status("OOM: Failed to allocate framebuffer memory.");
        return JNI_FALSE;
    }

    s.cancel_flag.store(false, std::memory_order_release);
    s.current_pass.store(1u, std::memory_order_release);
    s.active_duration_sec.store(0u, std::memory_order_release);
    s.live_sha_mismatches.store(0u, std::memory_order_release);
    s.active_mode.store(2, std::memory_order_release);
    s.run_start_ns.store(zapt::android::steady_now_ns(), std::memory_order_release);
    s.running.store(true, std::memory_order_release);
    zapt::android::set_status("Building scene for Multi-ISA Parity Suite...");

    try {
      s.worker = std::thread([&s, req, cores_used, bsize, active_slot_desc, slots = std::move(slots)]() {
      try {
        double gen_ms = 0.0, bvh_ms = 0.0;
        zapt::Scene scene = zapt::generate_benchmark_geometry(req.cfg.scene_detail, gen_ms);
        if (!s.cancel_flag.load(std::memory_order_acquire)) zapt::build_scene_bvh(scene, bvh_ms);

        std::vector<zapt::IsaPath> paths;
        paths.push_back(zapt::IsaPath::Scalar);
        if (s.cpu.has_sse42)  paths.push_back(zapt::IsaPath::SSE42);
        if (s.cpu.has_avx2)   paths.push_back(zapt::IsaPath::AVX2);
        if (s.cpu.has_avx512) paths.push_back(zapt::IsaPath::AVX512);
        if (s.cpu.has_neon)   paths.push_back(zapt::IsaPath::NEON);
        if (s.cpu.has_sve)    paths.push_back(zapt::IsaPath::SVE);

        std::ostringstream os;
        os << "=== Multi-ISA 0-Byte Parity Suite ===\n";
        os << "Preset : " << zapt::official_preset_name(req.official_preset)
           << " (" << req.cfg.width << "x" << req.cfg.height
           << " @ " << req.cfg.spp << " spp, D" << req.cfg.scene_detail
           << ", " << req.cfg.max_bounces << "b)\n";
        os << "Device : " << s.cpu.brand << " (" << cores_used << "C/" << slots.size() << "T)\n";
        os << "CPUs   : " << active_slot_desc << "\n\n";

        std::string ref_sha;
        double scalar_ms = 0.0;
        bool all_passed = true;
        bool cancelled = s.cancel_flag.load(std::memory_order_acquire);
        zapt::BenchResult last_res{};
        bool have_any = false;

        for (size_t idx = 0u; idx < paths.size() && !cancelled; ++idx) {
            const zapt::IsaPath isa = paths[idx];
            s.current_pass.store(static_cast<uint32_t>(idx + 1u), std::memory_order_release);
            s.completed_buckets.store(0u, std::memory_order_release);
            {
                char st[220]{};
                std::snprintf(st, sizeof(st), "Parity [%zu/%zu]: Testing %s (%uC/%uT)...",
                              idx + 1u, paths.size(), zapt::isa_path_name(isa),
                              cores_used, static_cast<uint32_t>(slots.size()));
                zapt::android::set_status(st);
            }

            std::string sent_sha;
            double sent_ms = 0.0;
            const bool sent_ok = zapt::run_golden_sentinel(isa, sent_sha, sent_ms);
            if (s.cancel_flag.load(std::memory_order_acquire)) { cancelled = true; break; }

            const zapt::BucketRenderStats st = zapt::render_tiled_mt(
                scene, req.cfg, isa, slots, s.rgb24,
                &s.completed_buckets, &s.bucket_states, &s.cancel_flag, bsize);
            if (s.cancel_flag.load(std::memory_order_acquire)) { cancelled = true; break; }

            const zapt::SpotVerifyStats spot = zapt::spot_verify_framebuffer(scene, req.cfg, s.rgb24, 8u);
            const bool dbg_post = zapt::check_debugger_live();
            zapt::BenchResult res = zapt::finalize_bench_result(
                s.cpu, req, isa, cores_used, bsize, scene, gen_ms, bvh_ms, st, s.rgb24, false,
                sent_ok, sent_sha, sent_ms, spot, dbg_post);

            if (isa == zapt::IsaPath::Scalar) {
                ref_sha = res.frame_sha256;
                scalar_ms = res.render_ms;
            }
            const bool sha_match = (res.frame_sha256 == ref_sha);
            const bool ok = sha_match && sent_ok && spot.passed && st.all_tiles_completed;
            if (!ok) all_passed = false;
            const double sp = (res.render_ms > 0.0 && scalar_ms > 0.0) ? (scalar_ms / res.render_ms) : 0.0;

            char line[256]{};
            std::snprintf(line, sizeof(line),
                "%-7s | %8.2f ms | %4.2fx | %5u pts | %5.2f MR/s | Sent:%s | Spot:%u/%u | %s\n",
                zapt::isa_path_name(isa), res.render_ms, sp, res.score_pts, res.primary_mrays_s,
                sent_ok ? "OK" : "FAIL",
                spot.pixels_checked - spot.pixels_mismatched, spot.pixels_checked,
                sha_match ? "SHA-MATCH" : "SHA-DIFF");
            os << line;
            last_res = std::move(res);
            have_any = true;
        }

        if (cancelled) {
            os << "\n[CANCELLED BY USER]\n";
        } else {
            os << "\nReference SHA-256 : " << ref_sha << "\n";
            const char* expected = zapt::expected_full_frame_sha256(
                req.cfg.width, req.cfg.height, req.cfg.spp, req.cfg.max_bounces, req.cfg.scene_detail);
            if (expected != nullptr) {
                const bool golden_ok = (ref_sha == expected);
                if (!golden_ok) all_passed = false;
                os << "Canonical Golden  : " << (golden_ok ? "EXACT 0-BYTE MATCH" : "MISMATCH") << "\n";
            }
            os << "Parity Verdict    : " << (all_passed ? "ALL ISA PATHS PASS (0-BYTE PARITY)" : "FAILED") << "\n";
            os << "Engine SHA-256    : " << s.cpu.guard.exe_sha256 << "\n";
        }

        {
            std::lock_guard<std::mutex> lk(s.result_mutex);
            if (cancelled) {
                s.last_result = zapt::BenchResult{};
                s.last_result.cancelled = true;
                s.has_result = false;
            } else if (have_any) {
                s.last_result = std::move(last_res);
                s.has_result = true;
            } else {
                s.last_result = zapt::BenchResult{};
                s.last_result.cancelled = true;
                s.has_result = false;
            }
            s.result_text = os.str();
            s.status_text = cancelled ? "ISA Parity Suite cancelled."
                : (all_passed ? "ISA PARITY PASS: 0-byte SHA-256 match across all ISAs."
                              : "ISA PARITY FAILED: Check report details.");
        }
      } catch (const std::exception& e) {
        std::lock_guard<std::mutex> lk(s.result_mutex);
        s.last_result = zapt::BenchResult{};
        s.last_result.cancelled = true;
        s.has_result = false;
        s.status_text = std::string("ISA Parity Error / Out of Memory: ") + e.what();
        s.result_text = s.status_text + "\nClose background apps or select a lower Detail/Resolution preset.\n";
      } catch (...) {
        std::lock_guard<std::mutex> lk(s.result_mutex);
        s.last_result = zapt::BenchResult{};
        s.last_result.cancelled = true;
        s.has_result = false;
        s.status_text = "ISA Parity Error / Out of Memory (allocation failed).";
        s.result_text = s.status_text + "\nClose background apps or select a lower Detail/Resolution preset.\n";
      }
      s.result_seq.fetch_add(1u, std::memory_order_acq_rel);
      s.active_mode.store(0, std::memory_order_release);
      s.running.store(false, std::memory_order_release);
    });
    } catch (...) {
        {
            std::lock_guard<std::mutex> lk(s.result_mutex);
            s.last_result = zapt::BenchResult{};
            s.last_result.cancelled = true;
            s.has_result = false;
            s.status_text = "ISA Parity Error: Failed to spawn worker thread.";
        }
        s.active_mode.store(0, std::memory_order_release);
        s.running.store(false, std::memory_order_release);
        return JNI_FALSE;
    }
    return JNI_TRUE;
}

JNIEXPORT void JNICALL
Java_com_zeoacinuz_pathtracer_NativeEngine_nativeCancel(JNIEnv* env, jclass clazz) {
    (void)env;
    (void)clazz;
    zapt::android::BridgeState& s = zapt::android::state();
    if (s.running.load(std::memory_order_acquire)) {
        s.cancel_flag.store(true, std::memory_order_release);
        zapt::android::set_status("Cancelling active worker threads...");
    }
}

JNIEXPORT jstring JNICALL
Java_com_zeoacinuz_pathtracer_NativeEngine_nativePollProgress(
    JNIEnv* env, jclass clazz, jintArray outInts, jdoubleArray outDoubles) {
    (void)clazz;
    zapt::android::BridgeState& s = zapt::android::state();

    jint iv[12]{};
    jdouble dv[4]{};

    const bool is_running = s.running.load(std::memory_order_acquire);
    iv[0] = is_running ? 1 : 0;
    iv[1] = s.active_mode.load(std::memory_order_acquire);
    iv[2] = static_cast<jint>(s.completed_buckets.load(std::memory_order_relaxed));
    iv[3] = static_cast<jint>(s.total_buckets.load(std::memory_order_relaxed));
    iv[4] = static_cast<jint>(s.current_pass.load(std::memory_order_relaxed));
    iv[5] = static_cast<jint>(s.active_duration_sec.load(std::memory_order_relaxed));
    iv[6] = static_cast<jint>(s.live_sha_mismatches.load(std::memory_order_relaxed));

    {
        std::lock_guard<std::mutex> flk(s.fb_mutex);
        iv[7] = static_cast<jint>(s.fb_w);
        iv[8] = static_cast<jint>(s.fb_h);
    }

    std::string status_copy;
    {
        std::lock_guard<std::mutex> rlk(s.result_mutex);
        iv[9] = s.has_result ? 1 : 0;
        iv[10] = (s.has_result && s.last_result.valid_score) ? 1 : 0;
        status_copy = s.status_text;
        if (s.has_result) {
            dv[1] = static_cast<jdouble>(s.last_result.score_pts);
            dv[2] = s.last_result.primary_mrays_s;
            dv[3] = s.last_result.render_ms;
        }
    }
    iv[11] = static_cast<jint>(s.result_seq.load(std::memory_order_acquire));

    if (is_running) {
        const int64_t t0 = s.run_start_ns.load(std::memory_order_acquire);
        const int64_t dt = std::max<int64_t>(0, zapt::android::steady_now_ns() - t0);
        dv[0] = static_cast<jdouble>(dt) / 1.0e9;
    } else if (iv[9] != 0) {
        dv[0] = dv[3] / 1000.0;
    }

    if (outInts != nullptr && env->GetArrayLength(outInts) >= 12) env->SetIntArrayRegion(outInts, 0, 12, iv);
    if (outDoubles != nullptr && env->GetArrayLength(outDoubles) >= 4) env->SetDoubleArrayRegion(outDoubles, 0, 4, dv);
    return zapt::android::std_to_jstring(env, status_copy);
}

JNIEXPORT jboolean JNICALL
Java_com_zeoacinuz_pathtracer_NativeEngine_nativeCopyPreviewArgb(
    JNIEnv* env, jclass clazz, jintArray dstArgb, jint dstW, jint dstH) {
    (void)clazz;
    if (dstArgb == nullptr || dstW <= 0 || dstH <= 0) return JNI_FALSE;
    const int64_t need64 = static_cast<int64_t>(dstW) * static_cast<int64_t>(dstH);
    if (need64 <= 0 || need64 > 0x7FFFFFFFll) return JNI_FALSE;
    const jsize need = static_cast<jsize>(need64);
    if (env->GetArrayLength(dstArgb) < need) return JNI_FALSE;

    zapt::android::BridgeState& s = zapt::android::state();
    std::vector<jint> staging;
    try {
        staging.resize(static_cast<size_t>(need));
    } catch (...) {
        return JNI_FALSE;
    }
    {
        std::lock_guard<std::mutex> flk(s.fb_mutex);
        if (!s.fb_ready || s.fb_w == 0u || s.fb_h == 0u ||
            s.rgb24.size() < static_cast<size_t>(s.fb_w) * static_cast<size_t>(s.fb_h) * 3u) {
            return JNI_FALSE;
        }
        const uint32_t src_w = s.fb_w, src_h = s.fb_h;
        const uint32_t dw = static_cast<uint32_t>(dstW), dh = static_cast<uint32_t>(dstH);
        const uint8_t* src = s.rgb24.data();

        for (uint32_t y = 0u; y < dh; ++y) {
            const uint32_t sy = static_cast<uint32_t>((static_cast<uint64_t>(y) * src_h) / dh);
            const size_t row_off = static_cast<size_t>(sy) * static_cast<size_t>(src_w) * 3u;
            jint* dst_row = staging.data() + static_cast<size_t>(y) * dw;
            for (uint32_t x = 0u; x < dw; ++x) {
                const uint32_t sx = static_cast<uint32_t>((static_cast<uint64_t>(x) * src_w) / dw);
                const size_t idx = row_off + static_cast<size_t>(sx) * 3u;
                dst_row[x] = static_cast<jint>(0xFF000000u |
                    (static_cast<uint32_t>(src[idx + 0u]) << 16u) |
                    (static_cast<uint32_t>(src[idx + 1u]) << 8u) |
                    static_cast<uint32_t>(src[idx + 2u]));
            }
        }

        if (s.running.load(std::memory_order_relaxed) &&
            s.fb_tiles_x > 0u && s.fb_tiles_y > 0u && s.fb_bucket_size > 0u) {
            const uint32_t total = static_cast<uint32_t>(s.bucket_states.size());
            constexpr jint kActiveOutline = static_cast<jint>(0xFFF2BA3Eu);
            for (uint32_t ti = 0u; ti < total; ++ti) {
                if (__atomic_load_n(&s.bucket_states[ti], __ATOMIC_RELAXED) != 1u) continue;
                const uint32_t tx = ti % s.fb_tiles_x;
                const uint32_t ty = ti / s.fb_tiles_x;
                const uint32_t x0 = static_cast<uint32_t>((static_cast<uint64_t>(tx) * s.fb_bucket_size * dw) / src_w);
                const uint32_t y0 = static_cast<uint32_t>((static_cast<uint64_t>(ty) * s.fb_bucket_size * dh) / src_h);
                const uint32_t x1 = std::min(dw - 1u, static_cast<uint32_t>((static_cast<uint64_t>((tx + 1u) * s.fb_bucket_size) * dw) / src_w));
                const uint32_t y1 = std::min(dh - 1u, static_cast<uint32_t>((static_cast<uint64_t>((ty + 1u) * s.fb_bucket_size) * dh) / src_h));
                for (uint32_t x = x0; x <= x1; ++x) {
                    staging[static_cast<size_t>(y0) * dw + x] = kActiveOutline;
                    staging[static_cast<size_t>(y1) * dw + x] = kActiveOutline;
                }
                for (uint32_t y = y0; y <= y1; ++y) {
                    staging[static_cast<size_t>(y) * dw + x0] = kActiveOutline;
                    staging[static_cast<size_t>(y) * dw + x1] = kActiveOutline;
                }
            }
        }
    }

    env->SetIntArrayRegion(dstArgb, 0, need, staging.data());
    return JNI_TRUE;
}

JNIEXPORT jstring JNICALL
Java_com_zeoacinuz_pathtracer_NativeEngine_nativeGetResultText(JNIEnv* env, jclass clazz) {
    (void)clazz;
    zapt::android::BridgeState& s = zapt::android::state();
    std::lock_guard<std::mutex> lk(s.result_mutex);
    return zapt::android::std_to_jstring(env, s.result_text);
}

JNIEXPORT jboolean JNICALL
Java_com_zeoacinuz_pathtracer_NativeEngine_nativeExportJson(JNIEnv* env, jclass clazz, jstring path) {
    (void)clazz;
    zapt::android::BridgeState& s = zapt::android::state();
    if (s.running.load(std::memory_order_acquire)) return JNI_FALSE;
    const std::string out_path = zapt::android::jstring_to_std(env, path);
    if (out_path.empty()) return JNI_FALSE;
    std::lock_guard<std::mutex> lk(s.result_mutex);
    if (!s.has_result || s.last_result.cancelled) return JNI_FALSE;
    return zapt::write_result_json(out_path, s.cpu, s.last_result) ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jboolean JNICALL
Java_com_zeoacinuz_pathtracer_NativeEngine_nativeExportBmp(JNIEnv* env, jclass clazz, jstring path) {
    (void)clazz;
    zapt::android::BridgeState& s = zapt::android::state();
    if (s.running.load(std::memory_order_acquire)) return JNI_FALSE;
    const std::string out_path = zapt::android::jstring_to_std(env, path);
    if (out_path.empty()) return JNI_FALSE;
    {
        std::lock_guard<std::mutex> rlk(s.result_mutex);
        if (!s.has_result || s.last_result.cancelled) return JNI_FALSE;
    }
    std::lock_guard<std::mutex> flk(s.fb_mutex);
    if (!s.fb_ready || s.fb_w == 0u || s.fb_h == 0u) return JNI_FALSE;
    return zapt::write_bmp24(out_path, s.fb_w, s.fb_h, s.rgb24) ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT void JNICALL
Java_com_zeoacinuz_pathtracer_NativeEngine_nativeShutdown(JNIEnv* env, jclass clazz) {
    (void)env;
    (void)clazz;
    zapt::android::BridgeState& s = zapt::android::state();
    s.cancel_flag.store(true, std::memory_order_release);
    std::lock_guard<std::mutex> wlk(s.worker_mutex);
    if (s.worker.joinable()) s.worker.join();
}

} // extern "C"
