#include "ray_types.h"
#include "det_math.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <fstream>

#ifdef _MSC_VER
#pragma fp_contract(off)
#endif

namespace zapt {
namespace {

constexpr float kPi = 3.14159265358979323846f;
constexpr float kTwoPi = 6.28318530717958647692f;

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

Vec3 env_background(const Vec3& dir) {
    const float t = clamp01(0.5f * (dir.y + 1.0f));
    const Vec3 bottom{0.04f, 0.045f, 0.06f};
    const Vec3 top{0.10f, 0.14f, 0.22f};
    return bottom * (1.0f - t) + top * t;
}

Vec3 aces_tonemap(const Vec3& x) {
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

Vec3 trace_path(const Scene& scene, Ray ray, uint32_t max_bounces, Pcg32& rng) {
    Vec3 radiance{0.0f, 0.0f, 0.0f};
    Vec3 throughput{1.0f, 1.0f, 1.0f};
    for (uint32_t bounce = 0; bounce < max_bounces; ++bounce) {
        HitRecord hit{};
        if (!intersect_bvh(scene, ray, hit)) {
            radiance += throughput * env_background(ray.dir);
            break;
        }
        const Triangle& tri = scene.triangles[hit.tri_index];
        const Material& mat = scene.materials[tri.material_id];
        const float w = 1.0f - hit.u - hit.v;
        Vec3 n = normalize(tri.n0 * w + tri.n1 * hit.u + tri.n2 * hit.v);
        const bool front_face = dot(ray.dir, n) < 0.0f;
        const Vec3 ff_n = front_face ? n : -n;
        const Vec3 hit_pos = ray.origin + ray.dir * hit.t;
        if (mat.type == MaterialType::Emissive) {
            radiance += throughput * mat.emission;
            break;
        }
        Vec3 base_color = mat.albedo;
        if (mat.texture_id >= 0 && static_cast<size_t>(mat.texture_id) < scene.textures.size()) {
            const float tu = tri.u0 * w + tri.u1 * hit.u + tri.u2 * hit.v;
            const float tv = tri.v0_uv * w + tri.v1_uv * hit.u + tri.v2_uv * hit.v;
            base_color *= scene.textures[static_cast<size_t>(mat.texture_id)].sample(tu, tv);
        }
        Vec3 next_dir{};
        Vec3 next_origin = hit_pos + ff_n * 0.0005f;
        if (mat.type == MaterialType::Matte) {
            next_dir = sample_cosine_hemisphere(ff_n, rng);
            throughput *= base_color;
        } else if (mat.type == MaterialType::MetalGGX) {
            next_dir = sample_ggx_reflection(ray.dir, ff_n, mat.roughness, rng);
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
        ray = make_ray(next_origin, next_dir);
    }
    return radiance;
}

} // namespace

void render_scalar_reference(const Scene& scene,
                             const RenderConfig& cfg,
                             std::vector<uint8_t>& out_rgb24,
                             double& out_render_ms) {
    using Clock = std::chrono::steady_clock;
    const auto t0 = Clock::now();
    const uint32_t w = cfg.width;
    const uint32_t h = cfg.height;
    out_rgb24.assign(static_cast<size_t>(w) * static_cast<size_t>(h) * 3u, 0u);
    const Vec3 cam_pos{0.0f, 2.35f, 6.20f};
    const Vec3 cam_target{0.0f, 1.55f, 0.0f};
    const Vec3 cam_up{0.0f, 1.0f, 0.0f};
    const float vfov_deg = 42.0f;
    const float aspect = static_cast<float>(w) / static_cast<float>(h);
    float s_hfov = 0.0f, c_hfov = 0.0f;
    det_sincos((vfov_deg * 0.5f) * (kPi / 180.0f), s_hfov, c_hfov);
    const float half_h = s_hfov / c_hfov;
    const float half_w = aspect * half_h;
    const Vec3 fwd = normalize(cam_target - cam_pos);
    const Vec3 right = normalize(cross(fwd, cam_up));
    const Vec3 up = cross(right, fwd);
    const float inv_w = 1.0f / static_cast<float>(w);
    const float inv_h = 1.0f / static_cast<float>(h);
    const float inv_spp = 1.0f / static_cast<float>(cfg.spp);
    for (uint32_t y = 0; y < h; ++y) {
        for (uint32_t x = 0; x < w; ++x) {
            Vec3 accum{0.0f, 0.0f, 0.0f};
            for (uint32_t s = 0; s < cfg.spp; ++s) {
                Pcg32 rng{};
                const uint64_t pixel_id = static_cast<uint64_t>(y) * static_cast<uint64_t>(w) + static_cast<uint64_t>(x);
                rng.seed(pixel_id * 0x9E3779B97F4A7C15ull + static_cast<uint64_t>(s) * 0xBF58476D1CE4E5B9ull,
                         static_cast<uint64_t>(s) + 1u);
                const float u = (static_cast<float>(x) + rng.next_float()) * inv_w;
                const float v = (static_cast<float>(y) + rng.next_float()) * inv_h;
                const float sx = (2.0f * u - 1.0f) * half_w;
                const float sy = (1.0f - 2.0f * v) * half_h;
                const Ray ray = make_ray(cam_pos, fwd + right * sx + up * sy);
                accum += trace_path(scene, ray, cfg.max_bounces, rng);
            }
            Vec3 col = aces_tonemap(accum * inv_spp);
            col.x = det_gamma_22(col.x);
            col.y = det_gamma_22(col.y);
            col.z = det_gamma_22(col.z);
            const size_t idx = (static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x)) * 3u;
            out_rgb24[idx + 0u] = static_cast<uint8_t>(clamp01(col.x) * 255.0f + 0.5f);
            out_rgb24[idx + 1u] = static_cast<uint8_t>(clamp01(col.y) * 255.0f + 0.5f);
            out_rgb24[idx + 2u] = static_cast<uint8_t>(clamp01(col.z) * 255.0f + 0.5f);
        }
    }
    const auto t1 = Clock::now();
    out_render_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
}

bool write_bmp24(const std::string& path,
                 uint32_t width,
                 uint32_t height,
                 const std::vector<uint8_t>& rgb24) {
    if (rgb24.size() < static_cast<size_t>(width) * static_cast<size_t>(height) * 3u) {
        return false;
    }
    const uint32_t row_stride = width * 3u;
    const uint32_t pad_bytes = (4u - (row_stride % 4u)) % 4u;
    const uint32_t pixel_data_size = (row_stride + pad_bytes) * height;
    const uint32_t file_size = 54u + pixel_data_size;
    uint8_t header[54]{};
    header[0] = 'B';
    header[1] = 'M';
    header[2] = static_cast<uint8_t>(file_size & 0xFFu);
    header[3] = static_cast<uint8_t>((file_size >> 8u) & 0xFFu);
    header[4] = static_cast<uint8_t>((file_size >> 16u) & 0xFFu);
    header[5] = static_cast<uint8_t>((file_size >> 24u) & 0xFFu);
    header[10] = 54u;
    header[14] = 40u;
    header[18] = static_cast<uint8_t>(width & 0xFFu);
    header[19] = static_cast<uint8_t>((width >> 8u) & 0xFFu);
    header[20] = static_cast<uint8_t>((width >> 16u) & 0xFFu);
    header[21] = static_cast<uint8_t>((width >> 24u) & 0xFFu);
    header[22] = static_cast<uint8_t>(height & 0xFFu);
    header[23] = static_cast<uint8_t>((height >> 8u) & 0xFFu);
    header[24] = static_cast<uint8_t>((height >> 16u) & 0xFFu);
    header[25] = static_cast<uint8_t>((height >> 24u) & 0xFFu);
    header[26] = 1u;
    header[28] = 24u;
    header[34] = static_cast<uint8_t>(pixel_data_size & 0xFFu);
    header[35] = static_cast<uint8_t>((pixel_data_size >> 8u) & 0xFFu);
    header[36] = static_cast<uint8_t>((pixel_data_size >> 16u) & 0xFFu);
    header[37] = static_cast<uint8_t>((pixel_data_size >> 24u) & 0xFFu);
    std::ofstream ofs(path, std::ios::binary);
    if (!ofs) {
        return false;
    }
    ofs.write(reinterpret_cast<const char*>(header), 54);
    std::vector<uint8_t> row(row_stride + pad_bytes, 0u);
    for (int y = static_cast<int>(height) - 1; y >= 0; --y) {
        for (uint32_t x = 0; x < width; ++x) {
            const size_t src = (static_cast<size_t>(y) * static_cast<size_t>(width) + static_cast<size_t>(x)) * 3u;
            const size_t dst = static_cast<size_t>(x) * 3u;
            row[dst + 0u] = rgb24[src + 2u];
            row[dst + 1u] = rgb24[src + 1u];
            row[dst + 2u] = rgb24[src + 0u];
        }
        ofs.write(reinterpret_cast<const char*>(row.data()), static_cast<std::streamsize>(row.size()));
    }
    return ofs.good();
}

} // namespace zapt
