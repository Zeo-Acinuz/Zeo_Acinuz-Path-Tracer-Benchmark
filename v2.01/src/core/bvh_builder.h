#pragma once
#include "contracts/types.h"

namespace zapt {

// Builds a full 3-axis 12-bin SAH binary BVH in-place on scene.triangles and updates memory_bytes.
void build_scene_bvh(Scene& scene, double& out_bvh_ms);

// Reference scalar binary BVH intersection (deferred-division Moller-Trumbore).
bool intersect_bvh(const Scene& scene, const Ray& ray, HitRecord& out_hit);

} // namespace zapt
