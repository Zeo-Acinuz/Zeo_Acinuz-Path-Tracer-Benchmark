#pragma once
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace zapt {

// ============================================================================
// Benchmark Identity & Hard Limits
// ============================================================================
constexpr const char* kBenchName    = "Zeo_Acinuz Path Tracer Benchmark";
constexpr const char* kBenchVersion = "V2.01";
constexpr uint32_t kMinRenderWidth  = 1920u;
constexpr uint32_t kMinRenderHeight = 1080u;
constexpr uint32_t kMaxRenderWidth  = 30720u; // 32K (16:9)
constexpr uint32_t kMaxRenderHeight = 17280u;
constexpr uint32_t kMaxBenchThreads = 2048u;
constexpr uint32_t kMaxBenchSpp     = 16384u; // Raised for 32K@4096 official tier + custom headroom
constexpr uint32_t kMaxDurationSec  = 86400u; // 24-hour user-definable soak cap
constexpr uint32_t kMinBucketSize   = 8u;
constexpr uint32_t kMaxBucketSize   = 256u;
constexpr uint32_t kDefaultRampMs   = 160u;  // 8-wave Soft-Start / Soft-Stop default (ms)
constexpr uint32_t kMaxRampMs       = 2000u; // Max soft-ramp duration (0 = hard step load)

inline constexpr bool is_valid_bucket_size(uint32_t b) {
    return b == 8u || b == 16u || b == 32u || b == 64u || b == 128u || b == 256u;
}

// ============================================================================
// Core Math & Ray Primitives
// ============================================================================
struct Vec3 {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
    Vec3 operator+(const Vec3& b) const { return {x + b.x, y + b.y, z + b.z}; }
    Vec3 operator-(const Vec3& b) const { return {x - b.x, y - b.y, z - b.z}; }
    Vec3 operator*(const Vec3& b) const { return {x * b.x, y * b.y, z * b.z}; }
    Vec3 operator*(float s) const { return {x * s, y * s, z * s}; }
    Vec3 operator/(float s) const { const float inv = 1.0f / s; return {x * inv, y * inv, z * inv}; }
    Vec3 operator-() const { return {-x, -y, -z}; }
    Vec3& operator+=(const Vec3& b) { x += b.x; y += b.y; z += b.z; return *this; }
    Vec3& operator*=(const Vec3& b) { x *= b.x; y *= b.y; z *= b.z; return *this; }
    Vec3& operator*=(float s) { x *= s; y *= s; z *= s; return *this; }
    float operator[](int i) const { return (i == 0) ? x : ((i == 1) ? y : z); }
};

inline Vec3 operator*(float s, const Vec3& v) { return {v.x * s, v.y * s, v.z * s}; }
inline float dot(const Vec3& a, const Vec3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline Vec3 cross(const Vec3& a, const Vec3& b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
inline float length_sq(const Vec3& v) { return dot(v, v); }
inline float length(const Vec3& v) { return std::sqrt(length_sq(v)); }
inline Vec3 normalize(const Vec3& v) {
    const float len_sq = length_sq(v);
    if (len_sq <= 1e-20f) {
        return {0.0f, 1.0f, 0.0f};
    }
    return v * (1.0f / std::sqrt(len_sq));
}
inline Vec3 reflect(const Vec3& v, const Vec3& n) { return v - n * (2.0f * dot(v, n)); }
inline Vec3 min_vec(const Vec3& a, const Vec3& b) {
    return {std::min(a.x, b.x), std::min(a.y, b.y), std::min(a.z, b.z)};
}
inline Vec3 max_vec(const Vec3& a, const Vec3& b) {
    return {std::max(a.x, b.x), std::max(a.y, b.y), std::max(a.z, b.z)};
}
inline float clamp01(float v) { return std::clamp(v, 0.0f, 1.0f); }

struct Ray {
    Vec3 origin{};
    Vec3 dir{};
    Vec3 inv_dir{};
};

inline Ray make_ray(const Vec3& o, const Vec3& d) {
    const Vec3 nd = normalize(d);
    auto safe_inv = [](float c) -> float {
        if (std::fabs(c) < 1e-8f) {
            return (c < 0.0f) ? -1e8f : 1e8f;
        }
        return 1.0f / c;
    };
    return {o, nd, {safe_inv(nd.x), safe_inv(nd.y), safe_inv(nd.z)}};
}

struct AABB {
    Vec3 bmin{ 1e30f,  1e30f,  1e30f};
    Vec3 bmax{-1e30f, -1e30f, -1e30f};
    void expand(const Vec3& p) {
        bmin = min_vec(bmin, p);
        bmax = max_vec(bmax, p);
    }
    void expand(const AABB& other) {
        bmin = min_vec(bmin, other.bmin);
        bmax = max_vec(bmax, other.bmax);
    }
    float surface_area() const {
        const Vec3 e = bmax - bmin;
        if (e.x <= 0.0f && e.y <= 0.0f && e.z <= 0.0f) {
            return 0.0f;
        }
        return 2.0f * (e.x * e.y + e.y * e.z + e.z * e.x);
    }
};

struct Pcg32 {
    uint64_t state = 0u;
    uint64_t inc   = 1u;
    void seed(uint64_t init_state, uint64_t init_seq) {
        state = 0u;
        inc = (init_seq << 1u) | 1u;
        (void)next_u32();
        state += init_state;
        (void)next_u32();
    }
    uint32_t next_u32() {
        const uint64_t oldstate = state;
        state = oldstate * 6364136223846793005ull + inc;
        const uint32_t xorshifted = static_cast<uint32_t>(((oldstate >> 18u) ^ oldstate) >> 27u);
        const uint32_t rot = static_cast<uint32_t>(oldstate >> 59u);
        return (xorshifted >> rot) | (xorshifted << ((0u - rot) & 31u));
    }
    float next_float() {
        return static_cast<float>(next_u32() >> 8u) * (1.0f / 16777216.0f);
    }
};

// ============================================================================
// Scene, Material, Geometry & Reference BVH Contracts
// ============================================================================
enum class MaterialType : uint8_t {
    Matte    = 0,
    MetalGGX = 1,
    Glass    = 2,
    Emissive = 3
};

struct Material {
    MaterialType type = MaterialType::Matte;
    Vec3 albedo{0.8f, 0.8f, 0.8f};
    Vec3 emission{0.0f, 0.0f, 0.0f};
    float roughness = 0.25f;
    float ior = 1.5f;
    int32_t texture_id = -1;
};

struct Texture2D {
    uint32_t width = 0;
    uint32_t height = 0;
    std::vector<uint8_t> rgb;
    Vec3 sample(float u, float v) const {
        if (width == 0u || height == 0u || rgb.empty()) {
            return {1.0f, 1.0f, 1.0f};
        }
        const float fu = u - std::floor(u);
        const float fv = v - std::floor(v);
        const uint32_t px = std::min(static_cast<uint32_t>(fu * static_cast<float>(width)), width - 1u);
        const uint32_t py = std::min(static_cast<uint32_t>(fv * static_cast<float>(height)), height - 1u);
        const size_t idx = (static_cast<size_t>(py) * static_cast<size_t>(width) + static_cast<size_t>(px)) * 3u;
        constexpr float inv255 = 1.0f / 255.0f;
        return {
            static_cast<float>(rgb[idx + 0u]) * inv255,
            static_cast<float>(rgb[idx + 1u]) * inv255,
            static_cast<float>(rgb[idx + 2u]) * inv255
        };
    }
};

struct Triangle {
    Vec3 v0{}, v1{}, v2{};
    Vec3 n0{}, n1{}, n2{};
    float u0 = 0.0f, v0_uv = 0.0f;
    float u1 = 0.0f, v1_uv = 0.0f;
    float u2 = 0.0f, v2_uv = 0.0f;
    uint32_t material_id = 0;
};

struct alignas(32) BvhNode {
    float bmin[3]{};
    uint32_t left_or_first = 0;
    float bmax[3]{};
    uint32_t tri_count = 0;
};
static_assert(sizeof(BvhNode) == 32, "BvhNode must be 32 bytes");

struct HitRecord {
    float t = 1e30f;
    float u = 0.0f;
    float v = 0.0f;
    uint32_t tri_index = 0;
    bool hit = false;
};

struct Scene {
    std::vector<Triangle> triangles;
    std::vector<Material> materials;
    std::vector<Texture2D> textures;
    std::vector<BvhNode> bvh_nodes;
    std::vector<uint32_t> tri_indices;
    uint64_t geometry_hash = 0;
    size_t memory_bytes = 0;
};

struct RenderConfig {
    uint32_t width = 1920;
    uint32_t height = 1080;
    uint32_t spp = 16;
    uint32_t max_bounces = 6;
    uint32_t scene_detail = 1;
};

// ============================================================================
// ISA, Topology, Guard, Preset & Result Contracts
// ============================================================================
enum class IsaPath : uint8_t {
    Scalar = 0,
    SSE42  = 1,
    AVX2   = 2,
    AVX512 = 3,
    NEON   = 4,
    SVE    = 5
};

enum class OfficialPreset : uint8_t {
    Xtreme4K     = 0, // DEFAULT: 4K (3840x2160) @ 512 spp | Detail 2 (582 tris, 128 KB L2 LCD) | 8 bounces (~34B max rays)
    Xtreme8K     = 1, // 8K (7680x4320) @ 1024 spp | Detail 2 (582 tris, 128 KB L2 LCD) | 8 bounces (~272B max rays)
    Xtreme16K    = 2, // 16K (15360x8640) @ 2048 spp | Detail 2 (582 tris, 128 KB L2 LCD) | 8 bounces (~2.17T max rays)
    Xtreme32K    = 3, // 32K (30720x17280) @ 4096 spp | Detail 2 (582 tris, 128 KB L2 LCD) | 8 bounces (~17.4T max rays)
    Classic1080p = 4, // 1080p (1920x1080) @ 16 spp | Detail 2 (582 tris, 128 KB L2 LCD) | 6 bounces (Golden Full SHA)
    Custom       = 5  // Custom / Diagnostic (UNOFFICIAL)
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
    Custom       = 3  // User-specified physical cores (1..N) and threads (1..2048), or manual pin [Custom only]
};

enum class PinMode : uint8_t {
    Auto    = 0, // Ranked auto-best core selection (AllCore / SingleCore / SingleThread / numeric C:T:)
    Cores   = 1, // Manual physical core pinning (0-based ranked indices into cpu.cores[])
    Threads = 2  // Manual logical thread pinning (0-based ranked indices into cpu.all_slots[])
};

struct ThreadSlot {
    uint16_t group = 0;
    uint8_t number = 0;
    uint8_t numa_node = 0;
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

struct GuardEnv {
    std::string exe_sha256;
    std::string hypervisor_vendor;
    std::string env_summary;
    std::string timer_source;
    std::string priority_label = "NORMAL";
    uint64_t qpc_freq_hz = 0;
    bool invariant_tsc = false;
    bool hypervisor_present = false;
    bool bare_metal_vbs = false;
    bool guest_vm_detected = false;
    bool debugger_detected = false;
    bool telemetry_safe_priority_ok = false;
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
    uint32_t l2_min_kb = 0;
    uint32_t l3_slices = 0;
    uint64_t l3_slice_bytes = 0;
    uint64_t l3_total_bytes = 0;
    uint64_t ram_mb = 0;
    uint64_t avail_ram_mb = 0;
    bool is_hybrid = false;
    bool power_throttling_disabled = false;
    bool has_sse42 = false;
    bool has_avx2 = false;
    bool has_avx512 = false;
    bool has_neon = false;
    bool has_sve = false;
    uint32_t sve_vl_bytes = 0; // Active SVE vector length in bytes (16=128b, 32=256b, 64=512b; 0 if no SVE)
    IsaPath best_isa = IsaPath::Scalar;
    GuardEnv guard{};
    std::vector<PhysicalCore> cores;
    std::vector<ThreadSlot> all_slots;
};

struct BenchRequest {
    OfficialPreset official_preset = OfficialPreset::Xtreme4K;
    ResPreset res_preset = ResPreset::Res4K;
    ThreadMode thread_mode = ThreadMode::AllCore;
    PinMode pin_mode = PinMode::Auto;
    std::vector<uint32_t> pinned_indices; // Ranked core indices (PinMode::Cores) or logical thread indices (PinMode::Threads)
    RenderConfig cfg{};
    bool auto_isa = true;
    IsaPath isa = IsaPath::Scalar;
    uint32_t requested_cores = 0;
    uint32_t requested_threads = 0;
    uint32_t bucket_size = 0;             // 0 = Auto, or {8, 16, 32, 64, 128, 256}
    uint32_t duration_sec = 0;            // 0 = Single Pass, or 1..86400s sustained soak
    uint32_t ramp_ms = kDefaultRampMs;    // 0 = Instant hard-slam, or 1..2000ms 8-wave soft-start/stop
};

struct BucketRenderStats {
    double render_ms = 0.0;        // Single-shot Win32 QPC render time
    double tick64_ms = 0.0;        // Independent GetTickCount64 cross-check duration
    uint64_t tsc_delta = 0;        // Hardware RDTSC delta across render window
    double timer_skew_pct = 0.0;   // |QPC - Tick64| / max(QPC, 1000ms) * 100
    bool timer_skew_flagged = false;
    bool all_tiles_completed = false;
    double accel_build_ms = 0.0;
    uint32_t threads_used = 0;
    uint32_t pinned_ok = 0;
    uint32_t numa_nodes_used = 1;
    uint32_t total_buckets = 0;
    uint32_t buckets_done = 0;
    uint64_t primary_rays = 0;
    uint64_t accel_tree_bytes = 0;
    uint64_t accel_hot_bytes = 0;
    uint64_t accel_cold_bytes = 0;
    uint32_t ramp_ms_used = 0;
};

struct SpotVerifyStats {
    uint32_t pixels_checked = 0;
    uint32_t pixels_mismatched = 0;
    double verify_ms = 0.0;
    bool passed = false;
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
    PinMode pin_mode = PinMode::Auto;
    std::string pin_summary;
    std::vector<uint32_t> pinned_indices;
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
    uint32_t ramp_ms = kDefaultRampMs;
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
    double accel_tex_mb = 0.0;
    double working_set_mb = 0.0;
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

} // namespace zapt
