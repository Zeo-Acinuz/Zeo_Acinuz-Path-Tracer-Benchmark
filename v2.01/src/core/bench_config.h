#pragma once
#include "contracts/types.h"
#include <cstdint>
#include <string>
#include <vector>

namespace zapt {

const char* official_preset_name(OfficialPreset p);
const char* official_preset_code(OfficialPreset p);
const char* official_status_label(OfficialStatus st);
const char* res_preset_name(ResPreset preset);
const char* thread_mode_name(ThreadMode mode);
const char* pin_mode_name(PinMode mode);

// Parses comma-separated 0-based indices and inclusive ranges (e.g. "0,2,4-7").
// Outputs sorted unique indices and returns true if valid and non-empty.
bool parse_index_list(const std::string& spec, std::vector<uint32_t>& out_indices);

// Formats sorted indices compactly into range notation (e.g. "0,2,4-7").
std::string format_index_list(const std::vector<uint32_t>& indices);

// Formats active pin selection for CLI, GUI, and JSON exports (e.g. "Auto", "Cores: 0,2,4-7").
std::string format_pin_summary(PinMode mode, const std::vector<uint32_t>& indices);

void res_preset_dimensions(ResPreset preset, uint32_t& out_w, uint32_t& out_h);
uint64_t estimate_framebuffer_bytes(uint32_t width, uint32_t height);

BenchRequest make_default_request(const CpuInfo& cpu);
void apply_official_preset(BenchRequest& req, const CpuInfo& cpu);
void sanitize_request(BenchRequest& req, const CpuInfo& cpu);

IsaPath resolve_isa(const BenchRequest& req, const CpuInfo& cpu);
uint32_t resolve_bucket_size(const BenchRequest& req, const CpuInfo& cpu, uint32_t threads_used);
uint32_t compute_score_pts(double primary_mrays_s, uint32_t scene_detail, uint32_t max_bounces);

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

} // namespace zapt
