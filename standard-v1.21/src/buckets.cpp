#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include "buckets.h"
#include "accel_bvh4.h"
#include "det_math.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <map>
#include <mutex>
#include <set>
#include <vector>

#ifdef _MSC_VER
#pragma fp_contract(off)
#endif

namespace zapt {
namespace {

constexpr float kPi = 3.14159265358979323846f;
constexpr float kTwoPi = 6.28318530717958647692f;
constexpr uint8_t kMortonX[16] = {0, 1, 0, 1, 2, 3, 2, 3, 0, 1, 0, 1, 2, 3, 2, 3};
constexpr uint8_t kMortonY[16] = {0, 0, 1, 1, 0, 0, 1, 1, 2, 2, 3, 3, 2, 2, 3, 3};

using PacketKernelFn = void (*)(const AccelView&, const PacketRay16&, CompactHit*);
using SecondaryKernelFn = void (*)(const AccelView&, const SingleRay&, CompactHit&);

std::mutex g_accel_mutex;
FastAccel g_cached_accel;

struct NumaReplica {
    void* mem = nullptr;
    size_t bytes = 0;
    AccelView view{};
    const ColdShade* cold_shade = nullptr;
};

// Replicates active read-only traversal + shading buffers onto a specific NUMA node
// when running across multi-socket / multi-NUMA servers. Zero overhead on single-NUMA CPUs.
NumaReplica create_numa_replica(const FastAccel& accel, IsaPath isa, uint8_t node_id) {
    NumaReplica rep{};
    rep.view = accel.view();
    rep.cold_shade = accel.cold_shade.empty() ? nullptr : accel.cold_shade.data();

    auto align64 = [](size_t v) -> size_t { return (v + 63u) & ~static_cast<size_t>(63u); };

    const size_t cold_sz = accel.cold_shade.size() * sizeof(ColdShade);
    size_t part1_sz = 0;
    size_t part2_sz = 0;
    const void* part1_src = nullptr;
    const void* part2_src = nullptr;

    if (isa == IsaPath::SSE42) {
        part1_sz = accel.qbvh4.size() * sizeof(QBvh4Node);
        part2_sz = accel.tri_blocks4.size() * sizeof(TriBlock4);
        part1_src = accel.qbvh4.data();
        part2_src = accel.tri_blocks4.data();
    } else if (isa == IsaPath::AVX2 || isa == IsaPath::AVX512) {
        part1_sz = accel.qbvh8.size() * sizeof(QBvh8Node);
        part2_sz = accel.tri_blocks8.size() * sizeof(TriBlock8);
        part1_src = accel.qbvh8.data();
        part2_src = accel.tri_blocks8.data();
    } else {
        part1_sz = accel.hot_bvh2.size() * sizeof(HotBvh2Node);
        part2_sz = accel.hot_tris.size() * sizeof(HotTri);
        part1_src = accel.hot_bvh2.data();
        part2_src = accel.hot_tris.data();
    }

    const size_t off1 = 0u;
    const size_t off2 = align64(part1_sz);
    const size_t off3 = align64(off2 + part2_sz);
    const size_t total = align64(off3 + cold_sz);
    if (total == 0u) {
        return rep;
    }

    void* block = VirtualAllocExNuma(
        GetCurrentProcess(),
        nullptr,
        total,
        MEM_RESERVE | MEM_COMMIT,
        PAGE_READWRITE,
        static_cast<DWORD>(node_id));
    if (block == nullptr) {
        return rep;
    }

    auto* base = static_cast<uint8_t*>(block);
    if (part1_sz > 0u && part1_src != nullptr) std::memcpy(base + off1, part1_src, part1_sz);
    if (part2_sz > 0u && part2_src != nullptr) std::memcpy(base + off2, part2_src, part2_sz);
    if (cold_sz > 0u && !accel.cold_shade.empty()) std::memcpy(base + off3, accel.cold_shade.data(), cold_sz);

    rep.mem = block;
    rep.bytes = total;
    rep.cold_shade = (cold_sz > 0u) ? reinterpret_cast<const ColdShade*>(base + off3) : nullptr;

    if (isa == IsaPath::SSE42) {
        rep.view.qbvh4 = reinterpret_cast<const QBvh4Node*>(base + off1);
        rep.view.tri_blocks4 = reinterpret_cast<const TriBlock4*>(base + off2);
    } else if (isa == IsaPath::AVX2 || isa == IsaPath::AVX512) {
        rep.view.qbvh8 = reinterpret_cast<const QBvh8Node*>(base + off1);
        rep.view.tri_blocks8 = reinterpret_cast<const TriBlock8*>(base + off2);
    } else {
        rep.view.bvh2 = reinterpret_cast<const HotBvh2Node*>(base + off1);
        rep.view.hot_tris = reinterpret_cast<const HotTri*>(base + off2);
    }
    return rep;
}

void destroy_numa_replica(NumaReplica& rep) {
    if (rep.mem != nullptr) {
        VirtualFree(rep.mem, 0, MEM_RELEASE);
        rep.mem = nullptr;
        rep.bytes = 0;
    }
}

inline SingleRay to_single_ray(const Ray& r) {
    return {r.origin.x, r.origin.y, r.origin.z,
            r.dir.x, r.dir.y, r.dir.z,
            r.inv_dir.x, r.inv_dir.y, r.inv_dir.z};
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

inline bool shade_hit_cold(const Scene& scene,
                           const ColdShade* cold_shade,
                           const Ray& ray,
                           const CompactHit& hit,
                           Vec3& throughput,
                           Pcg32& rng,
                           Vec3& out_emission,
                           Ray& out_next_ray) {
    const ColdShade& cs = cold_shade[hit.tri_id];
    const Material& mat = scene.materials[cs.material_id];
    const float w = 1.0f - hit.u - hit.v;
    const Vec3 n = normalize({
        cs.n0x * w + cs.n1x * hit.u + cs.n2x * hit.v,
        cs.n0y * w + cs.n1y * hit.u + cs.n2y * hit.v,
        cs.n0z * w + cs.n1z * hit.u + cs.n2z * hit.v
    });
    const bool front_face = dot(ray.dir, n) < 0.0f;
    const Vec3 ff_n = front_face ? n : -n;
    const Vec3 hit_pos = ray.origin + ray.dir * hit.t;
    if (mat.type == MaterialType::Emissive) {
        out_emission = throughput * mat.emission;
        return false;
    }
    Vec3 base_color = mat.albedo;
    if (mat.texture_id >= 0 && static_cast<size_t>(mat.texture_id) < scene.textures.size()) {
        const float tu = cs.u0 * w + cs.u1 * hit.u + cs.u2 * hit.v;
        const float tv = cs.v0_uv * w + cs.v1_uv * hit.u + cs.v2_uv * hit.v;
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
    out_next_ray = make_ray(next_origin, next_dir);
    return true;
}

PacketKernelFn select_packet_fn(IsaPath isa) {
    switch (isa) {
        case IsaPath::SSE42:  return &intersect_packet_sse42;
        case IsaPath::AVX2:   return &intersect_packet_avx2;
        case IsaPath::AVX512: return &intersect_packet_avx512;
        case IsaPath::Scalar:
        default:              return nullptr;
    }
}

SecondaryKernelFn select_secondary_fn(IsaPath isa) {
    switch (isa) {
        case IsaPath::SSE42:  return &intersect_single_qbvh4_sse42;
        case IsaPath::AVX2:   return &intersect_single_qbvh8_avx2;
        case IsaPath::AVX512: return &intersect_single_qbvh8_avx512;
        case IsaPath::Scalar:
        default:              return &intersect_single_hot_scalar;
    }
}

// Center-first spiral-out tile ordering: front-loads dense hero geometry (torus knot + glass)
// while all cores are active and leaves lightweight border tiles for the end to avoid hybrid tail stalls.
std::vector<uint32_t> build_spiral_order(uint32_t tiles_x, uint32_t tiles_y) {
    const uint32_t total = tiles_x * tiles_y;
    std::vector<uint32_t> order(total);
    for (uint32_t i = 0; i < total; ++i) {
        order[i] = i;
    }
    const double cx = static_cast<double>(tiles_x - 1u) * 0.5;
    const double cy = static_cast<double>(tiles_y - 1u) * 0.5;
    std::sort(order.begin(), order.end(), [tiles_x, cx, cy](uint32_t a, uint32_t b) {
        const double ax = static_cast<double>(a % tiles_x) - cx;
        const double ay = static_cast<double>(a / tiles_x) - cy;
        const double bx = static_cast<double>(b % tiles_x) - cx;
        const double by = static_cast<double>(b / tiles_x) - cy;
        const double da = ax * ax + ay * ay;
        const double db = bx * bx + by * by;
        if (da != db) return da < db;
        return a < b;
    });
    return order;
}

struct LanePathState {
    Ray ray{};
    Pcg32 rng{};
    Vec3 throughput{1.0f, 1.0f, 1.0f};
    CompactHit hit{};
};

struct SharedRenderContext {
    const Scene* scene = nullptr;
    RenderConfig cfg{};
    IsaPath isa = IsaPath::Scalar;
    PacketKernelFn packet_fn = nullptr;
    SecondaryKernelFn secondary_fn = nullptr;
    std::vector<uint8_t>* out_rgb24 = nullptr;
    std::atomic<uint32_t>* completed_buckets = nullptr;
    std::vector<uint8_t>* bucket_states = nullptr;
    std::atomic<bool>* cancel_flag = nullptr;
    const uint32_t* tile_order = nullptr;
    uint32_t bucket_size = 32u;
    uint32_t tiles_x = 0;
    uint32_t tiles_y = 0;
    uint32_t total_buckets = 0;
    uint32_t total_workers = 1;
    Vec3 cam_pos{0.0f, 2.35f, 6.20f};
    Vec3 fwd{};
    Vec3 right{};
    Vec3 up{};
    float half_w = 0.0f;
    float half_h = 0.0f;
    float inv_w = 0.0f;
    float inv_h = 0.0f;
    float inv_spp = 0.0f;
    HANDLE h_ready_event = nullptr;
    HANDLE h_start_event = nullptr;
    HANDLE h_done_event = nullptr;
    alignas(64) std::atomic<uint32_t> ready_workers{0};
    alignas(64) std::atomic<uint32_t> next_bucket{0};
    alignas(64) std::atomic<uint32_t> local_done{0};
    alignas(64) std::atomic<uint32_t> finished_workers{0};
    alignas(64) std::atomic<uint32_t> pinned_ok{0};
};

struct WorkerParam {
    SharedRenderContext* ctx = nullptr;
    AccelView accel_view{};
    const ColdShade* cold_shade = nullptr;
    ThreadSlot slot{};
    bool pin_requested = false;
};

// Renders one bucket into a private L1-resident RGB24 scratchpad and flushes scanlines once
// at the end of the bucket to eliminate cross-core cache-line false sharing.
void render_bucket_micro(const SharedRenderContext& ctx,
                         const AccelView& accel_view,
                         const ColdShade* cold_shade,
                         uint32_t x0, uint32_t y0,
                         uint32_t x1, uint32_t y1,
                         uint8_t* local_rgb) {
    const uint32_t w = ctx.cfg.width;
    const uint32_t bw = x1 - x0;
    const uint32_t bh = y1 - y0;
    const uint32_t spp = ctx.cfg.spp;
    const uint32_t max_bounces = ctx.cfg.max_bounces;

    for (uint32_t ty = y0; ty < y1; ty += 4u) {
        const uint32_t th = std::min(4u, y1 - ty);
        for (uint32_t tx = x0; tx < x1; tx += 4u) {
            const uint32_t tw = std::min(4u, x1 - tx);
            Vec3 tile_accum[16]{};
            uint8_t lane_x[16]{};
            uint8_t lane_y[16]{};
            uint64_t lane_pid[16]{};
            uint32_t n_lanes = 0u;

            for (uint32_t m = 0u; m < 16u; ++m) {
                const uint32_t lx = kMortonX[m];
                const uint32_t ly = kMortonY[m];
                if (lx < tw && ly < th) {
                    lane_x[n_lanes] = static_cast<uint8_t>(lx);
                    lane_y[n_lanes] = static_cast<uint8_t>(ly);
                    const uint32_t px = tx + lx;
                    const uint32_t py = ty + ly;
                    lane_pid[n_lanes] =
                        static_cast<uint64_t>(py) * static_cast<uint64_t>(w) + static_cast<uint64_t>(px);
                    ++n_lanes;
                }
            }

            for (uint32_t s = 0u; s < spp; ++s) {
                PacketRay16 pkt{};
                pkt.count = n_lanes;
                LanePathState states[16]{};
                const uint64_t sample_offset = static_cast<uint64_t>(s) * 0xBF58476D1CE4E5B9ull;
                const uint64_t sample_seq = static_cast<uint64_t>(s) + 1u;

                for (uint32_t k = 0u; k < n_lanes; ++k) {
                    LanePathState& st = states[k];
                    st.rng.seed(lane_pid[k] * 0x9E3779B97F4A7C15ull + sample_offset, sample_seq);
                    st.throughput = {1.0f, 1.0f, 1.0f};
                    const uint32_t px = tx + lane_x[k];
                    const uint32_t py = ty + lane_y[k];
                    const float u = (static_cast<float>(px) + st.rng.next_float()) * ctx.inv_w;
                    const float v = (static_cast<float>(py) + st.rng.next_float()) * ctx.inv_h;
                    const float sx = (2.0f * u - 1.0f) * ctx.half_w;
                    const float sy = (1.0f - 2.0f * v) * ctx.half_h;
                    st.ray = make_ray(ctx.cam_pos, ctx.fwd + ctx.right * sx + ctx.up * sy);
                    pkt.ox[k] = st.ray.origin.x; pkt.oy[k] = st.ray.origin.y; pkt.oz[k] = st.ray.origin.z;
                    pkt.dx[k] = st.ray.dir.x;    pkt.dy[k] = st.ray.dir.y;    pkt.dz[k] = st.ray.dir.z;
                    pkt.ix[k] = st.ray.inv_dir.x; pkt.iy[k] = st.ray.inv_dir.y; pkt.iz[k] = st.ray.inv_dir.z;
                }

                // Bounce 0: coherent packet traversal (16-wide ZMM on AVX-512, 8-wide AVX2, 4-wide SSE4.2, or Scalar)
                CompactHit hits0[16]{};
                if (ctx.packet_fn != nullptr) {
                    ctx.packet_fn(accel_view, pkt, hits0);
                } else {
                    for (uint32_t k = 0u; k < n_lanes; ++k) {
                        intersect_single_hot_scalar(accel_view, to_single_ray(states[k].ray), hits0[k]);
                    }
                }

                // Bounces 0..N-1 shading + register-hot secondary traversal
                for (uint32_t k = 0u; k < n_lanes; ++k) {
                    Ray ray = states[k].ray;
                    Pcg32& rng = states[k].rng;
                    Vec3 throughput{1.0f, 1.0f, 1.0f};
                    CompactHit hit = hits0[k];
                    for (uint32_t bounce = 0u; bounce < max_bounces; ++bounce) {
                        if (bounce > 0u) {
                            ctx.secondary_fn(accel_view, to_single_ray(ray), hit);
                        }
                        if (hit.tri_id == 0xFFFFFFFFu) {
                            tile_accum[k] += throughput * env_background(ray.dir);
                            break;
                        }
                        Vec3 emission{};
                        Ray next_ray{};
                        if (!shade_hit_cold(*ctx.scene, cold_shade, ray, hit, throughput, rng, emission, next_ray)) {
                            tile_accum[k] += emission;
                            break;
                        }
                        ray = next_ray;
                    }
                }
            }

            for (uint32_t k = 0u; k < n_lanes; ++k) {
                const uint32_t lx = (tx - x0) + lane_x[k];
                const uint32_t ly = (ty - y0) + lane_y[k];
                Vec3 col = aces_tonemap(tile_accum[k] * ctx.inv_spp);
                col.x = det_gamma_22(col.x);
                col.y = det_gamma_22(col.y);
                col.z = det_gamma_22(col.z);
                const size_t lidx = (static_cast<size_t>(ly) * static_cast<size_t>(bw) + static_cast<size_t>(lx)) * 3u;
                local_rgb[lidx + 0u] = static_cast<uint8_t>(clamp01(col.x) * 255.0f + 0.5f);
                local_rgb[lidx + 1u] = static_cast<uint8_t>(clamp01(col.y) * 255.0f + 0.5f);
                local_rgb[lidx + 2u] = static_cast<uint8_t>(clamp01(col.z) * 255.0f + 0.5f);
            }
        }
    }

    // Flush private bucket scratchpad to global RGB24 framebuffer once per bucket
    uint8_t* dst_base = ctx.out_rgb24->data();
    const size_t copy_bytes = static_cast<size_t>(bw) * 3u;
    for (uint32_t ly = 0u; ly < bh; ++ly) {
        const size_t dst_off = (static_cast<size_t>(y0 + ly) * static_cast<size_t>(w) + static_cast<size_t>(x0)) * 3u;
        const size_t src_off = static_cast<size_t>(ly) * copy_bytes;
        std::memcpy(dst_base + dst_off, local_rgb + src_off, copy_bytes);
    }
}

void render_worker_loop(SharedRenderContext& ctx, const AccelView& accel_view, const ColdShade* cold_shade) {
    const uint32_t w = ctx.cfg.width;
    const uint32_t h = ctx.cfg.height;
    const uint32_t bkt = ctx.bucket_size;
    alignas(64) uint8_t local_rgb[64u * 64u * 3u]{};

    while (true) {
        if (ctx.cancel_flag != nullptr && ctx.cancel_flag->load(std::memory_order_relaxed)) {
            break;
        }
        const uint32_t seq_idx = ctx.next_bucket.fetch_add(1u, std::memory_order_relaxed);
        if (seq_idx >= ctx.total_buckets) {
            break;
        }
        const uint32_t tile_idx = ctx.tile_order[seq_idx];
        if (ctx.bucket_states != nullptr && tile_idx < ctx.bucket_states->size()) {
            (*ctx.bucket_states)[tile_idx] = 1u;
        }
        const uint32_t tx = tile_idx % ctx.tiles_x;
        const uint32_t ty = tile_idx / ctx.tiles_x;
        const uint32_t x0 = tx * bkt;
        const uint32_t y0 = ty * bkt;
        const uint32_t x1 = std::min(w, x0 + bkt);
        const uint32_t y1 = std::min(h, y0 + bkt);
        render_bucket_micro(ctx, accel_view, cold_shade, x0, y0, x1, y1, local_rgb);
        if (ctx.bucket_states != nullptr && tile_idx < ctx.bucket_states->size()) {
            (*ctx.bucket_states)[tile_idx] = 2u;
        }
        ctx.local_done.fetch_add(1u, std::memory_order_relaxed);
        if (ctx.completed_buckets != nullptr) {
            ctx.completed_buckets->fetch_add(1u, std::memory_order_relaxed);
        }
    }
}

DWORD WINAPI worker_thread_proc(LPVOID raw) {
    auto* wp = static_cast<WorkerParam*>(raw);
    SharedRenderContext& ctx = *wp->ctx;
    if (wp->pin_requested) {
        PROCESSOR_NUMBER pn{};
        GetCurrentProcessorNumberEx(&pn);
        if (pn.Group == wp->slot.group && pn.Number == wp->slot.number) {
            ctx.pinned_ok.fetch_add(1u, std::memory_order_relaxed);
        }
    }
    if (ctx.ready_workers.fetch_add(1u, std::memory_order_acq_rel) + 1u == ctx.total_workers) {
        SetEvent(ctx.h_ready_event);
    }
    WaitForSingleObject(ctx.h_start_event, INFINITE);

    render_worker_loop(ctx, wp->accel_view, wp->cold_shade);

    if (ctx.finished_workers.fetch_add(1u, std::memory_order_acq_rel) + 1u == ctx.total_workers) {
        SetEvent(ctx.h_done_event);
    }
    return 0;
}

} // namespace

const char* isa_path_name(IsaPath isa) {
    switch (isa) {
        case IsaPath::Scalar: return "Scalar";
        case IsaPath::SSE42:  return "SSE4.2";
        case IsaPath::AVX2:   return "AVX2";
        case IsaPath::AVX512: return "AVX-512";
        default:              return "Unknown";
    }
}

const char* isa_kernel_tag(IsaPath isa) {
    switch (isa) {
        case IsaPath::SSE42:  return kernel_isa_tag_sse42();
        case IsaPath::AVX2:   return kernel_isa_tag_avx2();
        case IsaPath::AVX512: return kernel_isa_tag_avx512();
        case IsaPath::Scalar:
        default:              return "Scalar [Hot BVH2 + Deferred-Div + 64B ColdShade]";
    }
}

BucketRenderStats render_tiled_mt(
    const Scene& scene,
    const RenderConfig& cfg,
    IsaPath isa,
    const std::vector<ThreadSlot>& slots,
    std::vector<uint8_t>& out_rgb24,
    std::atomic<uint32_t>* completed_buckets,
    std::vector<uint8_t>* bucket_states,
    std::atomic<bool>* cancel_flag,
    uint32_t bucket_size) {
    using Clock = std::chrono::steady_clock;
    const uint32_t w = cfg.width;
    const uint32_t h = cfg.height;
    const uint32_t bkt = (bucket_size == 16u || bucket_size == 32u || bucket_size == 64u) ? bucket_size : 32u;

    const size_t expected_rgb = static_cast<size_t>(w) * static_cast<size_t>(h) * 3u;
    if (out_rgb24.size() != expected_rgb) {
        out_rgb24.assign(expected_rgb, 0u);
    } else {
        std::fill(out_rgb24.begin(), out_rgb24.end(), static_cast<uint8_t>(0u));
    }

    AccelView default_view{};
    const ColdShade* default_cold = nullptr;
    uint64_t accel_tree_bytes = 0u;
    uint64_t accel_hot_bytes = 0u;
    uint64_t accel_cold_bytes = 0u;
    double accel_build_ms = 0.0;
    std::map<uint8_t, NumaReplica> numa_replicas;

    {
        std::lock_guard<std::mutex> lock(g_accel_mutex);
        const auto a0 = Clock::now();
        if (g_cached_accel.geometry_hash != scene.geometry_hash ||
            g_cached_accel.orig_tri_count != scene.triangles.size() ||
            g_cached_accel.orig_bvh_count != scene.bvh_nodes.size()) {
            g_cached_accel = build_fast_accel(scene);
        }
        if (isa == IsaPath::SSE42) {
            ensure_qbvh4(g_cached_accel);
        } else if (isa == IsaPath::AVX2 || isa == IsaPath::AVX512) {
            ensure_qbvh8(g_cached_accel);
        }
        const auto a1 = Clock::now();
        accel_build_ms = std::chrono::duration<double, std::milli>(a1 - a0).count();
        default_view = g_cached_accel.view();
        default_cold = g_cached_accel.cold_shade.empty() ? nullptr : g_cached_accel.cold_shade.data();
        const uint8_t isa_id = static_cast<uint8_t>(isa);
        accel_tree_bytes = g_cached_accel.active_tree_bytes(isa_id);
        accel_hot_bytes = g_cached_accel.active_hot_bytes(isa_id);
        accel_cold_bytes = g_cached_accel.cold_shade_bytes();

        // Multi-NUMA read-only replication only when active threads span >1 NUMA node
        ULONG highest_numa = 0;
        if (GetNumaHighestNodeNumber(&highest_numa) && highest_numa > 0u) {
            std::set<uint8_t> active_nodes;
            for (const ThreadSlot& sl : slots) {
                active_nodes.insert(sl.numa_node);
            }
            if (active_nodes.size() > 1u) {
                for (uint8_t nid : active_nodes) {
                    numa_replicas[nid] = create_numa_replica(g_cached_accel, isa, nid);
                }
            }
        }
    }

    const uint32_t tiles_x = (w + bkt - 1u) / bkt;
    const uint32_t tiles_y = (h + bkt - 1u) / bkt;
    const uint32_t total_buckets = tiles_x * tiles_y;
    const std::vector<uint32_t> spiral_order = build_spiral_order(tiles_x, tiles_y);

    SharedRenderContext ctx{};
    ctx.scene = &scene;
    ctx.cfg = cfg;
    ctx.isa = isa;
    ctx.packet_fn = select_packet_fn(isa);
    ctx.secondary_fn = select_secondary_fn(isa);
    ctx.out_rgb24 = &out_rgb24;
    ctx.completed_buckets = completed_buckets;
    ctx.bucket_states = bucket_states;
    ctx.cancel_flag = cancel_flag;
    ctx.tile_order = spiral_order.data();
    ctx.bucket_size = bkt;
    ctx.tiles_x = tiles_x;
    ctx.tiles_y = tiles_y;
    ctx.total_buckets = total_buckets;

    if (completed_buckets != nullptr) {
        completed_buckets->store(0u, std::memory_order_relaxed);
    }
    if (bucket_states != nullptr) {
        if (bucket_states->size() != total_buckets) {
            bucket_states->assign(total_buckets, 0u);
        } else {
            std::fill(bucket_states->begin(), bucket_states->end(), static_cast<uint8_t>(0u));
        }
    }

    const Vec3 cam_target{0.0f, 1.55f, 0.0f};
    const Vec3 cam_up{0.0f, 1.0f, 0.0f};
    const float vfov_deg = 42.0f;
    const float aspect = static_cast<float>(w) / static_cast<float>(h);
    float s_hfov = 0.0f, c_hfov = 0.0f;
    det_sincos((vfov_deg * 0.5f) * (kPi / 180.0f), s_hfov, c_hfov);
    ctx.half_h = s_hfov / c_hfov;
    ctx.half_w = aspect * ctx.half_h;
    ctx.fwd = normalize(cam_target - ctx.cam_pos);
    ctx.right = normalize(cross(ctx.fwd, cam_up));
    ctx.up = cross(ctx.right, ctx.fwd);
    ctx.inv_w = 1.0f / static_cast<float>(w);
    ctx.inv_h = 1.0f / static_cast<float>(h);
    ctx.inv_spp = 1.0f / static_cast<float>(cfg.spp);

    const uint32_t max_threads = 2048u;
    const uint32_t thread_count = std::min(static_cast<uint32_t>(slots.size()), max_threads);
    double render_ms = 0.0;

    if (thread_count == 0u) {
        const auto t0 = Clock::now();
        render_worker_loop(ctx, default_view, default_cold);
        const auto t1 = Clock::now();
        render_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
    } else {
        ctx.h_ready_event = CreateEventA(nullptr, TRUE, FALSE, nullptr);
        ctx.h_start_event = CreateEventA(nullptr, TRUE, FALSE, nullptr);
        ctx.h_done_event  = CreateEventA(nullptr, TRUE, FALSE, nullptr);

        std::vector<WorkerParam> params(thread_count);
        std::vector<HANDLE> handles;
        handles.reserve(thread_count);

        for (uint32_t i = 0u; i < thread_count; ++i) {
            params[i].ctx = &ctx;
            params[i].slot = slots[i];
            params[i].pin_requested = (slots[i].number < 64u);
            auto nit = numa_replicas.find(slots[i].numa_node);
            if (nit != numa_replicas.end() && nit->second.mem != nullptr) {
                params[i].accel_view = nit->second.view;
                params[i].cold_shade = nit->second.cold_shade;
            } else {
                params[i].accel_view = default_view;
                params[i].cold_shade = default_cold;
            }

            HANDLE h_thread = CreateThread(nullptr, 0, worker_thread_proc, &params[i], CREATE_SUSPENDED, nullptr);
            if (h_thread != nullptr) {
#ifdef THREAD_POWER_THROTTLING_CURRENT_VERSION
                THREAD_POWER_THROTTLING_STATE tts{};
                tts.Version = THREAD_POWER_THROTTLING_CURRENT_VERSION;
                tts.ControlMask = THREAD_POWER_THROTTLING_EXECUTION_SPEED;
                tts.StateMask = 0u; // Explicitly opt out of EcoQoS on worker threads
                SetThreadInformation(h_thread, ThreadPowerThrottling, &tts, sizeof(tts));
#endif
                if (params[i].pin_requested) {
                    GROUP_AFFINITY ga{};
                    ga.Group = slots[i].group;
                    ga.Mask = static_cast<KAFFINITY>(1ull) << slots[i].number;
                    SetThreadGroupAffinity(h_thread, &ga, nullptr);
                }
                handles.push_back(h_thread);
            }
        }

        ctx.total_workers = static_cast<uint32_t>(handles.size());
        if (ctx.total_workers > 0u) {
            for (HANDLE h_thread : handles) {
                ResumeThread(h_thread);
            }
            // Wait for every worker to be pinned and parked at the start gate BEFORE starting timer
            WaitForSingleObject(ctx.h_ready_event, INFINITE);

            const auto t0 = Clock::now();
            SetEvent(ctx.h_start_event);
            WaitForSingleObject(ctx.h_done_event, INFINITE);
            const auto t1 = Clock::now();
            render_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();

            for (HANDLE h_thread : handles) {
                WaitForSingleObject(h_thread, INFINITE);
                CloseHandle(h_thread);
            }
        } else {
            const auto t0 = Clock::now();
            render_worker_loop(ctx, default_view, default_cold);
            const auto t1 = Clock::now();
            render_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
        }

        if (ctx.h_ready_event) CloseHandle(ctx.h_ready_event);
        if (ctx.h_start_event) CloseHandle(ctx.h_start_event);
        if (ctx.h_done_event)  CloseHandle(ctx.h_done_event);
    }

    const uint32_t numa_used = numa_replicas.empty() ? 1u : static_cast<uint32_t>(numa_replicas.size());
    for (auto& kv : numa_replicas) {
        destroy_numa_replica(kv.second);
    }

    BucketRenderStats stats{};
    stats.render_ms = render_ms;
    stats.accel_build_ms = accel_build_ms;
    stats.threads_used = (thread_count == 0u) ? 1u : thread_count;
    stats.pinned_ok = ctx.pinned_ok.load(std::memory_order_relaxed);
    stats.numa_nodes_used = numa_used;
    stats.total_buckets = total_buckets;
    stats.buckets_done = ctx.local_done.load(std::memory_order_relaxed);
    stats.primary_rays = static_cast<uint64_t>(w) * static_cast<uint64_t>(h) * static_cast<uint64_t>(cfg.spp);
    stats.accel_tree_bytes = accel_tree_bytes;
    stats.accel_hot_bytes = accel_hot_bytes;
    stats.accel_cold_bytes = accel_cold_bytes;
    return stats;
}

} // namespace zapt
