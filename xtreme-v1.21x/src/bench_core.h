#pragma once
#include "buckets.h"
#include "verify_guard.h"
#include <cstdint>
#include <string>
#include <vector>

namespace zapt {

constexpr const char* kBenchName    = "Zeo_Acinuz Path Tracer Benchmark";
constexpr const char* kBenchVersion = "V1.21X";
constexpr uint32_t kMinRenderWidth  = 1920u;
constexpr uint32_t kMinRenderHeight = 1080u;
constexpr uint32_t kMaxRenderWidth  = 30720u; // 32K (16:9)
constexpr uint32_t kMaxRenderHeight = 17280u;
constexpr uint32_t kMaxBenchThreads = 2048u;

enum class OfficialPreset : uint8_t {
    Xtreme4K      = 0, // DEFAULT: 4K (3840x2160) @ 256 spp | Detail 4 (4.48M tris) | 8 bounces (Extreme 4K Load - 17B max rays)
    Xtreme1080p   = 1, // Official Fast / LN2 & SC/ST: 1080p @ 128 spp | Detail 4 (4.48M tris) | 8 bounces
    ClassicVerify = 2, // Official Classic Check: 1080p @ 16 spp | Detail 1 (203k tris) | 6 bounces (Locked SHA)
    Custom        = 3  // Custom / Diagnostic (UNOFFICIAL)
};

enum class OfficialStatus : uint8_t {
    VerifiedOfficial = 0, // Locked Official Preset + Official Topology + ALL integrity guards passed
    CustomDiagnostic = 1, // Custom settings (computation verified, not eligible for official leaderboard)
    InvalidCorrupted = 2  // Failed Sentinel, Spot-Verify, Tile Audit, Timer Skew, VM, or Debugger check
};

enum class ResPreset : uint8_t {
    Res1080p = 0,
    Res2K    = 1,
    Res4K    = 2,
    Res8K    = 3,
    Res16K   = 4,
    Res32K   = 5,
    Custom   = 6
};

enum class ThreadMode : uint8_t {
    AllCore      = 0, // All physical cores, all hardware threads
    SingleCore   = 1, // 1 preferred physical core, all hardware threads on that core (1C / SMT)
    SingleThread = 2, // 1 preferred physical core, 1 logical thread only (1C / 1T)
    Custom       = 3  // User-specified physical cores (1..N) and threads (1..2048) [Custom only]
};

struct PhysicalCore {
    uint32_t core_index = 0;
    uint8_t efficiency_class = 0;
    uint8_t scheduling_class = 0;
    uint8_t numa_node = 0;
    bool has_l3 = true;
    uint64_t l3_bytes = 0;
    std::vector<ThreadSlot> slots;
};

struct CpuInfo {
    std::string brand;
    std::string topology_summary;
    uint32_t physical_cores = 1;
    uint32_t logical_threads = 1;
    uint32_t single_core_threads = 1;
    uint32_t processor_groups = 1;
    uint32_t numa_nodes = 1;
    uint32_t core_tiers = 1;
    uint32_t l3_less_cores = 0;
    uint32_t l1d_kb = 32;
    uint32_t l2_kb = 0;
    uint32_t l3_slices = 0;
    uint64_t l3_slice_bytes = 0;
    uint64_t l3_total_bytes = 0;
    uint64_t ram_mb = 0;
    uint64_t avail_ram_mb = 0;
    bool is_hybrid = false;
    bool eco_qos_disabled = false;
    bool has_sse42 = false;
    bool has_avx2 = false;
    bool has_avx512 = false;
    IsaPath best_isa = IsaPath::Scalar;
    GuardEnv guard{};
    std::vector<PhysicalCore> cores;
    std::vector<ThreadSlot> all_slots;
};

struct BenchRequest {
    OfficialPreset official_preset = OfficialPreset::Xtreme4K;
    ResPreset res_preset = ResPreset::Res4K;
    ThreadMode thread_mode = ThreadMode::AllCore;
    RenderConfig cfg{};
    bool auto_isa = true;
    IsaPath isa = IsaPath::Scalar;
    uint32_t requested_cores = 0;
    uint32_t requested_threads = 0;
    uint32_t bucket_size = 0;
    uint32_t duration_sec = 0;
};

struct VerificationReport {
    bool geom_hash_ok = false;
    bool tiles_complete_ok = false;
    bool sentinel_ok = false;
    std::string sentinel_sha256;
    double sentinel_ms = 0.0;
    SpotVerifyStats spot{};
    bool canonical_frame_checked = false;
    bool canonical_frame_ok = true;
    bool timer_skew_ok = true;
    double qpc_ms = 0.0;
    double tick64_ms = 0.0;
    uint64_t tsc_delta = 0;
    double timer_skew_pct = 0.0;
    bool vm_eligible = true;
    bool debugger_clean = true;
    std::string invalid_reason;
};

struct BenchResult {
    OfficialPreset official_preset = OfficialPreset::Xtreme4K;
    OfficialStatus official_status = OfficialStatus::InvalidCorrupted;
    bool valid_score = false;
    std::string preset_name;
    std::string preset_code;
    std::string status_badge;
    std::string res_preset_name;
    std::string thread_mode_name;
    std::string isa_name;
    std::string kernel_tag;
    std::string cache_advisory;
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t spp = 0;
    uint32_t max_bounces = 0;
    uint32_t scene_detail = 4;
    uint32_t bucket_size = 32;
    uint32_t duration_sec = 0;
    uint32_t passes_completed = 1;
    uint32_t sha_mismatches = 0;
    uint32_t cores_used = 0;
    uint32_t threads_used = 0;
    uint32_t pinned_ok = 0;
    uint32_t numa_nodes_used = 1;
    uint32_t total_buckets = 0;
    uint32_t buckets_done = 0;
    size_t triangles = 0;
    size_t bvh_nodes = 0;
    double framebuffer_mb = 0.0;
    double accel_tree_mb = 0.0;
    double accel_hot_mb = 0.0;
    double accel_cold_mb = 0.0;
    double scene_gen_ms = 0.0;
    double bvh_ms = 0.0;
    double render_ms = 0.0;
    double total_elapsed_ms = 0.0;
    double primary_mrays_s = 0.0;
    uint32_t score_pts = 0;
    uint32_t first_pass_pts = 0;
    uint32_t last_pass_pts = 0;
    double thermal_droop_pct = 0.0;
    uint64_t geometry_hash = 0;
    std::string frame_sha256;
    std::string result_sha256;
    std::string exe_sha256;
    VerificationReport verify{};
    bool cancelled = false;
};

CpuInfo query_cpu_info();
bool disable_process_eco_qos();
const char* official_preset_name(OfficialPreset p);
const char* official_preset_code(OfficialPreset p);
const char* official_status_label(OfficialStatus st);
const char* res_preset_name(ResPreset preset);
const char* thread_mode_name(ThreadMode mode);
void res_preset_dimensions(ResPreset preset, uint32_t& out_w, uint32_t& out_h);
uint64_t estimate_framebuffer_bytes(uint32_t width, uint32_t height);
BenchRequest make_default_request(const CpuInfo& cpu);
void apply_official_preset(BenchRequest& req, const CpuInfo& cpu);
void sanitize_request(BenchRequest& req, const CpuInfo& cpu);
IsaPath resolve_isa(const BenchRequest& req, const CpuInfo& cpu);
uint32_t resolve_bucket_size(const BenchRequest& req, const CpuInfo& cpu, uint32_t threads_used);
uint32_t compute_score_pts(double primary_mrays_s, uint32_t scene_detail, uint32_t max_bounces);

std::vector<ThreadSlot> build_thread_slots(
    const CpuInfo& cpu,
    uint32_t requested_cores,
    uint32_t requested_threads,
    uint32_t& out_cores_used);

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
    uint32_t passes_completed = 1u,
    double total_elapsed_ms = 0.0,
    uint32_t first_pass_pts = 0u,
    uint32_t last_pass_pts = 0u,
    uint32_t sha_mismatches = 0u);

bool write_result_json(const std::string& path, const CpuInfo& cpu, const BenchResult& res);

} // namespace zapt
