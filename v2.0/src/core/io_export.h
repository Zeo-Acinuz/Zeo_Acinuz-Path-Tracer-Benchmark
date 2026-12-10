#pragma once
#include "contracts/types.h"
#include <cstdint>
#include <string>
#include <vector>

namespace zapt {

// Writes an uncompressed 24-bit BGR BMP file from a top-down RGB24 framebuffer.
bool write_bmp24(const std::string& path,
                 uint32_t width,
                 uint32_t height,
                 const std::vector<uint8_t>& rgb24);

// Exports the signed verification report, topology metadata, and benchmark score to JSON.
bool write_result_json(const std::string& path,
                       const CpuInfo& cpu,
                       const BenchResult& res);

} // namespace zapt
