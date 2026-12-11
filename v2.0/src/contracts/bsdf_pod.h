#pragma once
// ============================================================================
// Pure-POD, Zero-STL, Internal-Linkage (static inline) BSDF & Bucket Contract
// ============================================================================
// Included by isolated SIMD translation units (isa_scalar, isa_sse42, isa_avx2,
// isa_avx512) under #pragma fp_contract(off).
//
// CRITICAL x86-AGNOSTIC SAFETY GUARANTEE (Hybrid & Non-AVX-512 CPUs):
//   - Zero STL headers (<vector>, <algorithm>, <cmath>) -> zero COMDAT leakage.
//   - Every helper is `static inline` (internal linkage) -> each ISA .obj owns
//     its private machine code; MSVC linker can NEVER fold an /arch:AVX512
//     symbol into baseline x64 or SSE4.2/AVX2 code paths.
//   - Uses baseline SSE1 `_mm_sqrt_ss` (IEEE-754 exact 0-ULP match with std::sqrt)
//     and exact IEEE-754 bit-manipulation `pod_floorf` (no CRT dispatch).
// ============================================================================

#include "contracts/accel_types.h"
#include <cstdint>
#include <cstring>
#if defined(__x86_64__) || defined(_M_X64) || defined(__i386__) || defined(_M_IX86)
#include <xmmintrin.h> // Baseline x86 SSE1 (_mm_sqrt_ss)
#elif defined(_MSC_VER) && defined(_M_ARM64)
#include <arm64_neon.h> // MSVC ARM64 AdvSIMD (vsqrt_f32)
#elif defined(__aarch64__)
#include <arm_neon.h>   // GCC/Clang AArch64 AdvSIMD (vsqrt_f32)
#endif

#if defined(_MSC_VER)
#pragma fp_contract(off)
#elif defined(__clang__)
#pragma STDC FP_CONTRACT OFF
#endif

