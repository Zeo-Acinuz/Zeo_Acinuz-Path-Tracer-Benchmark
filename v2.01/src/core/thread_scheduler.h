#pragma once
#include "contracts/types.h"
#include "contracts/accel_types.h"
#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <vector>

namespace zapt {

const char* isa_path_name(IsaPath isa);
const char* isa_kernel_tag(IsaPath isa);

// Thread-safe RAII view into the cached FastAccel (used by spot-verification).
struct ScopedCachedAccel {
    std::unique_lock<std::mutex> lock;
    AccelView view{};
    const ColdShade* cold_shade = nullptr;
};

ScopedCachedAccel acquire_cached_accel(const Scene& scene, IsaPath isa);

// Callback invoked on the main/orchestrator thread after each completed soak pass
// (while persistent workers are already rendering the next pass into the ping-pong buffer).
using SoakPassCallback = std::function<void(
    uint32_t pass_index,
    const BucketRenderStats& pass_stats,
    double elapsed_wall_ms,
    uint32_t sha_mismatches_so_far)>;

struct SoakRenderResult {
    BucketRenderStats agg_stats{}; // render_ms = avg/pass QPC; all_tiles_completed = AND across all passes
    uint32_t passes_completed = 0;
    double total_wall_ms = 0.0;
    double first_pass_ms = 0.0;
    double last_pass_ms = 0.0;
    uint32_t sha_mismatches = 0;
    bool cancelled = false;
};

// Persistent-pool spiral-out bucket renderer with:
// - Optional scalable 8/16/32-wave interleaved Soft-Start / Soft-Stop (up to 2,048T) (ramp_ms, strictly outside QPC timer)
// - Zero-teardown persistent worker pool across --duration soak passes
// - Ping-pong background SHA-256 verification (zero inter-pass Vcore/EDC sawtooth spikes)
// - Single-shot Win32 QPC + Tick64 + RDTSC triple-clock timing per pass
// - Heap-allocated per-worker RGB24 bucket buffer (safe for 8x8..256x256, zero false sharing)
// - Multi-NUMA read-only acceleration replication (VirtualAllocExNuma + optional Large Pages)
SoakRenderResult render_soak_mt(
    const Scene& scene,
    const RenderConfig& cfg,
    IsaPath isa,
    const std::vector<ThreadSlot>& slots,
    std::vector<uint8_t>& out_rgb24,
    uint32_t duration_sec = 0u,
    uint32_t ramp_ms = kDefaultRampMs,
    std::atomic<uint32_t>* completed_buckets = nullptr,
    std::vector<uint8_t>* bucket_states = nullptr,
    std::atomic<bool>* cancel_flag = nullptr,
    uint32_t bucket_size = 32u,
    std::atomic<uint32_t>* current_pass_out = nullptr,
    std::atomic<uint32_t>* live_sha_mismatches_out = nullptr,
    SoakPassCallback on_pass = nullptr);

// Single-pass convenience wrapper over render_soak_mt() (used by verify_parity & tests).
BucketRenderStats render_tiled_mt(
    const Scene& scene,
    const RenderConfig& cfg,
    IsaPath isa,
    const std::vector<ThreadSlot>& slots,
    std::vector<uint8_t>& out_rgb24,
    std::atomic<uint32_t>* completed_buckets = nullptr,
    std::vector<uint8_t>* bucket_states = nullptr,
    std::atomic<bool>* cancel_flag = nullptr,
    uint32_t bucket_size = 32u,
    uint32_t ramp_ms = 0u);

// Single-threaded spiral renderer against a caller-owned FastAccel (used by Golden Sentinel
// so Sentinel checks never evict the main Detail 4 FastAccel cache).
void render_frame_single_thread(
    const Scene& scene,
    const FastAccel& accel,
    const RenderConfig& cfg,
    IsaPath isa,
    std::vector<uint8_t>& out_rgb24,
    uint32_t bucket_size = 32u);

} // namespace zapt
