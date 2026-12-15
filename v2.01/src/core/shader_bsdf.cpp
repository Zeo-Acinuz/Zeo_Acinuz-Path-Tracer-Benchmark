#include "core/shader_bsdf.h"
#include <algorithm>
#include <cmath>

#if defined(_MSC_VER)
#pragma fp_contract(off)
#elif defined(__clang__)
#pragma STDC FP_CONTRACT OFF
#endif

namespace zapt {
namespace {

constexpr float kPi = 3.14159265358979323846f;
constexpr float kTwoPi = 6.28318530717958647692f;

inline Vec3 sample_cosine_hemisphere_trig(const Vec3& n, float sp, float cp, float r2) {
    const float r = std::sqrt(r2);
    const float x = r * cp;
    const float y = r * sp;
    const float z = std::sqrt(std::max(0.0f, 1.0f - r2));
    Vec3 t{}, b{};
    build_onb(n, t, b);
    return normalize(t * x + b * y + n * z);
}

inline Vec3 sample_ggx_reflection_trig(const Vec3& wi, const Vec3& n, float roughness,
                                       float sp, float cp, float r2) {
    const float alpha = std::max(0.02f, roughness * roughness);
    const float cos_theta = std::sqrt((1.0f - r2) / (1.0f + (alpha * alpha - 1.0f) * r2));
    const float sin_theta = std::sqrt(std::max(0.0f, 1.0f - cos_theta * cos_theta));
    Vec3 t{}, b{};
    build_onb(n, t, b);
    const Vec3 h = normalize(t * (sin_theta * cp) + b * (sin_theta * sp) + n * cos_theta);
    return normalize(reflect(wi, h));
}

bool shade_surface_common(const Scene& scene,
                          uint32_t material_id,
                          const Vec3& interp_n,
                          float tex_u,
                          float tex_v,
                          const Ray& ray,
                          float hit_t,
                          bool use_pretrig,
                          float pre_sp,
                          float pre_cp,
                          float pre_r2,
                          Vec3& throughput,
                          Pcg32& rng,
                          Vec3& out_emission,
                          Ray& out_next_ray) {
    const Material& mat = scene.materials[material_id];
    const Vec3 n = normalize(interp_n);
    const bool front_face = dot(ray.dir, n) < 0.0f;
    const Vec3 ff_n = front_face ? n : -n;
    const Vec3 hit_pos = ray.origin + ray.dir * hit_t;

    if (mat.type == MaterialType::Emissive) {
        out_emission = throughput * mat.emission;
        return false;
    }

    Vec3 base_color = mat.albedo;
    if (mat.texture_id >= 0 && static_cast<size_t>(mat.texture_id) < scene.textures.size()) {
        base_color *= scene.textures[static_cast<size_t>(mat.texture_id)].sample(tex_u, tex_v);
    }

    Vec3 next_dir{};
    Vec3 next_origin = hit_pos + ff_n * 0.0005f;
    if (mat.type == MaterialType::Matte) {
        next_dir = use_pretrig
            ? sample_cosine_hemisphere_trig(ff_n, pre_sp, pre_cp, pre_r2)
            : sample_cosine_hemisphere(ff_n, rng);
        throughput *= base_color;
    } else if (mat.type == MaterialType::MetalGGX) {
        next_dir = use_pretrig
            ? sample_ggx_reflection_trig(ray.dir, ff_n, mat.roughness, pre_sp, pre_cp, pre_r2)
            : sample_ggx_reflection(ray.dir, ff_n, mat.roughness, rng);
        if (dot(next_dir, ff_n) <= 0.0f) {
            next_dir = normalize(reflect(ray.dir, ff_n));
        }
        throughput *= base_color;
    } else {
        const float ratio = front_face ? (1.0f / mat.ior) : mat.ior;
        const float cos_theta = std::min(dot(-ray.dir, ff_n), 1.0f);
        const float sin_theta = std::sqrt(std::max(0.0f, 1.0f - cos_theta * cos_theta));
        const bool cannot_refract = (ratio * sin_theta) > 1.0f;
        const float fresnel = schlick_fresnel(cos_theta, mat.ior);
        if (cannot_refract || fresnel > rng.next_float()) {
            next_dir = normalize(reflect(ray.dir, ff_n));
            next_origin = hit_pos + ff_n * 0.0005f;
        } else {
            next_dir = refract_vec(ray.dir, ff_n, ratio);
            next_origin = hit_pos - ff_n * 0.0005f;
            throughput *= base_color;
        }
    }

    out_next_ray = make_ray(next_origin, next_dir);
    return true;
}

} // namespace

CameraBasis make_camera_basis(uint32_t width, uint32_t height) {
    CameraBasis cam{};
    cam.pos = {0.0f, 2.35f, 6.20f};
    const Vec3 cam_target{0.0f, 1.55f, 0.0f};
    const Vec3 cam_up{0.0f, 1.0f, 0.0f};
    const float vfov_deg = 42.0f;
    const float aspect = static_cast<float>(width) / static_cast<float>(height);
    float s_hfov = 0.0f, c_hfov = 0.0f;
    det_sincos((vfov_deg * 0.5f) * (kPi / 180.0f), s_hfov, c_hfov);
    cam.half_h = s_hfov / c_hfov;
    cam.half_w = aspect * cam.half_h;
    cam.fwd = normalize(cam_target - cam.pos);
    cam.right = normalize(cross(cam.fwd, cam_up));
    cam.up = cross(cam.right, cam.fwd);
    cam.inv_w = 1.0f / static_cast<float>(width);
    cam.inv_h = 1.0f / static_cast<float>(height);
    return cam;
}

void build_onb(const Vec3& n, Vec3& tangent, Vec3& bitangent) {
    if (std::fabs(n.x) > 0.9f) {
        tangent = normalize(cross({0.0f, 1.0f, 0.0f}, n));
    } else {
        tangent = normalize(cross({1.0f, 0.0f, 0.0f}, n));
    }
    bitangent = cross(n, tangent);
}

Vec3 sample_cosine_hemisphere(const Vec3& n, Pcg32& rng) {
    const float r1 = rng.next_float();
    const float r2 = rng.next_float();
    float sp = 0.0f, cp = 0.0f;
    det_sincos(kTwoPi * r1, sp, cp);
    const float r = std::sqrt(r2);
    const float x = r * cp;
    const float y = r * sp;
    const float z = std::sqrt(std::max(0.0f, 1.0f - r2));
    Vec3 t{}, b{};
    build_onb(n, t, b);
    return normalize(t * x + b * y + n * z);
}

Vec3 sample_ggx_reflection(const Vec3& wi, const Vec3& n, float roughness, Pcg32& rng) {
    const float alpha = std::max(0.02f, roughness * roughness);
    const float r1 = rng.next_float();
    const float r2 = rng.next_float();
    float sp = 0.0f, cp = 0.0f;
    det_sincos(kTwoPi * r1, sp, cp);
    const float cos_theta = std::sqrt((1.0f - r2) / (1.0f + (alpha * alpha - 1.0f) * r2));
    const float sin_theta = std::sqrt(std::max(0.0f, 1.0f - cos_theta * cos_theta));
    Vec3 t{}, b{};
    build_onb(n, t, b);
    const Vec3 h = normalize(t * (sin_theta * cp) + b * (sin_theta * sp) + n * cos_theta);
    return normalize(reflect(wi, h));
}

float schlick_fresnel(float cosine, float ior) {
    float r0 = (1.0f - ior) / (1.0f + ior);
    r0 = r0 * r0;
    const float m = clamp01(1.0f - cosine);
    const float m2 = m * m;
    return r0 + (1.0f - r0) * (m2 * m2 * m);
}

Vec3 refract_vec(const Vec3& uv, const Vec3& n, float etai_over_etat) {
    const float cos_theta = std::min(dot(-uv, n), 1.0f);
    const Vec3 r_out_perp = (uv + n * cos_theta) * etai_over_etat;
    const float k = std::max(0.0f, 1.0f - length_sq(r_out_perp));
    const Vec3 r_out_parallel = n * (-std::sqrt(k));
    return normalize(r_out_perp + r_out_parallel);
}

bool shade_hit_cold(const Scene& scene,
                    const ColdShade* cold_shade,
                    const Ray& ray,
                    const CompactHit& hit,
                    Vec3& throughput,
                    Pcg32& rng,
                    Vec3& out_emission,
                    Ray& out_next_ray) {
    const ColdShade& cs = cold_shade[hit.tri_id];
    const float w = 1.0f - hit.u - hit.v;
    const Vec3 interp_n{
        cs.n0x * w + cs.n1x * hit.u + cs.n2x * hit.v,
        cs.n0y * w + cs.n1y * hit.u + cs.n2y * hit.v,
        cs.n0z * w + cs.n1z * hit.u + cs.n2z * hit.v
    };
    const float tu = cs.u0 * w + cs.u1 * hit.u + cs.u2 * hit.v;
    const float tv = cs.v0_uv * w + cs.v1_uv * hit.u + cs.v2_uv * hit.v;
    return shade_surface_common(
        scene, cs.material_id, interp_n, tu, tv,
        ray, hit.t, false, 0.0f, 0.0f, 0.0f,
        throughput, rng, out_emission, out_next_ray);
}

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
                            Ray& out_next_ray) {
    const ColdShade& cs = cold_shade[hit.tri_id];
    const float w = 1.0f - hit.u - hit.v;
    const Vec3 interp_n{
        cs.n0x * w + cs.n1x * hit.u + cs.n2x * hit.v,
        cs.n0y * w + cs.n1y * hit.u + cs.n2y * hit.v,
        cs.n0z * w + cs.n1z * hit.u + cs.n2z * hit.v
    };
    const float tu = cs.u0 * w + cs.u1 * hit.u + cs.u2 * hit.v;
    const float tv = cs.v0_uv * w + cs.v1_uv * hit.u + cs.v2_uv * hit.v;
    return shade_surface_common(
        scene, cs.material_id, interp_n, tu, tv,
        ray, hit.t, true, pre_sp, pre_cp, pre_r2,
        throughput, rng, out_emission, out_next_ray);
}

bool shade_hit_triangle(const Scene& scene,
                        const Triangle& tri,
                        const Ray& ray,
                        float hit_t,
                        float hit_u,
                        float hit_v,
                        Vec3& throughput,
                        Pcg32& rng,
                        Vec3& out_emission,
                        Ray& out_next_ray) {
    const float w = 1.0f - hit_u - hit_v;
    const Vec3 interp_n = tri.n0 * w + tri.n1 * hit_u + tri.n2 * hit_v;
    const float tu = tri.u0 * w + tri.u1 * hit_u + tri.u2 * hit_v;
    const float tv = tri.v0_uv * w + tri.v1_uv * hit_u + tri.v2_uv * hit_v;
    return shade_surface_common(
        scene, tri.material_id, interp_n, tu, tv,
        ray, hit_t, false, 0.0f, 0.0f, 0.0f,
        throughput, rng, out_emission, out_next_ray);
}

} // namespace zapt
