#pragma once
#include "contracts/types.h"
#include <cstdint>
#include <vector>

namespace zapt {

// Textbook single-threaded Scalar Reference renderer (uses binary BVH + unified shader_bsdf).
// Produces bit-exact RGB24 parity with the multithreaded HotBVH2 and SIMD kernels.
void render_scalar_reference(const Scene& scene,
                             const RenderConfig& cfg,
                             std::vector<uint8_t>& out_rgb24,
                             double& out_render_ms);

} // namespace zapt
