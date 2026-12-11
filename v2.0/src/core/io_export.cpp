#include "core/io_export.h"
#include "core/bench_config.h"
#include <cstdio>
#include <fstream>
#include <string>
#include <vector>

namespace zapt {
namespace {

std::string json_escape(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 8u);
    for (char c : s) {
        switch (c) {
            case '\"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:   out.push_back(c); break;
        }
    }
    return out;
}

} // namespace

bool write_bmp24(const std::string& path,
                 uint32_t width,
                 uint32_t height,
                 const std::vector<uint8_t>& rgb24) {
    if (width == 0u || height == 0u ||
        rgb24.size() < static_cast<size_t>(width) * static_cast<size_t>(height) * 3u) {
        return false;
    }
    const uint32_t row_stride = width * 3u;
    const uint32_t pad_bytes = (4u - (row_stride % 4u)) % 4u;
    const uint32_t pixel_data_size = (row_stride + pad_bytes) * height;
    const uint32_t file_size = 54u + pixel_data_size;
    uint8_t header[54]{};
    header[0] = 'B';
    header[1] = 'M';
    header[2] = static_cast<uint8_t>(file_size & 0xFFu);
    header[3] = static_cast<uint8_t>((file_size >> 8u) & 0xFFu);
    header[4] = static_cast<uint8_t>((file_size >> 16u) & 0xFFu);
    header[5] = static_cast<uint8_t>((file_size >> 24u) & 0xFFu);
    header[10] = 54u;
    header[14] = 40u;
    header[18] = static_cast<uint8_t>(width & 0xFFu);
    header[19] = static_cast<uint8_t>((width >> 8u) & 0xFFu);
    header[20] = static_cast<uint8_t>((width >> 16u) & 0xFFu);
    header[21] = static_cast<uint8_t>((width >> 24u) & 0xFFu);
    header[22] = static_cast<uint8_t>(height & 0xFFu);
    header[23] = static_cast<uint8_t>((height >> 8u) & 0xFFu);
    header[24] = static_cast<uint8_t>((height >> 16u) & 0xFFu);
    header[25] = static_cast<uint8_t>((height >> 24u) & 0xFFu);
    header[26] = 1u;
    header[28] = 24u;
    header[34] = static_cast<uint8_t>(pixel_data_size & 0xFFu);
    header[35] = static_cast<uint8_t>((pixel_data_size >> 8u) & 0xFFu);
    header[36] = static_cast<uint8_t>((pixel_data_size >> 16u) & 0xFFu);
    header[37] = static_cast<uint8_t>((pixel_data_size >> 24u) & 0xFFu);

    std::ofstream ofs(path, std::ios::binary);
    if (!ofs) {
        return false;
    }
    ofs.write(reinterpret_cast<const char*>(header), 54);
    std::vector<uint8_t> row(row_stride + pad_bytes, 0u);
    for (int y = static_cast<int>(height) - 1; y >= 0; --y) {
        for (uint32_t x = 0; x < width; ++x) {
            const size_t src = (static_cast<size_t>(y) * static_cast<size_t>(width) + static_cast<size_t>(x)) * 3u;
            const size_t dst = static_cast<size_t>(x) * 3u;
            row[dst + 0u] = rgb24[src + 2u];
            row[dst + 1u] = rgb24[src + 1u];
            row[dst + 2u] = rgb24[src + 0u];
        }
        ofs.write(reinterpret_cast<const char*>(row.data()), static_cast<std::streamsize>(row.size()));
    }
    return ofs.good();
}

