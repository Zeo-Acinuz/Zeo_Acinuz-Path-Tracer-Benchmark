#include "core/scene_generator.h"
#include "contracts/det_math.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>

#if defined(_MSC_VER)
#pragma fp_contract(off)
#elif defined(__clang__)
#pragma STDC FP_CONTRACT OFF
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


void add_octahedron(std::vector<Triangle>& tris,
                    const Vec3& center, float radius, uint32_t mat_id) {
    const Vec3 top = center + Vec3{0.0f,  radius, 0.0f};
    const Vec3 bot = center + Vec3{0.0f, -radius, 0.0f};
    const Vec3 ring[4] = {
        center + Vec3{ radius, 0.0f,    0.0f},
        center + Vec3{   0.0f, 0.0f,  radius},
        center + Vec3{-radius, 0.0f,    0.0f},
        center + Vec3{   0.0f, 0.0f, -radius}
    };
    const Vec3 n_ring[4] = {
        { 1.0f, 0.0f,  0.0f},
        { 0.0f, 0.0f,  1.0f},
        {-1.0f, 0.0f,  0.0f},
        { 0.0f, 0.0f, -1.0f}
    };
    const Vec3 n_top{0.0f,  1.0f, 0.0f};
    const Vec3 n_bot{0.0f, -1.0f, 0.0f};
    for (uint32_t i = 0; i < 4u; ++i) {
        const uint32_t j = (i + 1u) & 3u;
        Triangle tu{};
        tu.v0 = top; tu.v1 = ring[i]; tu.v2 = ring[j];
        tu.n0 = n_top; tu.n1 = n_ring[i]; tu.n2 = n_ring[j];
        tu.material_id = mat_id;
        tris.push_back(tu);
        Triangle tb{};
        tb.v0 = bot; tb.v1 = ring[j]; tb.v2 = ring[i];
        tb.n0 = n_bot; tb.n1 = n_ring[j]; tb.n2 = n_ring[i];
        tb.material_id = mat_id;
        tris.push_back(tb);
    }
}

} // namespace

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

void update_scene_memory_bytes(Scene& scene) {
    size_t tex_bytes = 0;
    for (const auto& tex : scene.textures) {
        tex_bytes += tex.rgb.size();
    }
    scene.memory_bytes =
        scene.triangles.size() * sizeof(Triangle) +
        scene.bvh_nodes.size() * sizeof(BvhNode) +
        scene.tri_indices.size() * sizeof(uint32_t) +
        tex_bytes;
}