namespace zapt {

// Pure-POD mirror of Material / Texture / Camera / Bucket task (zero std::vector)
struct MaterialPod {
    uint8_t type;       // 0=Matte, 1=MetalGGX, 2=Glass, 3=Emissive
    uint8_t pad[3];
    float albedo_x, albedo_y, albedo_z;
    float emit_x, emit_y, emit_z;
    float roughness;
    float ior;
    int32_t texture_id;
};

struct TexturePodView {
    uint32_t width;
    uint32_t height;
    const uint8_t* rgb;
};

struct CameraPod {
    float pos_x, pos_y, pos_z;
    float fwd_x, fwd_y, fwd_z;
    float right_x, right_y, right_z;
    float up_x, up_y, up_z;
    float half_w;
    float half_h;
    float inv_w;
    float inv_h;
};

struct BucketTaskPod {
    AccelView accel;
    const ColdShade* cold_shade;
    const MaterialPod* materials;
    uint32_t material_count;
    const TexturePodView* textures;
    uint32_t texture_count;
    CameraPod cam;
    uint32_t img_w;
    uint32_t img_h;
    uint32_t spp;
    uint32_t max_bounces;
    float inv_spp;
    uint32_t x0, y0, x1, y1;
    uint8_t* local_rgb;
    uint8_t* dst_rgb24;
    bool (*poll_cancel_fn)(const void*);     // UB-free cancel callback (checked per micro-tile & every 64 spp)
    const void* cancel_ctx;
};

struct PodVec3 {
    float x, y, z;
};

struct PodRay {
    PodVec3 origin;
    PodVec3 dir;
    PodVec3 inv_dir;
};

struct PodPcg32 {
    uint64_t state;
    uint64_t inc;
};

static constexpr uint8_t kPodMortonX[16] = {0, 1, 0, 1, 2, 3, 2, 3, 0, 1, 0, 1, 2, 3, 2, 3};
static constexpr uint8_t kPodMortonY[16] = {0, 0, 1, 1, 0, 0, 1, 1, 2, 2, 3, 3, 2, 2, 3, 3};
static constexpr float kPodTwoPi = 6.28318530717958647692f;

static inline float pod_fabsf(float x) {
    uint32_t b = 0u;
    std::memcpy(&b, &x, 4u);
    b &= 0x7FFFFFFFu;
    float out = 0.0f;
    std::memcpy(&out, &b, 4u);
    return out;
}

static inline float pod_sqrtf(float x) {
#if defined(__x86_64__) || defined(_M_X64) || defined(__i386__) || defined(_M_IX86)
    return _mm_cvtss_f32(_mm_sqrt_ss(_mm_set_ss(x)));
#elif defined(__aarch64__) || defined(_M_ARM64)
    const float32x2_t vx = vdup_n_f32(x);
    return vget_lane_f32(vsqrt_f32(vx), 0);
#else
    return __builtin_sqrtf(x);
#endif
}

static inline float pod_minf(float a, float b) { return (a < b) ? a : b; }
static inline float pod_maxf(float a, float b) { return (a > b) ? a : b; }
static inline float pod_clamp01(float v) { return (v < 0.0f) ? 0.0f : ((v > 1.0f) ? 1.0f : v); }

// Exact IEEE-754 float32 floor without CRT call (exact for |x| < 2^23, returns x for |x| >= 2^23)
static inline float pod_floorf(float x) {
    const float ax = pod_fabsf(x);
    if (!(ax < 8388608.0f)) {
        return x;
    }
    const int32_t i = static_cast<int32_t>(x);
    const float fi = static_cast<float>(i);
    return (x < fi) ? (fi - 1.0f) : fi;
}

static inline PodVec3 pv_add(PodVec3 a, PodVec3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
static inline PodVec3 pv_sub(PodVec3 a, PodVec3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
static inline PodVec3 pv_mul(PodVec3 a, PodVec3 b) { return {a.x * b.x, a.y * b.y, a.z * b.z}; }
static inline PodVec3 pv_scale(PodVec3 a, float s) { return {a.x * s, a.y * s, a.z * s}; }
static inline PodVec3 pv_neg(PodVec3 a) { return {-a.x, -a.y, -a.z}; }
static inline float pv_dot(PodVec3 a, PodVec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
static inline PodVec3 pv_cross(PodVec3 a, PodVec3 b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}

static inline PodVec3 pv_normalize(PodVec3 v) {
    const float lsq = pv_dot(v, v);
    if (lsq <= 1e-20f) {
        return {0.0f, 1.0f, 0.0f};
    }
    return pv_scale(v, 1.0f / pod_sqrtf(lsq));
}

static inline PodVec3 pv_reflect(PodVec3 v, PodVec3 n) {
    return pv_sub(v, pv_scale(n, 2.0f * pv_dot(v, n)));
}

static inline float pod_safe_inv(float c) {
    if (pod_fabsf(c) < 1e-8f) {
        return (c < 0.0f) ? -1e8f : 1e8f;
    }
    return 1.0f / c;
}

static inline PodRay pod_make_ray(PodVec3 o, PodVec3 d) {
    const PodVec3 nd = pv_normalize(d);
    return {o, nd, {pod_safe_inv(nd.x), pod_safe_inv(nd.y), pod_safe_inv(nd.z)}};
}

static inline SingleRay pod_to_single_ray(const PodRay& r) {
    return {r.origin.x, r.origin.y, r.origin.z,
            r.dir.x, r.dir.y, r.dir.z,
            r.inv_dir.x, r.inv_dir.y, r.inv_dir.z};
}

static inline uint32_t pod_pcg_next_u32(PodPcg32& rng) {
    const uint64_t oldstate = rng.state;
    rng.state = oldstate * 6364136223846793005ull + rng.inc;
    const uint32_t xorshifted = static_cast<uint32_t>(((oldstate >> 18u) ^ oldstate) >> 27u);
    const uint32_t rot = static_cast<uint32_t>(oldstate >> 59u);
    return (xorshifted >> rot) | (xorshifted << ((0u - rot) & 31u));
}

static inline void pod_pcg_seed(PodPcg32& rng, uint64_t init_state, uint64_t init_seq) {
    rng.state = 0u;
    rng.inc = (init_seq << 1u) | 1u;
    (void)pod_pcg_next_u32(rng);
    rng.state += init_state;
    (void)pod_pcg_next_u32(rng);
}

static inline float pod_pcg_next_float(PodPcg32& rng) {
    return static_cast<float>(pod_pcg_next_u32(rng) >> 8u) * (1.0f / 16777216.0f);
}

static inline void pod_det_sincos(float x, float& out_s, float& out_c) {
    constexpr float kInvHalfPi = 0.63661977236758134308f;
    constexpr float kHalfPiHi  = 1.5703125f;
    constexpr float kHalfPiMid = 4.837512969970703e-4f;
    constexpr float kHalfPiLo  = 7.549789948768648e-8f;

    const float kf = pod_floorf(x * kInvHalfPi + 0.5f);
    const int32_t q = static_cast<int32_t>(kf);
    const float r = ((x - kf * kHalfPiHi) - kf * kHalfPiMid) - kf * kHalfPiLo;
    const float r2 = r * r;

    const float s_poly = r + (r * r2) * (-1.66666667e-1f +
        r2 * (8.33333333e-3f + r2 * (-1.98412698e-4f + r2 * 2.75573192e-6f)));
    const float c_poly = 1.0f + r2 * (-0.5f +
        r2 * (4.16666667e-2f + r2 * (-1.38888889e-3f + r2 * 2.48015873e-5f)));

    switch (q & 3) {
        case 0:  out_s =  s_poly; out_c =  c_poly; break;
        case 1:  out_s =  c_poly; out_c = -s_poly; break;
        case 2:  out_s = -s_poly; out_c = -c_poly; break;
        default: out_s = -c_poly; out_c =  s_poly; break;
    }
}

static inline float pod_det_log2f(float x) {
    if (x <= 0.0f) return -126.0f;
    uint32_t bits = 0u;
    std::memcpy(&bits, &x, 4u);
    int32_t exp = static_cast<int32_t>((bits >> 23u) & 0xFFu) - 127;
    const uint32_t mant_bits = (bits & 0x007FFFFFu) | 0x3F800000u;
    float m = 1.0f;
    std::memcpy(&m, &mant_bits, 4u);
    if (m > 1.41421356f) {
        m *= 0.5f;
        exp += 1;
    }
    const float y = (m - 1.0f) / (m + 1.0f);
    const float y2 = y * y;
    const float p = 1.0f + y2 * (0.33333333f + y2 * (0.20000000f + y2 * (0.14285714f + y2 * 0.11111111f)));
    const float ln_m = 2.0f * y * p;
    constexpr float kLog2E = 1.4426950408889634f;
    return static_cast<float>(exp) + ln_m * kLog2E;
}

static inline float pod_det_exp2f(float x) {
    if (x < -126.0f) return 0.0f;
    if (x >  127.0f) return 1e38f;
    const float kf = pod_floorf(x + 0.5f);
    const int32_t k = static_cast<int32_t>(kf);
    const float f = x - kf;
    constexpr float kLn2 = 0.6931471805599453f;
    const float z = f * kLn2;
    const float ez = 1.0f + z * (1.0f + z * (0.5f + z * (0.16666667f +
        z * (4.16666667e-2f + z * (8.33333333e-3f + z * (1.38888889e-3f + z * 1.98412698e-4f))))));
    const uint32_t scale_bits = static_cast<uint32_t>(k + 127) << 23u;
    float scale = 1.0f;
    std::memcpy(&scale, &scale_bits, 4u);
    return ez * scale;
}

static inline float pod_det_gamma_22(float x) {
    if (x <= 0.0f) return 0.0f;
    if (x >= 1.0f) return 1.0f;
    constexpr float kInvGamma = 1.0f / 2.2f;
    return pod_det_exp2f(pod_det_log2f(x) * kInvGamma);
}

static inline PodVec3 pod_env_background(PodVec3 dir) {
    const float t = pod_clamp01(0.5f * (dir.y + 1.0f));
    const float omt = 1.0f - t;
    return {
        0.04f  * omt + 0.10f * t,
        0.045f * omt + 0.14f * t,
        0.06f  * omt + 0.22f * t
    };
}

static inline float pod_filmic_scalar(float v) {
    return pod_clamp01((v * (2.51f * v + 0.03f)) / (v * (2.43f * v + 0.59f) + 0.14f));
}

static inline void pod_encode_pixel_rgb24(PodVec3 accum, float inv_spp,
                                          uint8_t& out_r, uint8_t& out_g, uint8_t& out_b) {
    const float rx = pod_det_gamma_22(pod_filmic_scalar(accum.x * inv_spp));
    const float gx = pod_det_gamma_22(pod_filmic_scalar(accum.y * inv_spp));
    const float bx = pod_det_gamma_22(pod_filmic_scalar(accum.z * inv_spp));
    out_r = static_cast<uint8_t>(pod_clamp01(rx) * 255.0f + 0.5f);
    out_g = static_cast<uint8_t>(pod_clamp01(gx) * 255.0f + 0.5f);
    out_b = static_cast<uint8_t>(pod_clamp01(bx) * 255.0f + 0.5f);
}

static inline PodVec3 pod_sample_tex(const TexturePodView& tex, float u, float v) {
    if (tex.width == 0u || tex.height == 0u || tex.rgb == nullptr) {
        return {1.0f, 1.0f, 1.0f};
    }
    const float fu = u - pod_floorf(u);
    const float fv = v - pod_floorf(v);
    uint32_t px = static_cast<uint32_t>(fu * static_cast<float>(tex.width));
    uint32_t py = static_cast<uint32_t>(fv * static_cast<float>(tex.height));
    if (px >= tex.width)  px = tex.width - 1u;
    if (py >= tex.height) py = tex.height - 1u;
    const size_t idx = (static_cast<size_t>(py) * static_cast<size_t>(tex.width) + static_cast<size_t>(px)) * 3u;
    constexpr float inv255 = 1.0f / 255.0f;
    return {
        static_cast<float>(tex.rgb[idx + 0u]) * inv255,
        static_cast<float>(tex.rgb[idx + 1u]) * inv255,
        static_cast<float>(tex.rgb[idx + 2u]) * inv255
    };
}

static inline void pod_build_onb(PodVec3 n, PodVec3& tangent, PodVec3& bitangent) {
    if (pod_fabsf(n.x) > 0.9f) {
        tangent = pv_normalize(pv_cross({0.0f, 1.0f, 0.0f}, n));
    } else {
        tangent = pv_normalize(pv_cross({1.0f, 0.0f, 0.0f}, n));
    }
    bitangent = pv_cross(n, tangent);
}

static inline float pod_schlick_fresnel(float cosine, float ior) {
    float r0 = (1.0f - ior) / (1.0f + ior);
    r0 = r0 * r0;
    const float m = pod_clamp01(1.0f - cosine);
    const float m2 = m * m;
    return r0 + (1.0f - r0) * (m2 * m2 * m);
}

static inline PodVec3 pod_refract_vec(PodVec3 uv, PodVec3 n, float etai_over_etat) {
    const float cos_theta = pod_minf(pv_dot(pv_neg(uv), n), 1.0f);
    const PodVec3 r_out_perp = pv_scale(pv_add(uv, pv_scale(n, cos_theta)), etai_over_etat);
    const float k = pod_maxf(0.0f, 1.0f - pv_dot(r_out_perp, r_out_perp));
    const PodVec3 r_out_parallel = pv_scale(n, -pod_sqrtf(k));
    return pv_normalize(pv_add(r_out_perp, r_out_parallel));
}

static inline bool pod_shade_hit_cold(const BucketTaskPod& task,
                                      const PodRay& ray,
                                      const CompactHit& hit,
                                      PodVec3& throughput,
                                      PodPcg32& rng,
                                      PodVec3& out_emission,
                                      PodRay& out_next_ray) {
    const ColdShade& cs = task.cold_shade[hit.tri_id];
    const float w = 1.0f - hit.u - hit.v;
    const PodVec3 interp_n{
        cs.n0x * w + cs.n1x * hit.u + cs.n2x * hit.v,
        cs.n0y * w + cs.n1y * hit.u + cs.n2y * hit.v,
        cs.n0z * w + cs.n1z * hit.u + cs.n2z * hit.v
    };
    const float tu = cs.u0 * w + cs.u1 * hit.u + cs.u2 * hit.v;
    const float tv = cs.v0_uv * w + cs.v1_uv * hit.u + cs.v2_uv * hit.v;

    const MaterialPod& mat = task.materials[cs.material_id];
    const PodVec3 n = pv_normalize(interp_n);
    const bool front_face = pv_dot(ray.dir, n) < 0.0f;
    const PodVec3 ff_n = front_face ? n : pv_neg(n);
    const PodVec3 hit_pos = pv_add(ray.origin, pv_scale(ray.dir, hit.t));

    if (mat.type == 3u) { // Emissive
        out_emission = pv_mul(throughput, {mat.emit_x, mat.emit_y, mat.emit_z});
        return false;
    }

    PodVec3 base_color{mat.albedo_x, mat.albedo_y, mat.albedo_z};
    if (mat.texture_id >= 0 && static_cast<uint32_t>(mat.texture_id) < task.texture_count) {
        base_color = pv_mul(base_color, pod_sample_tex(task.textures[static_cast<uint32_t>(mat.texture_id)], tu, tv));
    }

    PodVec3 next_dir{0.0f, 1.0f, 0.0f};
    PodVec3 next_origin = pv_add(hit_pos, pv_scale(ff_n, 0.0005f));

    if (mat.type == 0u) { // Matte
        const float r1 = pod_pcg_next_float(rng);
        const float r2 = pod_pcg_next_float(rng);
        float sp = 0.0f, cp = 0.0f;
        pod_det_sincos(kPodTwoPi * r1, sp, cp);
        const float r = pod_sqrtf(r2);
        const float z = pod_sqrtf(pod_maxf(0.0f, 1.0f - r2));
        PodVec3 t{}, b{};
        pod_build_onb(ff_n, t, b);
        next_dir = pv_normalize(pv_add(pv_add(pv_scale(t, r * cp), pv_scale(b, r * sp)), pv_scale(ff_n, z)));
        throughput = pv_mul(throughput, base_color);
    } else if (mat.type == 1u) { // MetalGGX
        const float alpha = pod_maxf(0.02f, mat.roughness * mat.roughness);
        const float r1 = pod_pcg_next_float(rng);
        const float r2 = pod_pcg_next_float(rng);
        float sp = 0.0f, cp = 0.0f;
        pod_det_sincos(kPodTwoPi * r1, sp, cp);
        const float cos_theta = pod_sqrtf((1.0f - r2) / (1.0f + (alpha * alpha - 1.0f) * r2));
        const float sin_theta = pod_sqrtf(pod_maxf(0.0f, 1.0f - cos_theta * cos_theta));
        PodVec3 t{}, b{};
        pod_build_onb(ff_n, t, b);
        const PodVec3 h = pv_normalize(pv_add(pv_add(pv_scale(t, sin_theta * cp), pv_scale(b, sin_theta * sp)), pv_scale(ff_n, cos_theta)));
        next_dir = pv_normalize(pv_reflect(ray.dir, h));
        if (pv_dot(next_dir, ff_n) <= 0.0f) {
            next_dir = pv_normalize(pv_reflect(ray.dir, ff_n));
        }
        throughput = pv_mul(throughput, base_color);
    } else { // Glass
        const float ratio = front_face ? (1.0f / mat.ior) : mat.ior;
        const float cos_theta = pod_minf(pv_dot(pv_neg(ray.dir), ff_n), 1.0f);
        const float sin_theta = pod_sqrtf(pod_maxf(0.0f, 1.0f - cos_theta * cos_theta));
        const bool cannot_refract = (ratio * sin_theta) > 1.0f;
        const float fresnel = pod_schlick_fresnel(cos_theta, mat.ior);
        if (cannot_refract || fresnel > pod_pcg_next_float(rng)) {
            next_dir = pv_normalize(pv_reflect(ray.dir, ff_n));
            next_origin = pv_add(hit_pos, pv_scale(ff_n, 0.0005f));
        } else {
            next_dir = pod_refract_vec(ray.dir, ff_n, ratio);
            next_origin = pv_sub(hit_pos, pv_scale(ff_n, 0.0005f));
            throughput = pv_mul(throughput, base_color);
        }
    }

    out_next_ray = pod_make_ray(next_origin, next_dir);
    return true;
}

static inline void pod_commit_bucket_rgb(const BucketTaskPod& task) {
    const uint32_t bw = task.x1 - task.x0;
    const uint32_t bh = task.y1 - task.y0;
    const size_t copy_bytes = static_cast<size_t>(bw) * 3u;
    for (uint32_t ly = 0u; ly < bh; ++ly) {
        const size_t dst_off =
            (static_cast<size_t>(task.y0 + ly) * static_cast<size_t>(task.img_w) + static_cast<size_t>(task.x0)) * 3u;
        const size_t src_off = static_cast<size_t>(ly) * copy_bytes;
        std::memcpy(task.dst_rgb24 + dst_off, task.local_rgb + src_off, copy_bytes);
    }
}

static inline bool pod_is_cancelled(const BucketTaskPod& task) {
    return (task.poll_cancel_fn != nullptr) && task.poll_cancel_fn(task.cancel_ctx);
}

} // namespace zapt
