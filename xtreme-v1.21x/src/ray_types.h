#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

namespace zapt {

struct Vec3 {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
    Vec3 operator+(const Vec3& b) const { return {x + b.x, y + b.y, z + b.z}; }
    Vec3 operator-(const Vec3& b) const { return {x - b.x, y - b.y, z - b.z}; }
    Vec3 operator*(const Vec3& b) const { return {x * b.x, y * b.y, z * b.z}; }
    Vec3 operator*(float s) const { return {x * s, y * s, z * s}; }
    Vec3 operator/(float s) const { const float inv = 1.0f / s; return {x * inv, y * inv, z * inv}; }
    Vec3 operator-() const { return {-x, -y, -z}; }
    Vec3& operator+=(const Vec3& b) { x += b.x; y += b.y; z += b.z; return *this; }
    Vec3& operator*=(const Vec3& b) { x *= b.x; y *= b.y; z *= b.z; return *this; }
    Vec3& operator*=(float s) { x *= s; y *= s; z *= s; return *this; }
    float operator[](int i) const { return (i == 0) ? x : ((i == 1) ? y : z); }
};

inline Vec3 operator*(float s, const Vec3& v) { return {v.x * s, v.y * s, v.z * s}; }
inline float dot(const Vec3& a, const Vec3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline Vec3 cross(const Vec3& a, const Vec3& b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
inline float length_sq(const Vec3& v) { return dot(v, v); }
inline float length(const Vec3& v) { return std::sqrt(length_sq(v)); }
inline Vec3 normalize(const Vec3& v) {
    const float len_sq = length_sq(v);
    if (len_sq <= 1e-20f) {
        return {0.0f, 1.0f, 0.0f};
    }
    return v * (1.0f / std::sqrt(len_sq));
}
inline Vec3 reflect(const Vec3& v, const Vec3& n) { return v - n * (2.0f * dot(v, n)); }
inline Vec3 min_vec(const Vec3& a, const Vec3& b) {
    return {std::min(a.x, b.x), std::min(a.y, b.y), std::min(a.z, b.z)};
}
inline Vec3 max_vec(const Vec3& a, const Vec3& b) {
    return {std::max(a.x, b.x), std::max(a.y, b.y), std::max(a.z, b.z)};
}
inline float clamp01(float v) { return std::clamp(v, 0.0f, 1.0f); }

struct Ray {
    Vec3 origin{};
    Vec3 dir{};
    Vec3 inv_dir{};
};

inline Ray make_ray(const Vec3& o, const Vec3& d) {
    const Vec3 nd = normalize(d);
    auto safe_inv = [](float c) -> float {
        if (std::fabs(c) < 1e-8f) {
            return (c < 0.0f) ? -1e8f : 1e8f;
        }
        return 1.0f / c;
    };
    return {o, nd, {safe_inv(nd.x), safe_inv(nd.y), safe_inv(nd.z)}};
}

struct AABB {
    Vec3 bmin{ 1e30f,  1e30f,  1e30f};
    Vec3 bmax{-1e30f, -1e30f, -1e30f};
    void expand(const Vec3& p) {
        bmin = min_vec(bmin, p);
        bmax = max_vec(bmax, p);
    }
    void expand(const AABB& other) {
        bmin = min_vec(bmin, other.bmin);
        bmax = max_vec(bmax, other.bmax);
    }
    float surface_area() const {
        const Vec3 e = bmax - bmin;
        if (e.x <= 0.0f && e.y <= 0.0f && e.z <= 0.0f) {
            return 0.0f;
        }
        return 2.0f * (e.x * e.y + e.y * e.z + e.z * e.x);
    }
};

struct Pcg32 {
    uint64_t state = 0x853c49e6748fea9bull;
    uint64_t inc   = 0xda3e39cb94b95bdbull;
    void seed(uint64_t init_state, uint64_t init_seq) {
        state = 0u;
        inc = (init_seq << 1u) | 1u;
        (void)next_u32();
        state += init_state;
        (void)next_u32();
    }
    uint32_t next_u32() {
        const uint64_t oldstate = state;
        state = oldstate * 6364136223846793005ull + inc;
        const uint32_t xorshifted = static_cast<uint32_t>(((oldstate >> 18u) ^ oldstate) >> 27u);
        const uint32_t rot = static_cast<uint32_t>(oldstate >> 59u);
        return (xorshifted >> rot) | (xorshifted << ((0u - rot) & 31u));
    }
    float next_float() {
        return static_cast<float>(next_u32() >> 8u) * (1.0f / 16777216.0f);
    }
};

enum class MaterialType : uint8_t {
    Matte    = 0,
    MetalGGX = 1,
    Glass    = 2,
    Emissive = 3
};

struct Material {
    MaterialType type = MaterialType::Matte;
    Vec3 albedo{0.8f, 0.8f, 0.8f};
    Vec3 emission{0.0f, 0.0f, 0.0f};
    float roughness = 0.25f;
    float ior = 1.5f;
    int32_t texture_id = -1;
};

struct Texture2D {
    uint32_t width = 0;
    uint32_t height = 0;
    std::vector<uint8_t> rgb;
    Vec3 sample(float u, float v) const {
        if (width == 0u || height == 0u || rgb.empty()) {
            return {1.0f, 1.0f, 1.0f};
        }
        const float fu = u - std::floor(u);
        const float fv = v - std::floor(v);
        const uint32_t px = std::min(static_cast<uint32_t>(fu * static_cast<float>(width)), width - 1u);
        const uint32_t py = std::min(static_cast<uint32_t>(fv * static_cast<float>(height)), height - 1u);
        const size_t idx = (static_cast<size_t>(py) * static_cast<size_t>(width) + static_cast<size_t>(px)) * 3u;
        constexpr float inv255 = 1.0f / 255.0f;
        return {
            static_cast<float>(rgb[idx + 0u]) * inv255,
            static_cast<float>(rgb[idx + 1u]) * inv255,
            static_cast<float>(rgb[idx + 2u]) * inv255
        };
    }
};

struct Triangle {
    Vec3 v0{}, v1{}, v2{};
    Vec3 n0{}, n1{}, n2{};
    float u0 = 0.0f, v0_uv = 0.0f;
    float u1 = 0.0f, v1_uv = 0.0f;
    float u2 = 0.0f, v2_uv = 0.0f;
    uint32_t material_id = 0;
};

struct alignas(32) BvhNode {
    float bmin[3]{};
    uint32_t left_or_first = 0;
    float bmax[3]{};
    uint32_t tri_count = 0;
};
static_assert(sizeof(BvhNode) == 32, "BvhNode must be 32 bytes");

struct HitRecord {
    float t = 1e30f;
    float u = 0.0f;
    float v = 0.0f;
    uint32_t tri_index = 0;
    bool hit = false;
};

struct Scene {
    std::vector<Triangle> triangles;
    std::vector<Material> materials;
    std::vector<Texture2D> textures;
    std::vector<BvhNode> bvh_nodes;
    std::vector<uint32_t> tri_indices;
    uint64_t geometry_hash = 0;
    size_t memory_bytes = 0;
};

struct RenderConfig {
    uint32_t width = 1920;
    uint32_t height = 1080;
    uint32_t spp = 16;
    uint32_t max_bounces = 6;
    uint32_t scene_detail = 1;
};

Scene build_benchmark_scene(uint32_t detail_level, double& out_gen_ms, double& out_bvh_ms);
bool intersect_bvh(const Scene& scene, const Ray& ray, HitRecord& out_hit);
void render_scalar_reference(const Scene& scene,
                             const RenderConfig& cfg,
                             std::vector<uint8_t>& out_rgb24,
                             double& out_render_ms);
bool write_bmp24(const std::string& path,
                 uint32_t width,
                 uint32_t height,
                 const std::vector<uint8_t>& rgb24);

} // namespace zapt