Scene generate_benchmark_geometry(uint32_t detail_level, double& out_gen_ms) {
    using Clock = std::chrono::steady_clock;
    const auto t_gen0 = Clock::now();
    Scene scene{};
    const uint32_t clamped_detail = std::clamp(detail_level, 1u, 4u);

    // V2.0 Strict Lowest-Common-Denominator DDR5/LPDDR5 Cache Ladder
    // (Symmetric, Heterogeneous Hybrid P/E/LP-E, Mobile, and Many-Core Server CPUs):
    //   D1 = 32 KB L1D/L0D floor  (0 textures, streamlined faceted gallery, <= 20 KB scene)
    //   D2 = 128 KB L2 floor      (2x 32x32 RGB = 6 KB, full 21-object gallery, <= 105 KB) [Official]
    //   D3 = 4 MB L3/SLC floor    (2x 256x256 RGB = 384 KB, full 21-object gallery, <= 3.3 MB)
    //   D4 = > 512 MB DRAM spill  (2x 4096x4096 RGB = 96 MB, 4.48M tris, unchanged canonical D4)
    const uint32_t tex_size =
        (clamped_detail == 1u) ? 0u :
        ((clamped_detail == 2u) ? 32u :
        ((clamped_detail == 3u) ? 256u : 4096u));
    if (tex_size > 0u) {
        scene.textures.push_back(generate_stone_texture(tex_size));
        scene.textures.push_back(generate_metal_texture(tex_size));
    }

    const int32_t stone_tex_id = (tex_size > 0u) ? 0 : -1;
    const int32_t metal_tex_id = (tex_size > 0u) ? 1 : -1;

    scene.materials = {
        {MaterialType::Matte,    {0.78f, 0.78f, 0.80f}, {0.0f, 0.0f, 0.0f}, 0.35f, 1.50f, stone_tex_id},
        {MaterialType::MetalGGX, {0.95f, 0.72f, 0.36f}, {0.0f, 0.0f, 0.0f}, 0.12f, 1.50f, -1},
        {MaterialType::MetalGGX, {0.82f, 0.86f, 0.90f}, {0.0f, 0.0f, 0.0f}, 0.18f, 1.50f, metal_tex_id},
        {MaterialType::Glass,    {0.98f, 0.99f, 1.00f}, {0.0f, 0.0f, 0.0f}, 0.02f, 1.52f, -1},
        {MaterialType::Glass,    {0.68f, 0.98f, 0.82f}, {0.0f, 0.0f, 0.0f}, 0.02f, 1.52f, -1},
        {MaterialType::Glass,    {0.66f, 0.82f, 1.00f}, {0.0f, 0.0f, 0.0f}, 0.02f, 1.52f, -1},
        {MaterialType::Matte,    {0.62f, 0.60f, 0.58f}, {0.0f, 0.0f, 0.0f}, 0.50f, 1.50f, stone_tex_id},
        {MaterialType::Emissive, {1.00f, 1.00f, 1.00f}, {14.0f, 11.5f, 8.5f}, 0.0f, 1.0f, -1},
        {MaterialType::Emissive, {1.00f, 1.00f, 1.00f}, {8.5f, 12.0f, 15.0f}, 0.0f, 1.0f, -1},
        {MaterialType::Emissive, {1.00f, 1.00f, 1.00f}, {16.0f, 7.5f, 3.5f},  0.0f, 1.0f, -1}
    };

    const Vec3 hero_center{0.0f, 1.85f, 0.0f};

    if (clamped_detail == 1u) {
        // D1 (32 KB L1D/L0D Strict LCD): Streamlined faceted gallery (~118 tris, 0 textures)
        // Exercises all 4 BSDF types (Matte, MetalGGX, Glass, Emissive) while staying <= 20 KB total
        // across Scalar/SSE4.2/AVX2/AVX-512 (leaving >= 12 KB in 32 KB L1D for thread locals & stack).
        scene.triangles.reserve(128u);

        // Floor & back wall (4 tris, Matte)
        add_grid_plane(scene.triangles, {-8.0f, 0.0f, -8.0f}, {16.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 16.0f},
                       1u, 1u, 4.0f, 0u);
        add_grid_plane(scene.triangles, {-8.0f, 0.0f, -5.5f}, {16.0f, 0.0f, 0.0f}, {0.0f, 8.0f, 0.0f},
                       1u, 1u, 3.0f, 0u);

        // Hero gold MetalGGX torus knot (8x3 = 48 tris) + 1 brushed-metal ring (4x3 = 24 tris)
        add_torus_knot(scene.triangles, hero_center, 0.85f, 0.17f, 8u, 3u, 1u);
        add_torus_ring(scene.triangles, hero_center, 1.56f, 0.065f, 0.45f, 0.25f, 4u, 3u, 2u);

        // 3 Glass crystal octahedra (3 x 8 = 24 tris, exercising all 3 dielectric Glass materials)
        for (uint32_t k = 0; k < 3u; ++k) {
            const float angle = (static_cast<float>(k) / 3.0f) * kTwoPi + 0.35f;
            float sa = 0.0f, ca = 0.0f;
            det_sincos(angle, sa, ca);
            const Vec3 sc{ca * 2.35f, 0.54f, sa * 2.35f};
            add_octahedron(scene.triangles, sc, 0.54f, 3u + k);
        }

        // 2 Flanking stone pillars (2 x 3x1 = 12 tris, Matte stone)
        add_fluted_column(scene.triangles, {-4.2f, 0.0f, -1.2f}, 0.42f, 6.0f, 3u, 1u, 6u);
        add_fluted_column(scene.triangles, { 4.2f, 0.0f, -1.2f}, 0.42f, 6.0f, 3u, 1u, 6u);

        // 3 Area lights (3 x 1x1 = 6 tris, Emissive)
        add_grid_plane(scene.triangles, {-3.4f, 5.8f, -1.8f}, {2.8f, 0.0f, 0.0f}, {0.0f, 0.0f, 3.6f}, 1u, 1u, 1.0f, 7u);
        add_grid_plane(scene.triangles, { 0.6f, 5.8f, -1.8f}, {2.8f, 0.0f, 0.0f}, {0.0f, 0.0f, 3.6f}, 1u, 1u, 1.0f, 8u);
        add_grid_plane(scene.triangles, {-5.6f, 1.2f, -2.0f}, {0.0f, 0.0f, 4.0f}, {0.0f, 1.6f, 0.0f}, 1u, 1u, 1.0f, 9u);
    } else {
        // Full 21-object gallery for D2 (128 KB L2), D3 (4 MB L3), and D4 (DRAM)
        const uint32_t knot_u  = (clamped_detail == 2u) ? 16u : ((clamped_detail == 3u) ? 144u : 2560u);
        const uint32_t knot_v  = (clamped_detail == 2u) ? 4u  : ((clamped_detail == 3u) ? 24u  : 256u);
        const uint32_t ring_u  = (clamped_detail == 2u) ? 10u : ((clamped_detail == 3u) ? 72u  : 1280u);
        const uint32_t ring_v  = (clamped_detail == 2u) ? 3u  : ((clamped_detail == 3u) ? 16u  : 192u);
        const uint32_t sph_u   = (clamped_detail == 2u) ? 6u  : ((clamped_detail == 3u) ? 24u  : 320u);
        const uint32_t sph_v   = (clamped_detail == 2u) ? 3u  : ((clamped_detail == 3u) ? 16u  : 240u);
        const uint32_t col_u   = (clamped_detail == 2u) ? 4u  : ((clamped_detail == 3u) ? 24u  : 320u);
        const uint32_t col_v   = (clamped_detail == 2u) ? 1u  : ((clamped_detail == 3u) ? 10u  : 192u);
        const uint32_t plane_s = (clamped_detail == 2u) ? 1u  : ((clamped_detail == 3u) ? 8u   : 96u);
        const uint32_t light_s = (clamped_detail == 2u) ? 1u  : 2u;

        const size_t approx_tris =
            static_cast<size_t>(knot_u) * knot_v * 2u +
            static_cast<size_t>(ring_u) * ring_v * 6u +
            static_cast<size_t>(sph_u) * sph_v * 12u +
            static_cast<size_t>(col_u) * col_v * 12u +
            static_cast<size_t>(plane_s) * plane_s * 4u +
            static_cast<size_t>(light_s) * light_s * 6u + 16u;
        scene.triangles.reserve(approx_tris);

        add_grid_plane(scene.triangles, {-8.0f, 0.0f, -8.0f}, {16.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 16.0f},
                       plane_s, plane_s, 4.0f, 0u);
        add_grid_plane(scene.triangles, {-8.0f, 0.0f, -5.5f}, {16.0f, 0.0f, 0.0f}, {0.0f, 8.0f, 0.0f},
                       plane_s, plane_s, 3.0f, 0u);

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

        add_grid_plane(scene.triangles, {-3.4f, 5.8f, -1.8f}, {2.8f, 0.0f, 0.0f}, {0.0f, 0.0f, 3.6f}, light_s, light_s, 1.0f, 7u);
        add_grid_plane(scene.triangles, { 0.6f, 5.8f, -1.8f}, {2.8f, 0.0f, 0.0f}, {0.0f, 0.0f, 3.6f}, light_s, light_s, 1.0f, 8u);
        add_grid_plane(scene.triangles, {-5.6f, 1.2f, -2.0f}, {0.0f, 0.0f, 4.0f}, {0.0f, 1.6f, 0.0f}, light_s, light_s, 1.0f, 9u);
    }

    scene.geometry_hash = compute_geometry_hash(scene.triangles);
    update_scene_memory_bytes(scene);

    const auto t_gen1 = Clock::now();
    out_gen_ms = std::chrono::duration<double, std::milli>(t_gen1 - t_gen0).count();
    return scene;
}

} // namespace zapt
