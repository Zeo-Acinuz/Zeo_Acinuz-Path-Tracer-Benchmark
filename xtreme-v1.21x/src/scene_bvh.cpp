#include "ray_types.h"
#include "det_math.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>

#ifdef _MSC_VER
#pragma fp_contract(off)
#endif

namespace zapt {
namespace {

constexpr float kPi = 3.14159265358979323846f;
constexpr float kTwoPi = 6.28318530717958647692f;

uint32_t hash2d(uint32_t x, uint32_t y) {
    uint32_t h = x * 374761393u + y * 668265263u;
    h = (h ^ (h >> 13u)) * 1274126177u;
    return h ^ (h >> 16u);
}

float value_noise(float x, float y) {
    const int ix = static_cast<int>(std::floor(x));
    const int iy = static_cast<int>(std::floor(y));
    const float fx = x - static_cast<float>(ix);
    const float fy = y - static_cast<float>(iy);
    const float ux = fx * fx * (3.0f - 2.0f * fx);
    const float uy = fy * fy * (3.0f - 2.0f * fy);
    auto h01 = [](int gx, int gy) -> float {
        return static_cast<float>(hash2d(static_cast<uint32_t>(gx), static_cast<uint32_t>(gy)) & 0xFFFFu) *
               (1.0f / 65535.0f);
    };
    const float a = h01(ix, iy);
    const float b = h01(ix + 1, iy);
    const float c = h01(ix, iy + 1);
    const float d = h01(ix + 1, iy + 1);
    const float top = a + (b - a) * ux;
    const float bot = c + (d - c) * ux;
    return top + (bot - top) * uy;
}

float fbm2d(float x, float y) {
    float sum = 0.0f;
    float amp = 0.5f;
    float freq = 1.0f;
    for (int i = 0; i < 4; ++i) {
        sum += amp * value_noise(x * freq, y * freq);
        freq *= 2.03f;
        amp *= 0.5f;
    }
    return sum;
}

Texture2D generate_stone_texture(uint32_t size) {
    Texture2D tex{};
    tex.width = size;
    tex.height = size;
    tex.rgb.resize(static_cast<size_t>(size) * static_cast<size_t>(size) * 3u);
    const float inv_size = 1.0f / static_cast<float>(size);
    for (uint32_t y = 0; y < size; ++y) {
        const float v = static_cast<float>(y) * inv_size;
        for (uint32_t x = 0; x < size; ++x) {
            const float u = static_cast<float>(x) * inv_size;
            const float n = fbm2d(u * 10.0f, v * 10.0f);
            const float vein = det_sinf((u * 8.0f + n * 3.5f) * kPi) * 0.5f + 0.5f;
            const float tile_u = u * 8.0f - std::floor(u * 8.0f);
            const float tile_v = v * 8.0f - std::floor(v * 8.0f);
            const bool grout = (tile_u < 0.025f || tile_v < 0.025f);
            const float base = grout ? 0.14f : (0.38f + 0.34f * n + 0.14f * vein);
            const size_t idx = (static_cast<size_t>(y) * static_cast<size_t>(size) + static_cast<size_t>(x)) * 3u;
            tex.rgb[idx + 0u] = static_cast<uint8_t>(clamp01(base * 0.96f) * 255.0f);
            tex.rgb[idx + 1u] = static_cast<uint8_t>(clamp01(base * 0.98f) * 255.0f);
            tex.rgb[idx + 2u] = static_cast<uint8_t>(clamp01(base * 1.03f) * 255.0f);
        }
    }
    return tex;
}

Texture2D generate_metal_texture(uint32_t size) {
    Texture2D tex{};
    tex.width = size;
    tex.height = size;
    tex.rgb.resize(static_cast<size_t>(size) * static_cast<size_t>(size) * 3u);
    const float inv_size = 1.0f / static_cast<float>(size);
    for (uint32_t y = 0; y < size; ++y) {
        const float v = static_cast<float>(y) * inv_size;
        const float brush = value_noise(v * 180.0f, 3.7f);
        for (uint32_t x = 0; x < size; ++x) {
            const float u = static_cast<float>(x) * inv_size;
            const float gx = u * 16.0f - std::floor(u * 16.0f);
            const float gy = v * 16.0f - std::floor(v * 16.0f);
            const bool seam = (gx < 0.04f || gy < 0.04f);
            const float val = seam ? 0.25f : (0.68f + 0.22f * brush);
            const size_t idx = (static_cast<size_t>(y) * static_cast<size_t>(size) + static_cast<size_t>(x)) * 3u;
            tex.rgb[idx + 0u] = static_cast<uint8_t>(clamp01(val * 0.92f) * 255.0f);
            tex.rgb[idx + 1u] = static_cast<uint8_t>(clamp01(val * 0.96f) * 255.0f);
            tex.rgb[idx + 2u] = static_cast<uint8_t>(clamp01(val * 1.02f) * 255.0f);
        }
    }
    return tex;
}

void push_quad(std::vector<Triangle>& tris,
               const Vec3& p0, const Vec3& p1, const Vec3& p2, const Vec3& p3,
               const Vec3& n0, const Vec3& n1, const Vec3& n2, const Vec3& n3,
               float u0, float v0, float u1, float v1,
               uint32_t mat_id) {
    Triangle t1{};
    t1.v0 = p0; t1.v1 = p1; t1.v2 = p2;
    t1.n0 = n0; t1.n1 = n1; t1.n2 = n2;
    t1.u0 = u0; t1.v0_uv = v0;
    t1.u1 = u1; t1.v1_uv = v0;
    t1.u2 = u1; t1.v2_uv = v1;
    t1.material_id = mat_id;
    Triangle t2{};
    t2.v0 = p0; t2.v1 = p2; t2.v2 = p3;
    t2.n0 = n0; t2.n1 = n2; t2.n2 = n3;
    t2.u0 = u0; t2.v0_uv = v0;
    t2.u1 = u1; t2.v1_uv = v1;
    t2.u2 = u0; t2.v2_uv = v1;
    t2.material_id = mat_id;
    tris.push_back(t1);
    tris.push_back(t2);
}

void add_grid_plane(std::vector<Triangle>& tris,
                    const Vec3& origin, const Vec3& axis_u, const Vec3& axis_v,
                    uint32_t seg_u, uint32_t seg_v, float uv_scale, uint32_t mat_id) {
    const Vec3 normal = normalize(cross(axis_u, axis_v));
    for (uint32_t j = 0; j < seg_v; ++j) {
        const float v0 = static_cast<float>(j) / static_cast<float>(seg_v);
        const float v1 = static_cast<float>(j + 1u) / static_cast<float>(seg_v);
        for (uint32_t i = 0; i < seg_u; ++i) {
            const float u0 = static_cast<float>(i) / static_cast<float>(seg_u);
            const float u1 = static_cast<float>(i + 1u) / static_cast<float>(seg_u);
            const Vec3 p0 = origin + axis_u * u0 + axis_v * v0;
            const Vec3 p1 = origin + axis_u * u1 + axis_v * v0;
            const Vec3 p2 = origin + axis_u * u1 + axis_v * v1;
            const Vec3 p3 = origin + axis_u * u0 + axis_v * v1;
            push_quad(tris, p0, p1, p2, p3, normal, normal, normal, normal,
                      u0 * uv_scale, v0 * uv_scale, u1 * uv_scale, v1 * uv_scale, mat_id);
        }
    }
}

void add_uv_sphere(std::vector<Triangle>& tris,
                   const Vec3& center, float radius,
                   uint32_t seg_u, uint32_t seg_v, uint32_t mat_id) {
    auto eval = [&](float u, float v, Vec3& pos, Vec3& nrm) {
        float sp = 0.0f, cp = 0.0f, st = 0.0f, ct = 0.0f;
        det_sincos(u * kTwoPi, sp, cp);
        det_sincos(v * kPi, st, ct);
        nrm = {st * cp, ct, st * sp};
        pos = center + nrm * radius;
    };
    for (uint32_t j = 0; j < seg_v; ++j) {
        const float v0 = static_cast<float>(j) / static_cast<float>(seg_v);
        const float v1 = static_cast<float>(j + 1u) / static_cast<float>(seg_v);
        for (uint32_t i = 0; i < seg_u; ++i) {
            const float u0 = static_cast<float>(i) / static_cast<float>(seg_u);
            const float u1 = static_cast<float>(i + 1u) / static_cast<float>(seg_u);
            Vec3 p0{}, p1{}, p2{}, p3{}, n0{}, n1{}, n2{}, n3{};
            eval(u0, v0, p0, n0);
            eval(u1, v0, p1, n1);
            eval(u1, v1, p2, n2);
            eval(u0, v1, p3, n3);
            push_quad(tris, p0, p1, p2, p3, n0, n1, n2, n3, u0, v0, u1, v1, mat_id);
        }
    }
}

void add_torus_ring(std::vector<Triangle>& tris,
                    const Vec3& center, float major_r, float minor_r,
                    float rot_x, float rot_z,
                    uint32_t seg_u, uint32_t seg_v, uint32_t mat_id) {
    float sx = 0.0f, cx = 0.0f, sz = 0.0f, cz = 0.0f;
    det_sincos(rot_x, sx, cx);
    det_sincos(rot_z, sz, cz);
    auto rotate = [&](const Vec3& v) -> Vec3 {
        const Vec3 rx{v.x, v.y * cx - v.z * sx, v.y * sx + v.z * cx};
        return {rx.x * cz - rx.y * sz, rx.x * sz + rx.y * cz, rx.z};
    };
    auto eval = [&](float u, float v, Vec3& pos, Vec3& nrm) {
        float sa = 0.0f, ca = 0.0f, sb = 0.0f, cb = 0.0f;
        det_sincos(u * kTwoPi, sa, ca);
        det_sincos(v * kTwoPi, sb, cb);
        const Vec3 ln{cb * ca, sb, cb * sa};
        const Vec3 lp{(major_r + minor_r * cb) * ca, minor_r * sb, (major_r + minor_r * cb) * sa};
        nrm = normalize(rotate(ln));
        pos = center + rotate(lp);
    };
    for (uint32_t i = 0; i < seg_u; ++i) {
        const float u0 = static_cast<float>(i) / static_cast<float>(seg_u);
        const float u1 = static_cast<float>(i + 1u) / static_cast<float>(seg_u);
        for (uint32_t j = 0; j < seg_v; ++j) {
            const float v0 = static_cast<float>(j) / static_cast<float>(seg_v);
            const float v1 = static_cast<float>(j + 1u) / static_cast<float>(seg_v);
            Vec3 p0{}, p1{}, p2{}, p3{}, n0{}, n1{}, n2{}, n3{};
            eval(u0, v0, p0, n0);
            eval(u1, v0, p1, n1);
            eval(u1, v1, p2, n2);
            eval(u0, v1, p3, n3);
            push_quad(tris, p0, p1, p2, p3, n0, n1, n2, n3, u0 * 4.0f, v0, u1 * 4.0f, v1, mat_id);
        }
    }
}

void add_torus_knot(std::vector<Triangle>& tris,
                    const Vec3& center, float scale, float tube_r,
                    uint32_t seg_u, uint32_t seg_v, uint32_t mat_id) {
    auto curve = [&](float t) -> Vec3 {
        float sp = 0.0f, cp = 0.0f, sq = 0.0f, cq = 0.0f;
        det_sincos(2.0f * t, sp, cp);
        det_sincos(3.0f * t, sq, cq);
        const float r = (2.0f + cq) * 0.42f * scale;
        return {r * cp, sq * 0.55f * scale, r * sp};
    };
    auto eval = [&](float u, float v, Vec3& pos, Vec3& nrm) {
        const float t = u * kTwoPi;
        const float dt = 0.001f;
        const Vec3 c = curve(t);
        const Vec3 T = normalize(curve(t + dt) - curve(t - dt));
        Vec3 up{0.0f, 1.0f, 0.0f};
        if (std::fabs(dot(T, up)) > 0.95f) {
            up = {1.0f, 0.0f, 0.0f};
        }
        const Vec3 N = normalize(cross(up, T));
        const Vec3 B = cross(T, N);
        float sa = 0.0f, ca = 0.0f;
        det_sincos(v * kTwoPi, sa, ca);
        nrm = normalize(N * ca + B * sa);
        pos = center + c + nrm * tube_r;
    };
    for (uint32_t i = 0; i < seg_u; ++i) {
        const float u0 = static_cast<float>(i) / static_cast<float>(seg_u);
        const float u1 = static_cast<float>(i + 1u) / static_cast<float>(seg_u);
        for (uint32_t j = 0; j < seg_v; ++j) {
            const float v0 = static_cast<float>(j) / static_cast<float>(seg_v);
            const float v1 = static_cast<float>(j + 1u) / static_cast<float>(seg_v);
            Vec3 p0{}, p1{}, p2{}, p3{}, n0{}, n1{}, n2{}, n3{};
            eval(u0, v0, p0, n0);
            eval(u1, v0, p1, n1);
            eval(u1, v1, p2, n2);
            eval(u0, v1, p3, n3);
            push_quad(tris, p0, p1, p2, p3, n0, n1, n2, n3, u0 * 8.0f, v0, u1 * 8.0f, v1, mat_id);
        }
    }
}

void add_fluted_column(std::vector<Triangle>& tris,
                       const Vec3& base_center, float radius, float height,
                       uint32_t seg_u, uint32_t seg_v, uint32_t mat_id) {
    auto eval = [&](float u, float v, Vec3& pos, Vec3& nrm) {
        const float a = u * kTwoPi;
        float sa = 0.0f, ca = 0.0f;
        det_sincos(a, sa, ca);
        const float flute = 1.0f - 0.09f * (0.5f + 0.5f * det_cosf(a * 12.0f));
        const float r = radius * flute;
        pos = {base_center.x + r * ca, base_center.y + v * height, base_center.z + r * sa};
        nrm = normalize({ca, 0.0f, sa});
    };
    for (uint32_t j = 0; j < seg_v; ++j) {
        const float v0 = static_cast<float>(j) / static_cast<float>(seg_v);
        const float v1 = static_cast<float>(j + 1u) / static_cast<float>(seg_v);
        for (uint32_t i = 0; i < seg_u; ++i) {
            const float u0 = static_cast<float>(i) / static_cast<float>(seg_u);
            const float u1 = static_cast<float>(i + 1u) / static_cast<float>(seg_u);
            Vec3 p0{}, p1{}, p2{}, p3{}, n0{}, n1{}, n2{}, n3{};
            eval(u0, v0, p0, n0);
            eval(u1, v0, p1, n1);
            eval(u1, v1, p2, n2);
            eval(u0, v1, p3, n3);
            push_quad(tris, p0, p1, p2, p3, n0, n1, n2, n3, u0 * 2.0f, v0 * 4.0f, u1 * 2.0f, v1 * 4.0f, mat_id);
        }
    }
}

uint64_t compute_geometry_hash(const std::vector<Triangle>& tris) {
    uint64_t h = 0xcbf29ce484222325ull;
    auto mix_u32 = [&](uint32_t v) {
        h ^= static_cast<uint64_t>(v);
        h *= 0x100000001b3ull;
    };
    auto mix_f32 = [&](float f) {
        uint32_t bits = 0;
        std::memcpy(&bits, &f, sizeof(bits));
        mix_u32(bits);
    };
    mix_u32(static_cast<uint32_t>(tris.size()));
    for (const auto& t : tris) {
        mix_f32(t.v0.x); mix_f32(t.v0.y); mix_f32(t.v0.z);
        mix_f32(t.v1.x); mix_f32(t.v1.y); mix_f32(t.v1.z);
        mix_f32(t.v2.x); mix_f32(t.v2.y); mix_f32(t.v2.z);
    }
    return h;
}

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

Scene build_benchmark_scene(uint32_t detail_level, double& out_gen_ms, double& out_bvh_ms) {
    using Clock = std::chrono::steady_clock;
    const auto t_gen0 = Clock::now();
    Scene scene{};
    const uint32_t clamped_detail = std::clamp(detail_level, 1u, 4u);
    const uint32_t tex_size = (clamped_detail == 1u) ? 1024u : ((clamped_detail == 2u) ? 2048u : 4096u);
    scene.textures.push_back(generate_stone_texture(tex_size));
    scene.textures.push_back(generate_metal_texture(tex_size));

    scene.materials = {
        {MaterialType::Matte,    {0.78f, 0.78f, 0.80f}, {0.0f, 0.0f, 0.0f}, 0.35f, 1.50f,  0},
        {MaterialType::MetalGGX, {0.95f, 0.72f, 0.36f}, {0.0f, 0.0f, 0.0f}, 0.12f, 1.50f, -1},
        {MaterialType::MetalGGX, {0.82f, 0.86f, 0.90f}, {0.0f, 0.0f, 0.0f}, 0.18f, 1.50f,  1},
        {MaterialType::Glass,    {0.98f, 0.99f, 1.00f}, {0.0f, 0.0f, 0.0f}, 0.02f, 1.52f, -1},
        {MaterialType::Glass,    {0.68f, 0.98f, 0.82f}, {0.0f, 0.0f, 0.0f}, 0.02f, 1.52f, -1},
        {MaterialType::Glass,    {0.66f, 0.82f, 1.00f}, {0.0f, 0.0f, 0.0f}, 0.02f, 1.52f, -1},
        {MaterialType::Matte,    {0.62f, 0.60f, 0.58f}, {0.0f, 0.0f, 0.0f}, 0.50f, 1.50f,  0},
        {MaterialType::Emissive, {1.00f, 1.00f, 1.00f}, {14.0f, 11.5f, 8.5f}, 0.0f, 1.0f, -1},
        {MaterialType::Emissive, {1.00f, 1.00f, 1.00f}, {8.5f, 12.0f, 15.0f}, 0.0f, 1.0f, -1},
        {MaterialType::Emissive, {1.00f, 1.00f, 1.00f}, {16.0f, 7.5f, 3.5f},  0.0f, 1.0f, -1}
    };

    const uint32_t knot_u   = (clamped_detail == 1u) ? 512u  : ((clamped_detail == 2u) ? 1024u : ((clamped_detail == 3u) ? 2048u : 2560u));
    const uint32_t knot_v   = (clamped_detail == 1u) ? 64u   : ((clamped_detail == 2u) ? 128u  : ((clamped_detail == 3u) ? 192u  : 256u));
    const uint32_t ring_u   = (clamped_detail == 1u) ? 256u  : ((clamped_detail == 2u) ? 512u  : ((clamped_detail == 3u) ? 1024u : 1280u));
    const uint32_t ring_v   = (clamped_detail == 1u) ? 48u   : ((clamped_detail == 2u) ? 96u   : ((clamped_detail == 3u) ? 144u  : 192u));
    const uint32_t sph_u    = (clamped_detail == 1u) ? 64u   : ((clamped_detail == 2u) ? 160u  : ((clamped_detail == 3u) ? 256u  : 320u));
    const uint32_t sph_v    = (clamped_detail == 1u) ? 48u   : ((clamped_detail == 2u) ? 120u  : ((clamped_detail == 3u) ? 192u  : 240u));
    const uint32_t col_u    = (clamped_detail == 1u) ? 64u   : ((clamped_detail == 2u) ? 160u  : ((clamped_detail == 3u) ? 256u  : 320u));
    const uint32_t col_v    = (clamped_detail == 1u) ? 32u   : ((clamped_detail == 2u) ? 96u   : ((clamped_detail == 3u) ? 128u  : 192u));
    const uint32_t plane_s  = (clamped_detail == 1u) ? 24u   : ((clamped_detail == 2u) ? 48u   : ((clamped_detail == 3u) ? 64u   : 96u));

    const size_t approx_tris =
        static_cast<size_t>(knot_u) * knot_v * 2u +
        static_cast<size_t>(ring_u) * ring_v * 6u +
        static_cast<size_t>(sph_u) * sph_v * 12u +
        static_cast<size_t>(col_u) * col_v * 12u +
        static_cast<size_t>(plane_s) * plane_s * 4u + 64u;
    scene.triangles.reserve(approx_tris);

    add_grid_plane(scene.triangles, {-8.0f, 0.0f, -8.0f}, {16.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 16.0f},
                   plane_s, plane_s, 4.0f, 0u);
    add_grid_plane(scene.triangles, {-8.0f, 0.0f, -5.5f}, {16.0f, 0.0f, 0.0f}, {0.0f, 8.0f, 0.0f},
                   plane_s, plane_s, 3.0f, 0u);

    const Vec3 hero_center{0.0f, 1.85f, 0.0f};
    add_torus_knot(scene.triangles, hero_center, 0.85f, 0.17f, knot_u, knot_v, 1u);
    add_torus_ring(scene.triangles, hero_center, 1.52f, 0.065f, 0.45f, 0.25f, ring_u, ring_v, 2u);
    add_torus_ring(scene.triangles, hero_center, 1.66f, 0.055f, -0.55f, 0.78f, ring_u, ring_v, 2u);
    add_torus_ring(scene.triangles, hero_center, 1.80f, 0.050f, 1.15f, -0.40f, ring_u, ring_v, 2u);

    for (uint32_t k = 0; k < 6u; ++k) {
        const float angle = (static_cast<float>(k) / 6.0f) * kTwoPi + 0.35f;
        float sa = 0.0f, ca = 0.0f;
        det_sincos(angle, sa, ca);
        const Vec3 sc{ca * 2.55f, 0.54f, sa * 2.55f};
        const uint32_t glass_mat = 3u + (k % 3u);
        add_uv_sphere(scene.triangles, sc, 0.52f, sph_u, sph_v, glass_mat);
    }

    const float col_z[3] = {-3.8f, -1.2f, 1.4f};
    for (int i = 0; i < 3; ++i) {
        add_fluted_column(scene.triangles, {-4.2f, 0.0f, col_z[i]}, 0.42f, 6.0f, col_u, col_v, 6u);
        add_fluted_column(scene.triangles, { 4.2f, 0.0f, col_z[i]}, 0.42f, 6.0f, col_u, col_v, 6u);
    }

    add_grid_plane(scene.triangles, {-3.4f, 5.8f, -1.8f}, {2.8f, 0.0f, 0.0f}, {0.0f, 0.0f, 3.6f}, 2u, 2u, 1.0f, 7u);
    add_grid_plane(scene.triangles, { 0.6f, 5.8f, -1.8f}, {2.8f, 0.0f, 0.0f}, {0.0f, 0.0f, 3.6f}, 2u, 2u, 1.0f, 8u);
    add_grid_plane(scene.triangles, {-5.6f, 1.2f, -2.0f}, {0.0f, 0.0f, 4.0f}, {0.0f, 1.6f, 0.0f}, 2u, 2u, 1.0f, 9u);

    scene.geometry_hash = compute_geometry_hash(scene.triangles);
    const auto t_gen1 = Clock::now();
    out_gen_ms = std::chrono::duration<double, std::milli>(t_gen1 - t_gen0).count();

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
    const auto t_bvh1 = Clock::now();
    out_bvh_ms = std::chrono::duration<double, std::milli>(t_bvh1 - t_bvh0).count();

    size_t tex_bytes = 0;
    for (const auto& tex : scene.textures) {
        tex_bytes += tex.rgb.size();
    }
    scene.memory_bytes =
        scene.triangles.size() * sizeof(Triangle) +
        scene.bvh_nodes.size() * sizeof(BvhNode) +
        scene.tri_indices.size() * sizeof(uint32_t) +
        tex_bytes;
    return scene;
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
