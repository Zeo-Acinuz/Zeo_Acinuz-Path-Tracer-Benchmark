#pragma once
#include "ray_types.h"
#include <atomic>
#include <cstdint>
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
    double render_ms = 0.0;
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

const char* isa_path_name(IsaPath isa);
const char* isa_kernel_tag(IsaPath isa);

// Lock-free spiral-out bucket renderer with:
// - Pre-spawned worker thread barrier outside render timer
// - Thread-local RGB24 bucket buffer (zero scanline false sharing)
// - Optional multi-NUMA read-only acceleration replication (VirtualAllocExNuma)
// - 16-bit CWBVH4 / CWBVH8 + deferred-div Moller-Trumbore
// - AVX-512 512-bit ZMM 16-ray Bounce-0 packet + Lean 32-YMM EVEX register-descent Bounces 1-5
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

} // namespace zapt
