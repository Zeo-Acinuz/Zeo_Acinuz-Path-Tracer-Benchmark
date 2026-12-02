#pragma once
#include "ray_types.h"
#include <atomic>
#include <cstdint>
#include <string>
#include <vector>

namespace zapt {

enum class IsaPath : uint8_t {
    Scalar = 0,
    SSE42  = 1,
    AVX2   = 2,
    AVX512 = 3
};

struct ThreadSlot {
    uint16_t group = 0;
    uint8_t number = 0;
    uint8_t numa_node = 0;
};

struct BucketRenderStats {
    double render_ms = 0.0;        // Single-shot Win32 QPC render time (Single-shot monotonic timer)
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
};

struct SpotVerifyStats {
    uint32_t pixels_checked = 0;
    uint32_t pixels_mismatched = 0;
    double verify_ms = 0.0;
    bool passed = false;
};

const char* isa_path_name(IsaPath isa);
const char* isa_kernel_tag(IsaPath isa);

// Lock-free spiral-out bucket renderer with:
// - Direct single-shot Win32 QPC + Tick64 + RDTSC triple-clock timing
// - Pre-spawned worker thread barrier outside render timer
// - Thread-local RGB24 bucket buffer (zero scanline false sharing)
// - Optional multi-NUMA read-only acceleration replication (VirtualAllocExNuma)
// - Mandatory per-bucket completion audit (anti-dropped-tile gate)
BucketRenderStats render_tiled_mt(
    const Scene& scene,
    const RenderConfig& cfg,
    IsaPath isa,
    const std::vector<ThreadSlot>& slots,
    std::vector<uint8_t>& out_rgb24,
    std::atomic<uint32_t>* completed_buckets = nullptr,
    std::vector<uint8_t>* bucket_states = nullptr,
    std::atomic<bool>* cancel_flag = nullptr,
    uint32_t bucket_size = 32u);

// Independent post-render Scalar Reference Spot-Verify (strictly outside QPC timer).
// Re-renders 64 stratified pixels across the entire frame using textbook Scalar HotBVH2
// and requires 0-byte diff against the rendered RGB24 framebuffer.
SpotVerifyStats spot_verify_framebuffer(
    const Scene& scene,
    const RenderConfig& cfg,
    const std::vector<uint8_t>& rgb24,
    uint32_t grid_dim = 8u);

// Fast hardcoded Golden Sentinel check (64x36 @ 4 spp, Detail 1, 8 bounces on active ISA).
// Runs strictly outside QPC timer; must match kGoldenSentinelSha256 bit-for-bit.
bool run_golden_sentinel(IsaPath isa, std::string& out_sha256, double& out_ms);

} // namespace zapt
