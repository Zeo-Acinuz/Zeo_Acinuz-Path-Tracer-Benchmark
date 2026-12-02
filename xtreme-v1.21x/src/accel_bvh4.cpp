#include "accel_bvh4.h"
#include "det_math.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <vector>

#ifdef _MSC_VER
#pragma fp_contract(off)
#endif

namespace zapt {
namespace {

constexpr float kLeafAabbPad = 1e-4f;

inline float box_surface_area(const HotBvh2Node& n) {
    const float dx = n.bmax[0] - n.bmin[0];
    const float dy = n.bmax[1] - n.bmin[1];
    const float dz = n.bmax[2] - n.bmin[2];
    return dx * dy + dy * dz + dz * dx;
}

inline int8_t compute_quant_exp16(float pmin, float pmax) {
    const float ext = std::max(0.0f, pmax - pmin);
    const float raw_step = ext * (1.0f / 65535.0f);
    int e = -40;
    if (raw_step > 1e-12f) {
        int exp_i = 0;
        const float mant = std::frexp(raw_step, &exp_i);
        e = (mant <= 0.5f) ? (exp_i - 1) : exp_i;
    }
    if (e < -120) e = -120;
    if (e >  120) e =  120;
    while (e < 120 && (pmin + exp2_i8(static_cast<int8_t>(e)) * 65535.0f) < pmax) {
        ++e;
    }
    return static_cast<int8_t>(e);
}

inline void quantize_axis16_conservative(float pmin, int8_t e,
                                         float cmin, float cmax,
                                         uint16_t& out_qmin, uint16_t& out_qmax) {
    const float step = exp2_i8(e);
    const float inv_step = exp2_i8(static_cast<int8_t>(-e));
    int qmin = static_cast<int>(std::floor((cmin - pmin) * inv_step));
    int qmax = static_cast<int>(std::ceil((cmax - pmin) * inv_step));
    if (qmin < 0) qmin = 0;
    if (qmin > 65535) qmin = 65535;
    if (qmax < 0) qmax = 0;
    if (qmax > 65535) qmax = 65535;
    while (qmin > 0 && (pmin + step * static_cast<float>(qmin)) > cmin) {
        --qmin;
    }
    while (qmax < 65535 && (pmin + step * static_cast<float>(qmax)) < cmax) {
        ++qmax;
    }
    out_qmin = static_cast<uint16_t>(qmin);
    out_qmax = static_cast<uint16_t>(qmax);
}

inline void compute_parent_quant16_params(const HotBvh2Node& p,
                                          float& ox, float& oy, float& oz,
                                          int8_t& ex, int8_t& ey, int8_t& ez) {
    ox = p.bmin[0];
    oy = p.bmin[1];
    oz = p.bmin[2];
    ex = compute_quant_exp16(p.bmin[0], p.bmax[0]);
    ey = compute_quant_exp16(p.bmin[1], p.bmax[1]);
    ez = compute_quant_exp16(p.bmin[2], p.bmax[2]);
}

void append_single_tri_block4(const std::vector<HotTri>& hot_tris,
                              uint32_t first, uint32_t count,
                              std::vector<TriBlock4>& out_blocks) {
    TriBlock4 blk{};
    const uint32_t clamped = (count <= 4u) ? count : 4u;
    for (uint32_t k = 0u; k < 4u; ++k) {
        if (k < clamped) {
            const uint32_t tid = first + k;
            const HotTri& ht = hot_tris[tid];
            blk.v0x[k] = ht.v0x; blk.v0y[k] = ht.v0y; blk.v0z[k] = ht.v0z;
            blk.e1x[k] = ht.e1x; blk.e1y[k] = ht.e1y; blk.e1z[k] = ht.e1z;
            blk.e2x[k] = ht.e2x; blk.e2y[k] = ht.e2y; blk.e2z[k] = ht.e2z;
            blk.tri_id[k] = tid;
        } else {
            blk.v0x[k] = 0.0f; blk.v0y[k] = 0.0f; blk.v0z[k] = 0.0f;
            blk.e1x[k] = 0.0f; blk.e1y[k] = 0.0f; blk.e1z[k] = 0.0f;
            blk.e2x[k] = 0.0f; blk.e2y[k] = 0.0f; blk.e2z[k] = 0.0f;
            blk.tri_id[k] = 0xFFFFFFFFu;
        }
    }
    out_blocks.push_back(blk);
}

void append_single_tri_block8(const std::vector<HotTri>& hot_tris,
                              uint32_t first, uint32_t count,
                              std::vector<TriBlock8>& out_blocks) {
    TriBlock8 blk{};
    const uint32_t clamped = (count <= 8u) ? count : 8u;
    for (uint32_t k = 0u; k < 8u; ++k) {
        if (k < clamped) {
            const uint32_t tid = first + k;
            const HotTri& ht = hot_tris[tid];
            blk.v0x[k] = ht.v0x; blk.v0y[k] = ht.v0y; blk.v0z[k] = ht.v0z;
            blk.e1x[k] = ht.e1x; blk.e1y[k] = ht.e1y; blk.e1z[k] = ht.e1z;
            blk.e2x[k] = ht.e2x; blk.e2y[k] = ht.e2y; blk.e2z[k] = ht.e2z;
            blk.tri_id[k] = tid;
        } else {
            blk.v0x[k] = 0.0f; blk.v0y[k] = 0.0f; blk.v0z[k] = 0.0f;
            blk.e1x[k] = 0.0f; blk.e1y[k] = 0.0f; blk.e1z[k] = 0.0f;
            blk.e2x[k] = 0.0f; blk.e2y[k] = 0.0f; blk.e2z[k] = 0.0f;
            blk.tri_id[k] = 0xFFFFFFFFu;
        }
    }
    out_blocks.push_back(blk);
}

inline bool is_merged_leaf(const FastAccel& accel, uint32_t bvh2_idx, uint32_t max_leaf_tris) {
    return (accel.hot_bvh2[bvh2_idx].tri_count > 0u) ||
           (accel.subtree_count[bvh2_idx] <= max_leaf_tris);
}

inline bool intersect_aabb_hot(const HotBvh2Node& node,
                               const SingleRay& r,
                               float best_t,
                               float& out_tmin) {
    const float tx1 = (node.bmin[0] - r.ox) * r.ix;
    const float tx2 = (node.bmax[0] - r.ox) * r.ix;
    float tmin = (tx1 < tx2) ? tx1 : tx2;
    float tmax = (tx1 > tx2) ? tx1 : tx2;
    const float ty1 = (node.bmin[1] - r.oy) * r.iy;
    const float ty2 = (node.bmax[1] - r.oy) * r.iy;
    const float tymin = (ty1 < ty2) ? ty1 : ty2;
    const float tymax = (ty1 > ty2) ? ty1 : ty2;
    if (tymin > tmin) tmin = tymin;
    if (tymax < tmax) tmax = tymax;
    const float tz1 = (node.bmin[2] - r.oz) * r.iz;
    const float tz2 = (node.bmax[2] - r.oz) * r.iz;
    const float tzmin = (tz1 < tz2) ? tz1 : tz2;
    const float tzmax = (tz1 > tz2) ? tz1 : tz2;
    if (tzmin > tmin) tmin = tzmin;
    if (tzmax < tmax) tmax = tzmax;
    out_tmin = tmin;
    const float min_bound = (tmin > 0.0001f) ? tmin : 0.0001f;
    return (tmax >= min_bound) && (tmin < best_t);
}

} // namespace

FastAccel build_fast_accel(const Scene& scene) {
    using Clock = std::chrono::steady_clock;
    const auto t0 = Clock::now();
    FastAccel accel{};
    accel.geometry_hash = scene.geometry_hash;
    accel.orig_tri_count = scene.triangles.size();
    accel.orig_bvh_count = scene.bvh_nodes.size();
    if (scene.bvh_nodes.empty() || scene.tri_indices.empty()) {
        return accel;
    }

    const size_t n_tris = scene.tri_indices.size();
    const size_t n_nodes = scene.bvh_nodes.size();

    accel.hot_tris.resize(n_tris);
    accel.cold_shade.resize(n_tris);
    for (size_t i = 0; i < n_tris; ++i) {
        const Triangle& tri = scene.triangles[scene.tri_indices[i]];
        HotTri& ht = accel.hot_tris[i];
        ht.v0x = tri.v0.x;
        ht.v0y = tri.v0.y;
        ht.v0z = tri.v0.z;
        ht.e1x = tri.v1.x - tri.v0.x;
        ht.e1y = tri.v1.y - tri.v0.y;
        ht.e1z = tri.v1.z - tri.v0.z;
        ht.e2x = tri.v2.x - tri.v0.x;
        ht.e2y = tri.v2.y - tri.v0.y;
        ht.e2z = tri.v2.z - tri.v0.z;

        ColdShade& cs = accel.cold_shade[i];
        cs.n0x = tri.n0.x; cs.n0y = tri.n0.y; cs.n0z = tri.n0.z;
        cs.n1x = tri.n1.x; cs.n1y = tri.n1.y; cs.n1z = tri.n1.z;
        cs.n2x = tri.n2.x; cs.n2y = tri.n2.y; cs.n2z = tri.n2.z;
        cs.u0 = tri.u0; cs.v0_uv = tri.v0_uv;
        cs.u1 = tri.u1; cs.v1_uv = tri.v1_uv;
        cs.u2 = tri.u2; cs.v2_uv = tri.v2_uv;
        cs.material_id = tri.material_id;
    }

    accel.hot_bvh2.resize(n_nodes);
    accel.subtree_first.resize(n_nodes, 0u);
    accel.subtree_count.resize(n_nodes, 0u);
    for (size_t ni = 0; ni < n_nodes; ++ni) {
        const BvhNode& src = scene.bvh_nodes[ni];
        HotBvh2Node& dst = accel.hot_bvh2[ni];
        dst.left_or_first = src.left_or_first;
        dst.tri_count = src.tri_count;
        if (src.tri_count > 0u) {
            dst.bmin[0] = src.bmin[0] - kLeafAabbPad;
            dst.bmin[1] = src.bmin[1] - kLeafAabbPad;
            dst.bmin[2] = src.bmin[2] - kLeafAabbPad;
            dst.bmax[0] = src.bmax[0] + kLeafAabbPad;
            dst.bmax[1] = src.bmax[1] + kLeafAabbPad;
            dst.bmax[2] = src.bmax[2] + kLeafAabbPad;
            accel.subtree_first[ni] = src.left_or_first;
            accel.subtree_count[ni] = src.tri_count;
        } else {
            dst.bmin[0] = src.bmin[0];
            dst.bmin[1] = src.bmin[1];
            dst.bmin[2] = src.bmin[2];
            dst.bmax[0] = src.bmax[0];
            dst.bmax[1] = src.bmax[1];
            dst.bmax[2] = src.bmax[2];
        }
    }

    for (size_t i = n_nodes; i-- > 0;) {
        HotBvh2Node& n = accel.hot_bvh2[i];
        if (n.tri_count == 0u) {
            const uint32_t l = n.left_or_first;
            const uint32_t r = l + 1u;
            const HotBvh2Node& nl = accel.hot_bvh2[l];
            const HotBvh2Node& nr = accel.hot_bvh2[r];
            n.bmin[0] = std::min(nl.bmin[0], nr.bmin[0]);
            n.bmin[1] = std::min(nl.bmin[1], nr.bmin[1]);
            n.bmin[2] = std::min(nl.bmin[2], nr.bmin[2]);
            n.bmax[0] = std::max(nl.bmax[0], nr.bmax[0]);
            n.bmax[1] = std::max(nl.bmax[1], nr.bmax[1]);
            n.bmax[2] = std::max(nl.bmax[2], nr.bmax[2]);
            accel.subtree_first[i] = accel.subtree_first[l];
            accel.subtree_count[i] = accel.subtree_count[l] + accel.subtree_count[r];
        }
    }

    const auto t1 = Clock::now();
    accel.build_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
    return accel;
}

void ensure_qbvh4(FastAccel& accel) {
    if (!accel.qbvh4.empty() || accel.hot_bvh2.empty()) {
        return;
    }
    const auto& bvh2 = accel.hot_bvh2;
    accel.tri_blocks4.clear();
    accel.tri_blocks4.reserve(accel.hot_tris.size() / 3u + 64u);

    if (is_merged_leaf(accel, 0u, kMaxMergedLeaf4)) {
        QBvh4Node root{};
        root.valid_mask = 1u;
        root.child_base = 0u;
        root.tri_base = 0u;
        for (uint32_t i = 0; i < 4u; ++i) root.child_meta[i] = 0xFFu;
        compute_parent_quant16_params(bvh2[0], root.ox, root.oy, root.oz, root.ex, root.ey, root.ez);
        quantize_axis16_conservative(root.ox, root.ex, bvh2[0].bmin[0], bvh2[0].bmax[0], root.qx[0][0], root.qx[1][0]);
        quantize_axis16_conservative(root.oy, root.ey, bvh2[0].bmin[1], bvh2[0].bmax[1], root.qy[0][0], root.qy[1][0]);
        quantize_axis16_conservative(root.oz, root.ez, bvh2[0].bmin[2], bvh2[0].bmax[2], root.qz[0][0], root.qz[1][0]);
        append_single_tri_block4(accel.hot_tris, accel.subtree_first[0], accel.subtree_count[0], accel.tri_blocks4);
        root.child_meta[0] = 0x80u;
        accel.qbvh4.push_back(root);
        return;
    }

    struct BuildJob4 {
        uint32_t wide_idx = 0;
        uint32_t bvh2_idx = 0;
    };
    accel.qbvh4.reserve(bvh2.size() / 3u + 16u);
    accel.qbvh4.emplace_back();
    std::vector<BuildJob4> jobs;
    jobs.reserve(256u);
    jobs.push_back({0u, 0u});

    while (!jobs.empty()) {
        const BuildJob4 job = jobs.back();
        jobs.pop_back();
        uint32_t children[4]{};
        const uint32_t root_left = bvh2[job.bvh2_idx].left_or_first;
        children[0] = root_left;
        children[1] = root_left + 1u;
        uint32_t n_children = 2u;

        while (n_children < 4u) {
            int best = -1;
            float best_area = -1.0f;
            for (uint32_t i = 0u; i < n_children; ++i) {
                if (!is_merged_leaf(accel, children[i], kMaxMergedLeaf4)) {
                    const float area = box_surface_area(bvh2[children[i]]);
                    if (area > best_area) {
                        best_area = area;
                        best = static_cast<int>(i);
                    }
                }
            }
            if (best < 0) break;
            const uint32_t expand_left = bvh2[children[best]].left_or_first;
            children[best] = expand_left;
            children[n_children++] = expand_left + 1u;
        }

        uint32_t n_internal = 0u;
        for (uint32_t i = 0u; i < n_children; ++i) {
            if (!is_merged_leaf(accel, children[i], kMaxMergedLeaf4)) {
                ++n_internal;
            }
        }

        const uint32_t child_base = static_cast<uint32_t>(accel.qbvh4.size());
        accel.qbvh4.resize(child_base + n_internal);
        const uint32_t tri_base = static_cast<uint32_t>(accel.tri_blocks4.size());

        QBvh4Node wnode{};
        wnode.valid_mask = static_cast<uint8_t>((1u << n_children) - 1u);
        wnode.child_base = child_base;
        wnode.tri_base = tri_base;
        for (uint32_t i = 0u; i < 4u; ++i) wnode.child_meta[i] = 0xFFu;
        compute_parent_quant16_params(bvh2[job.bvh2_idx], wnode.ox, wnode.oy, wnode.oz, wnode.ex, wnode.ey, wnode.ez);

        uint8_t int_slot = 0u;
        uint8_t leaf_slot = 0u;
        for (uint32_t i = 0u; i < n_children; ++i) {
            const uint32_t ci = children[i];
            const HotBvh2Node& cn = bvh2[ci];
            quantize_axis16_conservative(wnode.ox, wnode.ex, cn.bmin[0], cn.bmax[0], wnode.qx[0][i], wnode.qx[1][i]);
            quantize_axis16_conservative(wnode.oy, wnode.ey, cn.bmin[1], cn.bmax[1], wnode.qy[0][i], wnode.qy[1][i]);
            quantize_axis16_conservative(wnode.oz, wnode.ez, cn.bmin[2], cn.bmax[2], wnode.qz[0][i], wnode.qz[1][i]);
            if (is_merged_leaf(accel, ci, kMaxMergedLeaf4)) {
                append_single_tri_block4(accel.hot_tris, accel.subtree_first[ci], accel.subtree_count[ci], accel.tri_blocks4);
                wnode.child_meta[i] = static_cast<uint8_t>(0x80u | leaf_slot);
                ++leaf_slot;
            } else {
                const uint32_t next_wide = child_base + static_cast<uint32_t>(int_slot);
                wnode.child_meta[i] = int_slot;
                ++int_slot;
                jobs.push_back({next_wide, ci});
            }
        }
        accel.qbvh4[job.wide_idx] = wnode;
    }
}

void ensure_qbvh8(FastAccel& accel) {
    if (!accel.qbvh8.empty() || accel.hot_bvh2.empty()) {
        return;
    }
    const auto& bvh2 = accel.hot_bvh2;
    accel.tri_blocks8.clear();
    accel.tri_blocks8.reserve(accel.hot_tris.size() / 5u + 64u);

    if (is_merged_leaf(accel, 0u, kMaxMergedLeaf8)) {
        QBvh8Node root{};
        root.valid_mask = 1u;
        root.child_base = 0u;
        root.tri_base = 0u;
        for (uint32_t i = 0; i < 8u; ++i) root.child_meta[i] = 0xFFu;
        compute_parent_quant16_params(bvh2[0], root.ox, root.oy, root.oz, root.ex, root.ey, root.ez);
        quantize_axis16_conservative(root.ox, root.ex, bvh2[0].bmin[0], bvh2[0].bmax[0], root.qx[0][0], root.qx[1][0]);
        quantize_axis16_conservative(root.oy, root.ey, bvh2[0].bmin[1], bvh2[0].bmax[1], root.qy[0][0], root.qy[1][0]);
        quantize_axis16_conservative(root.oz, root.ez, bvh2[0].bmin[2], bvh2[0].bmax[2], root.qz[0][0], root.qz[1][0]);
        append_single_tri_block8(accel.hot_tris, accel.subtree_first[0], accel.subtree_count[0], accel.tri_blocks8);
        root.child_meta[0] = 0x80u;
        accel.qbvh8.push_back(root);
        return;
    }

    struct BuildJob8 {
        uint32_t wide_idx = 0;
        uint32_t bvh2_idx = 0;
    };
    accel.qbvh8.reserve(bvh2.size() / 8u + 16u);
    accel.qbvh8.emplace_back();
    std::vector<BuildJob8> jobs;
    jobs.reserve(256u);
    jobs.push_back({0u, 0u});

    while (!jobs.empty()) {
        const BuildJob8 job = jobs.back();
        jobs.pop_back();
        uint32_t children[8]{};
        const uint32_t root_left = bvh2[job.bvh2_idx].left_or_first;
        children[0] = root_left;
        children[1] = root_left + 1u;
        uint32_t n_children = 2u;

        while (n_children < 8u) {
            int best = -1;
            float best_area = -1.0f;
            for (uint32_t i = 0u; i < n_children; ++i) {
                if (!is_merged_leaf(accel, children[i], kMaxMergedLeaf8)) {
                    const float area = box_surface_area(bvh2[children[i]]);
                    if (area > best_area) {
                        best_area = area;
                        best = static_cast<int>(i);
                    }
                }
            }
            if (best < 0) break;
            const uint32_t expand_left = bvh2[children[best]].left_or_first;
            children[best] = expand_left;
            children[n_children++] = expand_left + 1u;
        }

        uint32_t n_internal = 0u;
        for (uint32_t i = 0u; i < n_children; ++i) {
            if (!is_merged_leaf(accel, children[i], kMaxMergedLeaf8)) {
                ++n_internal;
            }
        }

        const uint32_t child_base = static_cast<uint32_t>(accel.qbvh8.size());
        accel.qbvh8.resize(child_base + n_internal);
        const uint32_t tri_base = static_cast<uint32_t>(accel.tri_blocks8.size());

        QBvh8Node wnode{};
        wnode.valid_mask = static_cast<uint8_t>((1u << n_children) - 1u);
        wnode.child_base = child_base;
        wnode.tri_base = tri_base;
        for (uint32_t i = 0u; i < 8u; ++i) wnode.child_meta[i] = 0xFFu;
        compute_parent_quant16_params(bvh2[job.bvh2_idx], wnode.ox, wnode.oy, wnode.oz, wnode.ex, wnode.ey, wnode.ez);

        uint8_t int_slot = 0u;
        uint8_t leaf_slot = 0u;
        for (uint32_t i = 0u; i < n_children; ++i) {
            const uint32_t ci = children[i];
            const HotBvh2Node& cn = bvh2[ci];
            quantize_axis16_conservative(wnode.ox, wnode.ex, cn.bmin[0], cn.bmax[0], wnode.qx[0][i], wnode.qx[1][i]);
            quantize_axis16_conservative(wnode.oy, wnode.ey, cn.bmin[1], cn.bmax[1], wnode.qy[0][i], wnode.qy[1][i]);
            quantize_axis16_conservative(wnode.oz, wnode.ez, cn.bmin[2], cn.bmax[2], wnode.qz[0][i], wnode.qz[1][i]);
            if (is_merged_leaf(accel, ci, kMaxMergedLeaf8)) {
                append_single_tri_block8(accel.hot_tris, accel.subtree_first[ci], accel.subtree_count[ci], accel.tri_blocks8);
                wnode.child_meta[i] = static_cast<uint8_t>(0x80u | leaf_slot);
                ++leaf_slot;
            } else {
                const uint32_t next_wide = child_base + static_cast<uint32_t>(int_slot);
                wnode.child_meta[i] = int_slot;
                ++int_slot;
                jobs.push_back({next_wide, ci});
            }
        }
        accel.qbvh8[job.wide_idx] = wnode;
    }
}

void intersect_single_hot_scalar(const AccelView& accel, const SingleRay& r, CompactHit& out_hit) {
    out_hit.t = 1e30f;
    out_hit.u = 0.0f;
    out_hit.v = 0.0f;
    out_hit.tri_id = 0xFFFFFFFFu;
    if (accel.bvh2_count == 0u || accel.bvh2 == nullptr) {
        return;
    }
    float root_tmin = 0.0f;
    if (!intersect_aabb_hot(accel.bvh2[0], r, out_hit.t, root_tmin)) {
        return;
    }
    uint32_t stack[128]{};
    uint32_t sp = 0u;
    uint32_t cur = 0u;
    while (true) {
        const HotBvh2Node& node = accel.bvh2[cur];
        if (node.tri_count > 0u) {
            const uint32_t first = node.left_or_first;
            const uint32_t end = first + node.tri_count;
            for (uint32_t ti = first; ti < end; ++ti) {
                const HotTri& ht = accel.hot_tris[ti];
                const float px = r.dy * ht.e2z - r.dz * ht.e2y;
                const float py = r.dz * ht.e2x - r.dx * ht.e2z;
                const float pz = r.dx * ht.e2y - r.dy * ht.e2x;
                const float det = ht.e1x * px + ht.e1y * py + ht.e1z * pz;
                const float ad = std::fabs(det);
                if (ad < 1e-8f) {
                    continue;
                }
                const uint32_t sdet = sign_bit_f32(det);
                const float tx = r.ox - ht.v0x;
                const float ty = r.oy - ht.v0y;
                const float tz = r.oz - ht.v0z;
                const float u_num = tx * px + ty * py + tz * pz;
                const float su = xor_sign_f32(u_num, sdet);
                if (su < 0.0f || su > ad) {
                    continue;
                }
                const float qx = ty * ht.e1z - tz * ht.e1y;
                const float qy = tz * ht.e1x - tx * ht.e1z;
                const float qz = tx * ht.e1y - ty * ht.e1x;
                const float v_num = r.dx * qx + r.dy * qy + r.dz * qz;
                const float sv = xor_sign_f32(v_num, sdet);
                if (sv < 0.0f || (su + sv) > ad) {
                    continue;
                }
                const float t_num = ht.e2x * qx + ht.e2y * qy + ht.e2z * qz;
                const float st = xor_sign_f32(t_num, sdet);
                if (st < 0.0f) {
                    continue;
                }
                const float inv_det = 1.0f / det;
                const float t = t_num * inv_det;
                if (t >= 0.0002f && (t < out_hit.t || (t == out_hit.t && ti < out_hit.tri_id))) {
                    out_hit.t = t;
                    out_hit.u = u_num * inv_det;
                    out_hit.v = v_num * inv_det;
                    out_hit.tri_id = ti;
                }
            }
            if (sp == 0u) {
                break;
            }
            cur = stack[--sp];
        } else {
            const uint32_t left_idx = node.left_or_first;
            const uint32_t right_idx = left_idx + 1u;
            float t_left = 0.0f;
            float t_right = 0.0f;
            const bool hit_left = intersect_aabb_hot(accel.bvh2[left_idx], r, out_hit.t, t_left);
            const bool hit_right = intersect_aabb_hot(accel.bvh2[right_idx], r, out_hit.t, t_right);
            if (hit_left && hit_right) {
                if (t_left < t_right) {
                    if (sp < 127u) stack[sp++] = right_idx;
                    cur = left_idx;
                } else {
                    if (sp < 127u) stack[sp++] = left_idx;
                    cur = right_idx;
                }
            } else if (hit_left) {
                cur = left_idx;
            } else if (hit_right) {
                cur = right_idx;
            } else {
                if (sp == 0u) {
                    break;
                }
                cur = stack[--sp];
            }
        }
    }
}

} // namespace zapt
