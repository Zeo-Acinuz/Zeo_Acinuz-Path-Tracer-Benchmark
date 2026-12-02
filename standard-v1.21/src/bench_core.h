#pragma once
#include "buckets.h"
#include <cstdint>
#include <string>
#include <vector>

namespace zapt {

constexpr const char* kBenchName    = "Zeo_Acinuz Path Tracer Benchmark";
constexpr const char* kBenchVersion = "V1.21";
constexpr uint32_t kMinRenderWidth  = 1920u;
constexpr uint32_t kMinRenderHeight = 1080u;
constexpr uint32_t kMaxRenderWidth  = 30720u; // 32K (16:9)
constexpr uint32_t kMaxRenderHeight = 17280u;
constexpr uint32_t kMaxBenchThreads = 2048u;

enum class ResPreset : uint8_t {
    Res1080p = 0, // 1920x1080
    Res2K    = 1, // 2560x1440
    Res4K    = 2, // 3840x2160
    Res8K    = 3, // 7680x4320
    Res16K   = 4, // 15360x8640
    Res32K   = 5, // 30720x17280
    Custom   = 6  // User-defined (>= 1920x1080, <= 30720x17280)
};

enum class ThreadMode : uint8_t {
    AllCore      = 0, // All physical cores, all hardware threads
    SingleCore   = 1, // 1 preferred physical core, all hardware threads on that core (e.g., 1C / 2T)
    SingleThread = 2, // 1 preferred physical core, 1 logical thread only (1C / 1T)
    Custom       = 3  // User-specified physical cores (1..N) and threads (1..2048)
};

struct PhysicalCore {
    uint32_t core_index = 0;
    uint8_t efficiency_class = 0;
    uint8_t scheduling_class = 0; // CPPC / Intel Thread Director preferred-core rank
    uint8_t numa_node = 0;        // NUMA node index from Windows CPU Set info
    bool has_l3 = true;           // false on L3-less LP-E cores (Meteor/Arrow/Lunar Lake)
    uint64_t l3_bytes = 0;        // size of this core's shared L3 slice (0 if L3-less)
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
    std::vector<PhysicalCore> cores;
    std::vector<ThreadSlot> all_slots;
};

struct BenchRequest {
    ResPreset res_preset = ResPreset::Res1080p;
    ThreadMode thread_mode = ThreadMode::AllCore;
    RenderConfig cfg{};
    bool auto_isa = true;
    IsaPath isa = IsaPath::Scalar;
    uint32_t requested_cores = 0;   // 0 = mode default, 1..physical_cores
    uint32_t requested_threads = 0; // 0 = all HW threads of selected cores, 1..2048
    uint32_t bucket_size = 0;       // 0 = Auto (32x32 symmetric, 16x16 hybrid or >256T), or 16/32/64
    uint32_t duration_sec = 0;      // 0 = Single Pass; >0 = Sustained Thermal Loop (e.g., 60 or 600)
};

struct BenchResult {
    std::string res_preset_name;
    std::string thread_mode_name;
    std::string isa_name;
    std::string kernel_tag;
    std::string cache_advisory;
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t spp = 0;
    uint32_t max_bounces = 0;
    uint32_t scene_detail = 1;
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
    double render_ms = 0.0;       // Avg render time per pass (or single-pass time)
    double total_elapsed_ms = 0.0;
    double primary_mrays_s = 0.0;
    uint32_t score_pts = 0;       // Single-pass score or sustained average score
    uint32_t first_pass_pts = 0;
    uint32_t last_pass_pts = 0;
    double thermal_droop_pct = 0.0;
    uint64_t geometry_hash = 0;
    std::string frame_sha256;
    std::string result_sha256;
    bool cancelled = false;
};

CpuInfo query_cpu_info();
bool disable_process_eco_qos();
const char* res_preset_name(ResPreset preset);
const char* thread_mode_name(ThreadMode mode);
void res_preset_dimensions(ResPreset preset, uint32_t& out_w, uint32_t& out_h);
uint64_t estimate_framebuffer_bytes(uint32_t width, uint32_t height);
BenchRequest make_default_request(const CpuInfo& cpu);
void sanitize_request(BenchRequest& req, const CpuInfo& cpu);
IsaPath resolve_isa(const BenchRequest& req, const CpuInfo& cpu);
uint32_t resolve_bucket_size(const BenchRequest& req, const CpuInfo& cpu, uint32_t threads_used);
uint32_t compute_score_pts(double primary_mrays_s, uint32_t scene_detail);

// Pins threads across the first N ranked physical cores (L3-backed -> EfficiencyClass ->
// CPPC/ITD SchedulingClass -> primary threads first, then SMT siblings).
std::vector<ThreadSlot> build_thread_slots(
    const CpuInfo& cpu,
    uint32_t requested_cores,
    uint32_t requested_threads,
    uint32_t& out_cores_used);

// Computes deterministic score, runtime cache-residency advisory, and canonical Result SHA-256 signature.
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
    uint32_t passes_completed = 1u,
    double total_elapsed_ms = 0.0,
    uint32_t first_pass_pts = 0u,
    uint32_t last_pass_pts = 0u,
    uint32_t sha_mismatches = 0u);

bool write_result_json(const std::string& path, const CpuInfo& cpu, const BenchResult& res);

} // namespace zapt
