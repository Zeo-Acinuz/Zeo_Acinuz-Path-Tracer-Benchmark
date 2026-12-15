#pragma once
#include "contracts/types.h"
#include <atomic>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace zapt {

struct IsaParityEntry {
    IsaPath isa = IsaPath::Scalar;
    BenchResult result{};
    double speedup_vs_scalar = 1.0;
    bool sha_matches_scalar = false;
    bool all_checks_passed = false;
};

struct IsaParityReport {
    std::vector<IsaParityEntry> entries;
    std::string reference_sha256;
    uint64_t geometry_hash = 0;
    bool all_passed = false;
};

using IsaStartCallback = std::function<void(uint32_t index_1based, uint32_t total_count, IsaPath isa)>;
using IsaDoneCallback  = std::function<void(uint32_t index_1based, uint32_t total_count, const IsaParityEntry& entry)>;

// Independent post-render Scalar Reference Spot-Verify (strictly outside QPC timer).
// Re-renders grid_dim*grid_dim (default 64) stratified pixels across the entire frame
// using textbook Scalar HotBVH2 and requires 0-byte diff against the RGB24 framebuffer.
SpotVerifyStats spot_verify_framebuffer(
    const Scene& scene,
    const RenderConfig& cfg,
    const std::vector<uint8_t>& rgb24,
    uint32_t grid_dim = 8u);

// Fast hardcoded Golden Sentinel check (64x36 @ 4 spp, Detail 2 (128 KB L2), 8 bounces on active ISA).
// Runs strictly outside QPC timer; must match kGoldenSentinelSha256 bit-for-bit.
bool run_golden_sentinel(IsaPath isa, std::string& out_sha256, double& out_ms);

// Executes all CPU-supported ISA paths (Scalar, SSE4.2, AVX2, AVX-512 / NEON / SVE) and checks
// 0-byte SHA-256 parity, Golden Sentinel, Spot-Verify, and tile completion on every path.
IsaParityReport run_4isa_parity_suite(
    const CpuInfo& cpu,
    const BenchRequest& req,
    const Scene& scene,
    double gen_ms,
    double bvh_ms,
    const std::vector<ThreadSlot>& slots,
    uint32_t cores_used,
    uint32_t bucket_size,
    std::atomic<uint32_t>* completed_buckets = nullptr,
    IsaStartCallback on_isa_start = nullptr,
    IsaDoneCallback on_isa_done = nullptr);

} // namespace zapt
