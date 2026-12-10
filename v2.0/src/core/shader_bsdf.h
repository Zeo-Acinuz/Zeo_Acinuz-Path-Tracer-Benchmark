#pragma once
#include "contracts/types.h"
#include "contracts/accel_types.h"
#include "contracts/det_math.h"
#include <cstdint>

namespace zapt {

struct CameraBasis {
    Vec3 pos{0.0f, 2.35f, 6.20f};
    Vec3 fwd{};
    Vec3 right{};
    Vec3 up{};
    float half_w = 0.0f;
    float half_h = 0.0f;
    float inv_w = 0.0f;
    float inv_h = 0.0f;
};

inline SingleRay to_single_ray(const Ray& r) {
    return {r.origin.x, r.origin.y, r.origin.z,
            r.dir.x, r.dir.y, r.dir.z,
            r.inv_dir.x, r.inv_dir.y, r.inv_dir.z};
}

inline Vec3 env_background(const Vec3& dir) {
    const float t = clamp01(0.5f * (dir.y + 1.0f));
    const Vec3 bottom{0.04f, 0.045f, 0.06f};
    const Vec3 top{0.10f, 0.14f, 0.22f};
    return bottom * (1.0f - t) + top * t;
}

inline Vec3 filmic_tonemap(const Vec3& x) {
    auto curve = [](float v) -> float {
        const float a = 2.51f;
        const float b = 0.03f;
        const float c = 2.43f;
        const float d = 0.59f;
        const float e = 0.14f;
        return clamp01((v * (a * v + b)) / (v * (c * v + d) + e));
    };
    return {curve(x.x), curve(x.y), curve(x.z)};
}

inline void encode_pixel_rgb24(const Vec3& accum,
                               float inv_spp,
                               uint8_t& out_r,
                               uint8_t& out_g,
                               uint8_t& out_b) {
    Vec3 col = filmic_tonemap(accum * inv_spp);
    col.x = det_gamma_22(col.x);
    col.y = det_gamma_22(col.y);
    col.z = det_gamma_22(col.z);
    out_r = static_cast<uint8_t>(clamp01(col.x) * 255.0f + 0.5f);
    out_g = static_cast<uint8_t>(clamp01(col.y) * 255.0f + 0.5f);
    out_b = static_cast<uint8_t>(clamp01(col.z) * 255.0f + 0.5f);
}

CameraBasis make_camera_basis(uint32_t width, uint32_t height);

void build_onb(const Vec3& n, Vec3& tangent, Vec3& bitangent);
Vec3 sample_cosine_hemisphere(const Vec3& n, Pcg32& rng);
Vec3 sample_ggx_reflection(const Vec3& wi, const Vec3& n, float roughness, Pcg32& rng);
float schlick_fresnel(float cosine, float ior);
Vec3 refract_vec(const Vec3& uv, const Vec3& n, float etai_over_etat);

// Shades a CompactHit using the leaf-ordered ColdShade table (used by Scalar & Spot-Verify paths).
bool shade_hit_cold(const Scene& scene,
                    const ColdShade* cold_shade,
                    const Ray& ray,
                    const CompactHit& hit,
                    Vec3& throughput,
                    Pcg32& rng,
                    Vec3& out_emission,
                    Ray& out_next_ray);

// Wavefront SIMD BSDF shade entry: accepts precomputed (sin(2pi*r1), cos(2pi*r1), r2) from
// det_sincos_batch_* for Matte & MetalGGX hits while preserving 0-ULP parity with shade_hit_cold().
bool shade_hit_cold_pretrig(const Scene& scene,
                            const ColdShade* cold_shade,
                            const Ray& ray,
                            const CompactHit& hit,
                            float pre_sp,
                            float pre_cp,
                            float pre_r2,
                            Vec3& throughput,
                            Pcg32& rng,
                            Vec3& out_emission,
                            Ray& out_next_ray);

// Shades a reference Triangle HitRecord using the exact same BSDF math (used by render_scalar_reference).
bool shade_hit_triangle(const Scene& scene,
                        const Triangle& tri,
                        const Ray& ray,
                        float hit_t,
                        float hit_u,
                        float hit_v,
                        Vec3& throughput,
                        Pcg32& rng,
                        Vec3& out_emission,
                        Ray& out_next_ray);

} // namespace zapt
