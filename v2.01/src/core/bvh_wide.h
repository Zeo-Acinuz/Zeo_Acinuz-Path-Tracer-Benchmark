#pragma once
#include "contracts/accel_types.h"

namespace zapt {

// Builds HotBVH2 + HotTri + leaf-ordered 64B ColdShade from a completed Scene.
FastAccel build_fast_accel(const Scene& scene);

// Lazily packs 16-bit Compressed Wide BVH4 (CWBVH4) + TriBlock4 for SSE4.2.
void ensure_qbvh4(FastAccel& accel);

// Lazily packs 16-bit Compressed Wide BVH8 (CWBVH8) + TriBlock8 for AVX2 & AVX-512.
void ensure_qbvh8(FastAccel& accel);

} // namespace zapt
