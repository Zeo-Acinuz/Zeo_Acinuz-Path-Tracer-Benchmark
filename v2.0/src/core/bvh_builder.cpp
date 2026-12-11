#include "core/bvh_builder.h"
#include "contracts/det_math.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <vector>

#if defined(_MSC_VER)
#pragma fp_contract(off)
#elif defined(__clang__)
#pragma STDC FP_CONTRACT OFF
#endif

namespace zapt {
namespace {

struct BvhBuildContext {
    const std::vector<AABB>& tri_bounds;
    const std::vector<Vec3>& tri_centroids;
    std::vector<uint32_t>& tri_indices;
    std::vector<BvhNode>& nodes;
};

// Full 3-axis 12-bin SAH builder with leaf-cost termination.
// Guarantees every leaf has <= 4 triangles (1 TriBlock4 on SSE4.2, <= 1 TriBlock8 on AVX2/AVX-512).
void build_bvh_recursive(BvhBuildContext& ctx, uint32_t node_idx, uint32_t first, uint32_t count) {
    AABB node_box{};
    AABB centroid_box{};
    for (uint32_t i = 0; i < count; ++i) {
        const uint32_t ti = ctx.tri_indices[first + i];
        node_box.expand(ctx.tri_bounds[ti]);
        centroid_box.expand(ctx.tri_centroids[ti]);
    }
    ctx.nodes[node_idx].bmin[0] = node_box.bmin.x;
    ctx.nodes[node_idx].bmin[1] = node_box.bmin.y;
    ctx.nodes[node_idx].bmin[2] = node_box.bmin.z;
    ctx.nodes[node_idx].bmax[0] = node_box.bmax.x;
    ctx.nodes[node_idx].bmax[1] = node_box.bmax.y;
    ctx.nodes[node_idx].bmax[2] = node_box.bmax.z;

    if (count <= 2u) {
        ctx.nodes[node_idx].left_or_first = first;
        ctx.nodes[node_idx].tri_count = count;
        return;
    }

    const Vec3 extent = centroid_box.bmax - centroid_box.bmin;
    const float parent_area = node_box.surface_area();

    constexpr uint32_t kBins = 12u;
    struct Bin {
        AABB bounds{};
        uint32_t count = 0;
    };

    int best_axis = -1;
    float best_split_pos = 0.0f;
    float best_cost = 1e30f;

    for (int axis = 0; axis < 3; ++axis) {
        const float ax_ext = extent[axis];
        if (ax_ext < 1e-6f) {
            continue;
        }
        Bin bins[kBins]{};
        const float axis_min = centroid_box.bmin[axis];
        const float inv_extent = static_cast<float>(kBins) / ax_ext;
        for (uint32_t i = 0; i < count; ++i) {
            const uint32_t ti = ctx.tri_indices[first + i];
            const float c = ctx.tri_centroids[ti][axis];
            uint32_t b = static_cast<uint32_t>((c - axis_min) * inv_extent);
            if (b >= kBins) b = kBins - 1u;
            bins[b].count++;
            bins[b].bounds.expand(ctx.tri_bounds[ti]);
        }

        float left_area[kBins - 1u]{};
        uint32_t left_count_arr[kBins - 1u]{};
        AABB left_box{};
        uint32_t left_sum = 0;
        for (uint32_t i = 0; i < kBins - 1u; ++i) {
            left_sum += bins[i].count;
            left_count_arr[i] = left_sum;
            left_box.expand(bins[i].bounds);
            left_area[i] = left_box.surface_area();
        }

        float right_area[kBins - 1u]{};
        uint32_t right_count_arr[kBins - 1u]{};
        AABB right_box{};
        uint32_t right_sum = 0;
        for (int i = static_cast<int>(kBins) - 1; i > 0; --i) {
            right_sum += bins[i].count;
            right_count_arr[i - 1] = right_sum;
            right_box.expand(bins[i].bounds);
            right_area[i - 1] = right_box.surface_area();
        }

        for (uint32_t i = 0; i < kBins - 1u; ++i) {
            if (left_count_arr[i] == 0u || right_count_arr[i] == 0u) continue;
            const float cost = static_cast<float>(left_count_arr[i]) * left_area[i] +
                               static_cast<float>(right_count_arr[i]) * right_area[i];
            if (cost < best_cost) {
                best_cost = cost;
                best_axis = axis;
                best_split_pos = axis_min + (ax_ext * static_cast<float>(i + 1u)) / static_cast<float>(kBins);
            }
        }
    }

    // Leaf-cost termination when count <= 4 and SAH split does not beat keeping a leaf
    if (count <= 4u) {
        if (best_axis < 0 || parent_area <= 0.0f) {
            ctx.nodes[node_idx].left_or_first = first;
            ctx.nodes[node_idx].tri_count = count;
            return;
        }
        const float split_sah = 1.0f + best_cost / parent_area;
        const float leaf_sah = static_cast<float>(count);
        if (split_sah >= leaf_sah) {
            ctx.nodes[node_idx].left_or_first = first;
            ctx.nodes[node_idx].tri_count = count;
            return;
        }
    }

    uint32_t left_count = 0u;
    if (best_axis >= 0) {
        auto begin_it = ctx.tri_indices.begin() + static_cast<std::ptrdiff_t>(first);
        auto end_it = begin_it + static_cast<std::ptrdiff_t>(count);
        auto mid_it = std::partition(begin_it, end_it, [&](uint32_t ti) {
            return ctx.tri_centroids[ti][best_axis] < best_split_pos;
        });
        left_count = static_cast<uint32_t>(mid_it - begin_it);
    }
    if (left_count == 0u || left_count == count) {
        left_count = count / 2u;
    }

    const uint32_t left_idx = static_cast<uint32_t>(ctx.nodes.size());
    ctx.nodes.emplace_back();
    ctx.nodes.emplace_back();
    ctx.nodes[node_idx].left_or_first = left_idx;
    ctx.nodes[node_idx].tri_count = 0u;
    build_bvh_recursive(ctx, left_idx, first, left_count);
    build_bvh_recursive(ctx, left_idx + 1u, first + left_count, count - left_count);
}

inline bool intersect_node_aabb(const BvhNode& node, const Ray& r, float t_max, float& out_tmin) {
    const float tx1 = (node.bmin[0] - r.origin.x) * r.inv_dir.x;
    const float tx2 = (node.bmax[0] - r.origin.x) * r.inv_dir.x;
    float tmin = std::min(tx1, tx2);
    float tmax = std::max(tx1, tx2);
    const float ty1 = (node.bmin[1] - r.origin.y) * r.inv_dir.y;
    const float ty2 = (node.bmax[1] - r.origin.y) * r.inv_dir.y;
    tmin = std::max(tmin, std::min(ty1, ty2));
    tmax = std::min(tmax, std::max(ty1, ty2));
    const float tz1 = (node.bmin[2] - r.origin.z) * r.inv_dir.z;
    const float tz2 = (node.bmax[2] - r.origin.z) * r.inv_dir.z;
    tmin = std::max(tmin, std::min(tz1, tz2));
    tmax = std::min(tmax, std::max(tz1, tz2));
    out_tmin = tmin;
    return tmax >= std::max(0.0001f, tmin) && tmin < t_max;
}

inline bool intersect_triangle(const Triangle& tri, const Ray& ray, float t_max,
                               float& out_t, float& out_u, float& out_v) {
    const Vec3 e1 = tri.v1 - tri.v0;
    const Vec3 e2 = tri.v2 - tri.v0;
    const Vec3 area_n = cross(e1, e2);
    if (dot(area_n, area_n) < 1e-14f) {
        return false;
    }
    const Vec3 pvec = cross(ray.dir, e2);
    const float det = dot(e1, pvec);
    const float ad = std::fabs(det);
    if (ad < 1e-8f) {
        return false;
    }
    const uint32_t sdet = sign_bit_f32(det);
    const Vec3 tvec = ray.origin - tri.v0;
    const float u_num = dot(tvec, pvec);
    const float su = xor_sign_f32(u_num, sdet);
    if (su < 0.0f || su > ad) {
        return false;
    }
    const Vec3 qvec = cross(tvec, e1);
    const float v_num = dot(ray.dir, qvec);
    const float sv = xor_sign_f32(v_num, sdet);
    if (sv < 0.0f || (su + sv) > ad) {
        return false;
    }
    const float t_num = dot(e2, qvec);
    const float st = xor_sign_f32(t_num, sdet);
    if (st < 0.0f) {
        return false;
    }
    const float inv_det = 1.0f / det;
    const float t = t_num * inv_det;
    if (t < 0.0002f || t >= t_max) {
        return false;
    }
    out_t = t;
    out_u = u_num * inv_det;
    out_v = v_num * inv_det;
    return true;
}

} // namespace

void build_scene_bvh(Scene& scene, double& out_bvh_ms) {
    using Clock = std::chrono::steady_clock;
    const auto t_bvh0 = Clock::now();

    const uint32_t tri_count = static_cast<uint32_t>(scene.triangles.size());
    scene.tri_indices.resize(tri_count);
    std::vector<AABB> tri_bounds(tri_count);
    std::vector<Vec3> tri_centroids(tri_count);
    for (uint32_t i = 0; i < tri_count; ++i) {
        scene.tri_indices[i] = i;
        const Triangle& t = scene.triangles[i];
        AABB b{};
        b.expand(t.v0);
        b.expand(t.v1);
        b.expand(t.v2);
        tri_bounds[i] = b;
        tri_centroids[i] = (t.v0 + t.v1 + t.v2) * (1.0f / 3.0f);
    }

    scene.bvh_nodes.clear();
    scene.bvh_nodes.reserve(static_cast<size_t>(tri_count) * 2u);
    if (tri_count > 0u) {
        scene.bvh_nodes.emplace_back();
        BvhBuildContext ctx{tri_bounds, tri_centroids, scene.tri_indices, scene.bvh_nodes};
        build_bvh_recursive(ctx, 0u, 0u, tri_count);
    }

    size_t tex_bytes = 0;
    for (const auto& tex : scene.textures) {
        tex_bytes += tex.rgb.size();
    }
    scene.memory_bytes =
        scene.triangles.size() * sizeof(Triangle) +
        scene.bvh_nodes.size() * sizeof(BvhNode) +
        scene.tri_indices.size() * sizeof(uint32_t) +
        tex_bytes;

    const auto t_bvh1 = Clock::now();
    out_bvh_ms = std::chrono::duration<double, std::milli>(t_bvh1 - t_bvh0).count();
}

bool intersect_bvh(const Scene& scene, const Ray& ray, HitRecord& out_hit) {
    out_hit.hit = false;
    out_hit.t = 1e30f;
    if (scene.bvh_nodes.empty()) {
        return false;
    }
    float root_tmin = 0.0f;
    if (!intersect_node_aabb(scene.bvh_nodes[0], ray, out_hit.t, root_tmin)) {
        return false;
    }
    uint32_t stack[128]{};
    uint32_t sp = 0;
    stack[sp++] = 0u;
    while (sp > 0u) {
        const BvhNode& node = scene.bvh_nodes[stack[--sp]];
        if (node.tri_count > 0u) {
            for (uint32_t i = 0; i < node.tri_count; ++i) {
                const uint32_t ti = scene.tri_indices[node.left_or_first + i];
                float t = 0.0f, u = 0.0f, v = 0.0f;
                if (intersect_triangle(scene.triangles[ti], ray, out_hit.t, t, u, v)) {
                    out_hit.hit = true;
                    out_hit.t = t;
                    out_hit.u = u;
                    out_hit.v = v;
                    out_hit.tri_index = ti;
                }
            }
        } else {
            const uint32_t left_idx = node.left_or_first;
            const uint32_t right_idx = left_idx + 1u;
            float t_left = 0.0f, t_right = 0.0f;
            const bool hit_left = intersect_node_aabb(scene.bvh_nodes[left_idx], ray, out_hit.t, t_left);
            const bool hit_right = intersect_node_aabb(scene.bvh_nodes[right_idx], ray, out_hit.t, t_right);
            if (hit_left && hit_right) {
                if (sp < 126u) {
                    if (t_left < t_right) {
                        stack[sp++] = right_idx;
                        stack[sp++] = left_idx;
                    } else {
                        stack[sp++] = left_idx;
                        stack[sp++] = right_idx;
                    }
                }
            } else if (hit_left) {
                if (sp < 127u) stack[sp++] = left_idx;
            } else if (hit_right) {
                if (sp < 127u) stack[sp++] = right_idx;
            }
        }
    }
    return out_hit.hit;
}

} // namespace zapt
