#include "isa/isa_scalar.h"
#include "contracts/accel_types.h"
#include "contracts/bsdf_pod.h"
#include "contracts/det_math.h"
#include "core/bvh_builder.h"
#include "core/shader_bsdf.h"
#include <chrono>
#include <cmath>
#include <cstdint>
#include <vector>

#if defined(_MSC_VER)
#pragma fp_contract(off)
#elif defined(__clang__)
#pragma STDC FP_CONTRACT OFF
#endif

#if defined(_MSC_VER)
#define ZAPT_SCALAR_FORCE_INLINE __forceinline
#define ZAPT_SCALAR_NOINLINE __declspec(noinline)
#elif defined(__GNUC__) || defined(__clang__)
#define ZAPT_SCALAR_FORCE_INLINE __attribute__((always_inline)) inline
#define ZAPT_SCALAR_NOINLINE __attribute__((noinline))
#else
#define ZAPT_SCALAR_FORCE_INLINE inline
#define ZAPT_SCALAR_NOINLINE
#endif

namespace zapt {
namespace {

struct ScalarStackItem {
    uint32_t idx;
    float tmin;
};

ZAPT_SCALAR_FORCE_INLINE bool intersect_aabb_hot(const HotBvh2Node& node,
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

ZAPT_SCALAR_FORCE_INLINE void intersect_leaf_tris_scalar(const AccelView& accel,
                                                         uint32_t first,
                                                         uint32_t end,
                                                         const SingleRay& r,
                                                         CompactHit& out_hit) {
    float best_t_pad = out_hit.t * 1.0001f;
    for (uint32_t ti = first; ti < end; ++ti) {
        const HotTri& ht = accel.hot_tris[ti];
        const float px = r.dy * ht.e2z - r.dz * ht.e2y;
        const float py = r.dz * ht.e2x - r.dx * ht.e2z;
        const float pz = r.dx * ht.e2y - r.dy * ht.e2x;
        const float det = ht.e1x * px + ht.e1y * py + ht.e1z * pz;
        const float ad = pod_fabsf(det);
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
        if (st < 0.0f || st > ad * best_t_pad) {
            continue;
        }
        const float inv_det = 1.0f / det;
        const float t = t_num * inv_det;
        if (t >= 0.0002f && (t < out_hit.t || (t == out_hit.t && ti < out_hit.tri_id))) {
            out_hit.t = t;
            out_hit.u = u_num * inv_det;
            out_hit.v = v_num * inv_det;
            out_hit.tri_id = ti;
            best_t_pad = t * 1.0001f;
        }
    }
}

ZAPT_SCALAR_FORCE_INLINE void intersect_single_hot_scalar_inline(const AccelView& accel,
                                                                 const SingleRay& r,
                                                                 CompactHit& out_hit) {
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
    ScalarStackItem stack[128]; // intentionally uninitialized (only popped when sp > 0)
    uint32_t sp = 0u;
    uint32_t cur = 0u;
    while (true) {
        const HotBvh2Node& node = accel.bvh2[cur];
        if (node.tri_count > 0u) {
            const uint32_t first = node.left_or_first;
            intersect_leaf_tris_scalar(accel, first, first + node.tri_count, r, out_hit);
            bool found = false;
            while (sp > 0u) {
                const ScalarStackItem next = stack[--sp];
                if (next.tmin < out_hit.t) {
                    cur = next.idx;
                    found = true;
                    break;
                }
            }
            if (!found) {
                break;
            }
        } else {
            const uint32_t left_idx = node.left_or_first;
            const uint32_t right_idx = left_idx + 1u;
            float t_left = 0.0f;
            float t_right = 0.0f;
            const bool hit_left = intersect_aabb_hot(accel.bvh2[left_idx], r, out_hit.t, t_left);
            const bool hit_right = intersect_aabb_hot(accel.bvh2[right_idx], r, out_hit.t, t_right);
            if (hit_left && hit_right) {
                if (t_left < t_right) {
                    if (sp < 127u) stack[sp++] = {right_idx, t_right};
                    cur = left_idx;
                } else {
                    if (sp < 127u) stack[sp++] = {left_idx, t_left};
                    cur = right_idx;
                }
            } else if (hit_left) {
                cur = left_idx;
            } else if (hit_right) {
                cur = right_idx;
            } else {
                bool found = false;
                while (sp > 0u) {
                    const ScalarStackItem next = stack[--sp];
                    if (next.tmin < out_hit.t) {
                        cur = next.idx;
                        found = true;
                        break;
                    }
                }
                if (!found) {
                    break;
                }
            }
        }
    }
}

// Lazy-UV bit-exact scalar cold shader (0-ULP match with pod_shade_hit_cold)
inline bool scalar_shade_hit_cold(const BucketTaskPod& task,
                                  const PodRay& ray,
                                  const CompactHit& hit,
                                  PodVec3& throughput,
                                  PodPcg32& rng,
                                  PodVec3& out_emission,
                                  PodRay& out_next_ray) {
    const ColdShade& cs = task.cold_shade[hit.tri_id];
    const MaterialPod& mat = task.materials[cs.material_id];
    if (mat.type == 3u) {
        out_emission = pv_mul(throughput, {mat.emit_x, mat.emit_y, mat.emit_z});
        return false;
    }

    const float w = 1.0f - hit.u - hit.v;
    const PodVec3 interp_n{
        cs.n0x * w + cs.n1x * hit.u + cs.n2x * hit.v,
        cs.n0y * w + cs.n1y * hit.u + cs.n2y * hit.v,
        cs.n0z * w + cs.n1z * hit.u + cs.n2z * hit.v
    };
    const PodVec3 n = pv_normalize(interp_n);
    const bool front_face = pv_dot(ray.dir, n) < 0.0f;
    const PodVec3 ff_n = front_face ? n : pv_neg(n);
    const PodVec3 hit_pos = pv_add(ray.origin, pv_scale(ray.dir, hit.t));

    PodVec3 base_color{mat.albedo_x, mat.albedo_y, mat.albedo_z};
    if (mat.texture_id >= 0 && static_cast<uint32_t>(mat.texture_id) < task.texture_count) {
        const float tu = cs.u0 * w + cs.u1 * hit.u + cs.u2 * hit.v;
        const float tv = cs.v0_uv * w + cs.v1_uv * hit.u + cs.v2_uv * hit.v;
        base_color = pv_mul(base_color, pod_sample_tex(task.textures[static_cast<uint32_t>(mat.texture_id)], tu, tv));
    }

    PodVec3 next_dir{0.0f, 1.0f, 0.0f};
    PodVec3 next_origin = pv_add(hit_pos, pv_scale(ff_n, 0.0005f));

    if (mat.type == 0u) {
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
    } else if (mat.type == 1u) {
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
    } else {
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

Vec3 trace_path_reference(const Scene& scene, Ray ray, uint32_t max_bounces, Pcg32& rng) {
    Vec3 radiance{0.0f, 0.0f, 0.0f};
    Vec3 throughput{1.0f, 1.0f, 1.0f};
    for (uint32_t bounce = 0; bounce < max_bounces; ++bounce) {
        HitRecord hit{};
        if (!intersect_bvh(scene, ray, hit)) {
            radiance += throughput * env_background(ray.dir);
            break;
        }
        Vec3 emission{};
        Ray next_ray{};
        if (!shade_hit_triangle(
                scene, scene.triangles[hit.tri_index], ray,
                hit.t, hit.u, hit.v,
                throughput, rng, emission, next_ray)) {
            radiance += emission;
            break;
        }
        ray = next_ray;
    }
    return radiance;
}

} // namespace

void intersect_single_hot_scalar(const AccelView& accel, const SingleRay& r, CompactHit& out_hit) {
    intersect_single_hot_scalar_inline(accel, r, out_hit);
}

void render_scalar_reference(const Scene& scene,
                             const RenderConfig& cfg,
                             std::vector<uint8_t>& out_rgb24,
                             double& out_render_ms) {
    using Clock = std::chrono::steady_clock;
    const auto t0 = Clock::now();
    const uint32_t w = cfg.width;
    const uint32_t h = cfg.height;
    out_rgb24.assign(static_cast<size_t>(w) * static_cast<size_t>(h) * 3u, 0u);
    const CameraBasis cam = make_camera_basis(w, h);
    const float inv_spp = 1.0f / static_cast<float>(cfg.spp);

    for (uint32_t y = 0; y < h; ++y) {
        for (uint32_t x = 0; x < w; ++x) {
            Vec3 accum{0.0f, 0.0f, 0.0f};
            for (uint32_t s = 0; s < cfg.spp; ++s) {
                Pcg32 rng{};
                const uint64_t pixel_id =
                    static_cast<uint64_t>(y) * static_cast<uint64_t>(w) + static_cast<uint64_t>(x);
                rng.seed(pixel_id * 0x9E3779B97F4A7C15ull + static_cast<uint64_t>(s) * 0xBF58476D1CE4E5B9ull,
                         static_cast<uint64_t>(s) + 1u);
                const float u = (static_cast<float>(x) + rng.next_float()) * cam.inv_w;
                const float v = (static_cast<float>(y) + rng.next_float()) * cam.inv_h;
                const float sx = (2.0f * u - 1.0f) * cam.half_w;
                const float sy = (1.0f - 2.0f * v) * cam.half_h;
                const Ray ray = make_ray(cam.pos, cam.fwd + cam.right * sx + cam.up * sy);
                accum += trace_path_reference(scene, ray, cfg.max_bounces, rng);
            }
            const size_t idx = (static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x)) * 3u;
            encode_pixel_rgb24(accum, inv_spp,
                               out_rgb24[idx + 0u], out_rgb24[idx + 1u], out_rgb24[idx + 2u]);
        }
    }
    const auto t1 = Clock::now();
    out_render_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
}


bool render_bucket_scalar(const BucketTaskPod& task) {
    const uint32_t w = task.img_w;
    const uint32_t bw = task.x1 - task.x0;
    const uint32_t spp = task.spp;
    const uint32_t max_bounces = task.max_bounces;

    const PodVec3 cam_pos{task.cam.pos_x, task.cam.pos_y, task.cam.pos_z};
    const PodVec3 cam_fwd{task.cam.fwd_x, task.cam.fwd_y, task.cam.fwd_z};
    const PodVec3 cam_right{task.cam.right_x, task.cam.right_y, task.cam.right_z};
    const PodVec3 cam_up{task.cam.up_x, task.cam.up_y, task.cam.up_z};

    for (uint32_t ty = task.y0; ty < task.y1; ty += 4u) {
        const uint32_t th = (task.y1 - ty < 4u) ? (task.y1 - ty) : 4u;
        for (uint32_t tx = task.x0; tx < task.x1; tx += 4u) {
            if (pod_is_cancelled(task)) {
                return false;
            }
            const uint32_t tw = (task.x1 - tx < 4u) ? (task.x1 - tx) : 4u;
            PodVec3 tile_accum[16]{};
            uint8_t lane_x[16];
            uint8_t lane_y[16];
            float lane_px_f[16];
            float lane_py_f[16];
            uint64_t lane_pid_hash[16];
            uint32_t n_lanes = 0u;

            for (uint32_t m = 0u; m < 16u; ++m) {
                const uint32_t lx = kPodMortonX[m];
                const uint32_t ly = kPodMortonY[m];
                if (lx < tw && ly < th) {
                    lane_x[n_lanes] = static_cast<uint8_t>(lx);
                    lane_y[n_lanes] = static_cast<uint8_t>(ly);
                    const uint32_t px = tx + lx;
                    const uint32_t py = ty + ly;
                    lane_px_f[n_lanes] = static_cast<float>(px);
                    lane_py_f[n_lanes] = static_cast<float>(py);
                    const uint64_t pid =
                        static_cast<uint64_t>(py) * static_cast<uint64_t>(w) + static_cast<uint64_t>(px);
                    lane_pid_hash[n_lanes] = pid * 0x9E3779B97F4A7C15ull;
                    ++n_lanes;
                }
            }

            for (uint32_t s = 0u; s < spp; ++s) {
                if ((s & 63u) == 63u && pod_is_cancelled(task)) {
                    return false;
                }
                const uint64_t sample_offset = static_cast<uint64_t>(s) * 0xBF58476D1CE4E5B9ull;
                const uint64_t sample_seq = static_cast<uint64_t>(s) + 1u;

                for (uint32_t k = 0u; k < n_lanes; ++k) {
                    PodPcg32 rng{};
                    pod_pcg_seed(rng, lane_pid_hash[k] + sample_offset, sample_seq);
                    const float u = (lane_px_f[k] + pod_pcg_next_float(rng)) * task.cam.inv_w;
                    const float v = (lane_py_f[k] + pod_pcg_next_float(rng)) * task.cam.inv_h;
                    const float sx = (2.0f * u - 1.0f) * task.cam.half_w;
                    const float sy = (1.0f - 2.0f * v) * task.cam.half_h;
                    PodRay ray = pod_make_ray(cam_pos, pv_add(pv_add(cam_fwd, pv_scale(cam_right, sx)), pv_scale(cam_up, sy)));
                    PodVec3 throughput{1.0f, 1.0f, 1.0f};

                    for (uint32_t bounce = 0u; bounce < max_bounces; ++bounce) {
                        CompactHit hit{};
                        intersect_single_hot_scalar_inline(task.accel, pod_to_single_ray(ray), hit);
                        if (hit.tri_id == 0xFFFFFFFFu) {
                            tile_accum[k] = pv_add(tile_accum[k], pv_mul(throughput, pod_env_background(ray.dir)));
                            break;
                        }
                        // Exact final-bounce short-circuit: only emissives can contribute
                        if (bounce + 1u == max_bounces) {
                            const MaterialPod& mat = task.materials[task.cold_shade[hit.tri_id].material_id];
                            if (mat.type == 3u) {
                                tile_accum[k].x += throughput.x * mat.emit_x;
                                tile_accum[k].y += throughput.y * mat.emit_y;
                                tile_accum[k].z += throughput.z * mat.emit_z;
                            }
                            break;
                        }
                        PodVec3 emission{};
                        PodRay next_ray{};
                        if (!scalar_shade_hit_cold(task, ray, hit, throughput, rng, emission, next_ray)) {
                            tile_accum[k] = pv_add(tile_accum[k], emission);
                            break;
                        }
                        ray = next_ray;
                    }
                }
            }

            for (uint32_t k = 0u; k < n_lanes; ++k) {
                const uint32_t lx = (tx - task.x0) + lane_x[k];
                const uint32_t ly = (ty - task.y0) + lane_y[k];
                const size_t lidx = (static_cast<size_t>(ly) * static_cast<size_t>(bw) + static_cast<size_t>(lx)) * 3u;
                pod_encode_pixel_rgb24(
                    tile_accum[k], task.inv_spp,
                    task.local_rgb[lidx + 0u], task.local_rgb[lidx + 1u], task.local_rgb[lidx + 2u]);
            }
        }
    }

    pod_commit_bucket_rgb(task);
    return true;
}

} // namespace zapt
