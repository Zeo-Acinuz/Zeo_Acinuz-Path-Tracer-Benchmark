#pragma once
#include "contracts/types.h"
#include <cstdint>
#include <vector>

namespace zapt {

// Deterministic 64-bit FNV-1a hash of procedural triangle vertex positions.
uint64_t compute_geometry_hash(const std::vector<Triangle>& tris);

// Generates the procedural gallery scene (textures, materials, triangles, geometry_hash)
// without building the BVH. Pair with build_scene_bvh() to complete the Scene.
Scene generate_benchmark_geometry(uint32_t detail_level, double& out_gen_ms);

// Recomputes Scene::memory_bytes across triangles, BVH nodes, indices, and textures.
void update_scene_memory_bytes(Scene& scene);

} // namespace zapt