bool write_result_json(const std::string& path, const CpuInfo& cpu, const BenchResult& res) {
    std::ofstream ofs(path, std::ios::binary | std::ios::trunc);
    if (!ofs) return false;
    char geom_hex[32]{};
    std::snprintf(geom_hex, sizeof(geom_hex), "0x%016llx", static_cast<unsigned long long>(res.geometry_hash));
    char num_buf[256]{};
    ofs << "{\n";
    ofs << "  \"benchmark\": \"" << kBenchName << "\",\n";
    ofs << "  \"version\": \"" << kBenchVersion << "\",\n";
    ofs << "  \"verification\": {\n";
    ofs << "    \"official_status\": \"" << json_escape(official_status_label(res.official_status)) << "\",\n";
    ofs << "    \"valid_score\": " << (res.valid_score ? "true" : "false") << ",\n";
    ofs << "    \"preset_code\": \"" << json_escape(res.preset_code) << "\",\n";
    ofs << "    \"invalid_reason\": \"" << json_escape(res.verify.invalid_reason) << "\",\n";
    ofs << "    \"geom_hash_ok\": " << (res.verify.geom_hash_ok ? "true" : "false") << ",\n";
    ofs << "    \"tiles_complete_ok\": " << (res.verify.tiles_complete_ok ? "true" : "false") << ",\n";
    ofs << "    \"sentinel_ok\": " << (res.verify.sentinel_ok ? "true" : "false") << ",\n";
    ofs << "    \"sentinel_sha256\": \"" << res.verify.sentinel_sha256 << "\",\n";
    ofs << "    \"spot_verify_ok\": " << (res.verify.spot.passed ? "true" : "false") << ",\n";
    ofs << "    \"spot_verify_checked\": " << res.verify.spot.pixels_checked << ",\n";
    ofs << "    \"spot_verify_mismatched\": " << res.verify.spot.pixels_mismatched << ",\n";
    ofs << "    \"canonical_frame_checked\": " << (res.verify.canonical_frame_checked ? "true" : "false") << ",\n";
    ofs << "    \"canonical_frame_ok\": " << (res.verify.canonical_frame_ok ? "true" : "false") << ",\n";
    ofs << "    \"timer_source\": \"" << json_escape(cpu.guard.timer_source) << "\",\n";
    ofs << "    \"qpc_freq_hz\": " << cpu.guard.qpc_freq_hz << ",\n";
    std::snprintf(num_buf, sizeof(num_buf), "%.3f", res.verify.tick64_ms);
    ofs << "    \"tick64_ms\": " << num_buf << ",\n";
    ofs << "    \"tsc_delta\": " << res.verify.tsc_delta << ",\n";
    std::snprintf(num_buf, sizeof(num_buf), "%.4f", res.verify.timer_skew_pct);
    ofs << "    \"timer_skew_pct\": " << num_buf << ",\n";
    ofs << "    \"timer_skew_ok\": " << (res.verify.timer_skew_ok ? "true" : "false") << ",\n";
    ofs << "    \"environment\": \"" << json_escape(cpu.guard.env_summary) << "\",\n";
    ofs << "    \"vm_eligible\": " << (res.verify.vm_eligible ? "true" : "false") << ",\n";
    ofs << "    \"debugger_clean\": " << (res.verify.debugger_clean ? "true" : "false") << ",\n";
    ofs << "    \"exe_sha256\": \"" << res.exe_sha256 << "\"\n";
    ofs << "  },\n";
    ofs << "  \"system\": {\n";
    ofs << "    \"cpu\": \"" << json_escape(cpu.brand) << "\",\n";
    ofs << "    \"topology\": \"" << json_escape(cpu.topology_summary) << "\",\n";
    ofs << "    \"physical_cores\": " << cpu.physical_cores << ",\n";
    ofs << "    \"logical_threads\": " << cpu.logical_threads << ",\n";
    ofs << "    \"ram_mb\": " << cpu.ram_mb << ",\n";
    ofs << "    \"power_throttling_disabled\": " << (cpu.power_throttling_disabled ? "true" : "false") << ",\n";
    ofs << "    \"priority_label\": \"" << json_escape(cpu.guard.priority_label) << "\",\n";
    ofs << "    \"telemetry_safe_priority_ok\": " << (cpu.guard.telemetry_safe_priority_ok ? "true" : "false") << ",\n";
    ofs << "    \"isa_caps\": { \"sse42\": " << (cpu.has_sse42 ? "true" : "false")
        << ", \"avx2\": " << (cpu.has_avx2 ? "true" : "false")
        << ", \"avx512\": " << (cpu.has_avx512 ? "true" : "false")
        << ", \"neon\": " << (cpu.has_neon ? "true" : "false")
        << ", \"sve\": " << (cpu.has_sve ? "true" : "false")
        << ", \"sve_vl_bytes\": " << cpu.sve_vl_bytes << " }\n";
    ofs << "  },\n";
    ofs << "  \"run\": {\n";
    ofs << "    \"preset_name\": \"" << json_escape(res.preset_name) << "\",\n";
    ofs << "    \"thread_mode\": \"" << json_escape(res.thread_mode_name) << "\",\n";
    ofs << "    \"pin_mode\": \"" << json_escape(pin_mode_name(res.pin_mode)) << "\",\n";
    ofs << "    \"pin_summary\": \"" << json_escape(res.pin_summary.empty() ? "Auto" : res.pin_summary) << "\",\n";
    ofs << "    \"pinned_indices\": [";
    for (size_t i = 0; i < res.pinned_indices.size(); ++i) {
        if (i > 0u) ofs << ", ";
        ofs << res.pinned_indices[i];
    }
    ofs << "],\n";
    ofs << "    \"isa\": \"" << json_escape(res.isa_name) << "\",\n";
    ofs << "    \"kernel_tag\": \"" << json_escape(res.kernel_tag) << "\",\n";
    ofs << "    \"width\": " << res.width << ",\n";
    ofs << "    \"height\": " << res.height << ",\n";
    ofs << "    \"spp\": " << res.spp << ",\n";
    ofs << "    \"max_bounces\": " << res.max_bounces << ",\n";
    ofs << "    \"scene_detail\": " << res.scene_detail << ",\n";
    ofs << "    \"bucket_size\": " << res.bucket_size << ",\n";
    ofs << "    \"duration_sec\": " << res.duration_sec << ",\n";
    ofs << "    \"ramp_ms\": " << res.ramp_ms << ",\n";
    ofs << "    \"passes_completed\": " << res.passes_completed << ",\n";
    ofs << "    \"sha_mismatches\": " << res.sha_mismatches << ",\n";
    ofs << "    \"cores_used\": " << res.cores_used << ",\n";
    ofs << "    \"threads_used\": " << res.threads_used << ",\n";
    ofs << "    \"pinned_ok\": " << res.pinned_ok << ",\n";
    ofs << "    \"triangles\": " << res.triangles << ",\n";
    ofs << "    \"bvh_nodes\": " << res.bvh_nodes << ",\n";
    std::snprintf(num_buf, sizeof(num_buf), "%.4f", res.accel_tree_mb);
    ofs << "    \"accel_tree_mb\": " << num_buf << ",\n";
    std::snprintf(num_buf, sizeof(num_buf), "%.4f", res.accel_hot_mb);
    ofs << "    \"accel_hot_mb\": " << num_buf << ",\n";
    std::snprintf(num_buf, sizeof(num_buf), "%.4f", res.accel_cold_mb);
    ofs << "    \"accel_cold_mb\": " << num_buf << ",\n";
    std::snprintf(num_buf, sizeof(num_buf), "%.4f", res.accel_tex_mb);
    ofs << "    \"accel_tex_mb\": " << num_buf << ",\n";
    std::snprintf(num_buf, sizeof(num_buf), "%.4f", res.working_set_mb);
    ofs << "    \"working_set_mb\": " << num_buf << ",\n";
    ofs << "    \"cache_advisory\": \"" << json_escape(res.cache_advisory) << "\"\n";
    ofs << "  },\n";
    ofs << "  \"result\": {\n";
    ofs << "    \"score_pts\": " << res.score_pts << ",\n";
    std::snprintf(num_buf, sizeof(num_buf), "%.3f", res.render_ms);
    ofs << "    \"render_ms\": " << num_buf << ",\n";
    std::snprintf(num_buf, sizeof(num_buf), "%.3f", res.total_elapsed_ms);
    ofs << "    \"total_elapsed_ms\": " << num_buf << ",\n";
    std::snprintf(num_buf, sizeof(num_buf), "%.3f", res.primary_mrays_s);
    ofs << "    \"primary_mrays_per_sec\": " << num_buf << ",\n";
    ofs << "    \"first_pass_pts\": " << res.first_pass_pts << ",\n";
    ofs << "    \"last_pass_pts\": " << res.last_pass_pts << ",\n";
    std::snprintf(num_buf, sizeof(num_buf), "%.3f", res.thermal_droop_pct);
    ofs << "    \"thermal_droop_pct\": " << num_buf << ",\n";
    ofs << "    \"geometry_hash\": \"" << geom_hex << "\",\n";
    ofs << "    \"frame_sha256\": \"" << res.frame_sha256 << "\",\n";
    ofs << "    \"result_sha256\": \"" << res.result_sha256 << "\"\n";
    ofs << "  }\n";
    ofs << "}\n";
    return ofs.good();
}

} // namespace zapt
