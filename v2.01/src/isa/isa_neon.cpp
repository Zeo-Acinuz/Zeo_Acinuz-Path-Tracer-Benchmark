#define ZAPT_SIMD_KERNEL_ONLY
#include "contracts/accel_types.h"
#include "contracts/bsdf_pod.h"
#include <cstring>
#if defined(_MSC_VER) && defined(_M_ARM64)
#include <intrin.h>
#include <arm64_neon.h>
#else
#include <arm_neon.h>
#endif

#if !defined(__aarch64__) && !defined(_M_ARM64)
#error "isa_neon.cpp must be compiled for 64-bit ARM64 (AArch64 NEON)"
#endif

#if defined(_MSC_VER)
#pragma fp_contract(off)
#elif defined(__clang__)
#pragma STDC FP_CONTRACT OFF
#endif

#if defined(_MSC_VER)
#define ZAPT_FORCE_INLINE __forceinline
#define ZAPT_NOINLINE __declspec(noinline)
#elif defined(__GNUC__) || defined(__clang__)
#define ZAPT_FORCE_INLINE __attribute__((always_inline)) inline
#define ZAPT_NOINLINE __attribute__((noinline))
#else
#define ZAPT_FORCE_INLINE inline
#define ZAPT_NOINLINE
#endif

namespace zapt {
namespace {

inline uint32_t zapt_ctz32(uint32_t mask) {
#if defined(_MSC_VER)
    unsigned long idx = 0;
    _BitScanForward(&idx, mask);
    return static_cast<uint32_t>(idx);
#else
    return static_cast<uint32_t>(__builtin_ctz(mask));
#endif
}

inline float exp2_i8_neon(int8_t e) {
    const uint32_t bits = static_cast<uint32_t>(static_cast<int32_t>(e) + 127) << 23u;
    float f = 1.0f;
    std::memcpy(&f, &bits, sizeof(f));
    return f;
}

inline uint32_t decode_child4(const QBvh4Node& node, uint32_t lane) {
    const uint8_t m = node.child_meta[lane];
    return ((m & 0x80u) != 0u)
        ? (kWideLeafBit | (node.tri_base + static_cast<uint32_t>(m & 0x03u)))
        : (node.child_base + static_cast<uint32_t>(m & 0x03u));
}

// 4-bit lane mask extraction matching x86 _mm_movemask_ps (bit i = lane i mask)
ZAPT_FORCE_INLINE uint32_t neon_movemask_u32(uint32x4_t m) {
    static constexpr uint32_t kBits[4] = {1u, 2u, 4u, 8u};
    return vaddvq_u32(vandq_u32(m, vld1q_u32(kBits)));
}

// Exact IEEE-754 x86 _mm_min_ps(a, b) semantics: returns a if a < b else b
// (critical on grazing inf * 0 = NaN slab bounds for 0-ULP x86 parity)
ZAPT_FORCE_INLINE float32x4_t neon_min_f32(float32x4_t a, float32x4_t b) {
    return vbslq_f32(vcltq_f32(a, b), a, b);
}

// Exact IEEE-754 x86 _mm_max_ps(a, b) semantics: returns a if a > b else b
ZAPT_FORCE_INLINE float32x4_t neon_max_f32(float32x4_t a, float32x4_t b) {
    return vbslq_f32(vcgtq_f32(a, b), a, b);
}

ZAPT_FORCE_INLINE float32x4_t neon_select_f32(uint32x4_t mask, float32x4_t if_true, float32x4_t if_false) {
    return vbslq_f32(mask, if_true, if_false);
}

ZAPT_FORCE_INLINE uint32x4_t neon_select_u32(uint32x4_t mask, uint32x4_t if_true, uint32x4_t if_false) {
    return vbslq_u32(mask, if_true, if_false);
}

ZAPT_FORCE_INLINE float32x4_t neon_and_f32(float32x4_t a, uint32x4_t mask_bits) {
    return vreinterpretq_f32_u32(vandq_u32(vreinterpretq_u32_f32(a), mask_bits));
}

ZAPT_FORCE_INLINE float32x4_t neon_xor_f32(float32x4_t a, uint32x4_t mask_bits) {
    return vreinterpretq_f32_u32(veorq_u32(vreinterpretq_u32_f32(a), mask_bits));
}

ZAPT_FORCE_INLINE float32x4_t load_u16x4_to_f32_neon(const uint16_t* ptr4) {
    const uint16x4_t v_u16 = vld1_u16(ptr4);
    return vcvtq_f32_u32(vmovl_u16(v_u16));
}

ZAPT_FORCE_INLINE float hmax_neon(float32x4_t v) {
    return vmaxvq_f32(v);
}

ZAPT_FORCE_INLINE void neon_prefetch_l1(const void* ptr) {
#if defined(__GNUC__) || defined(__clang__)
    __builtin_prefetch(ptr, 0, 3);
#else
    (void)ptr;
#endif
}

inline uint32_t intersect_aabb_pkt4_neon(
    float bmin_x, float bmax_x,
    float bmin_y, float bmax_y,
    float bmin_z, float bmax_z,
    float32x4_t ox, float32x4_t oy, float32x4_t oz,
    float32x4_t ix, float32x4_t iy, float32x4_t iz,
    float32x4_t best_t,
    float32x4_t& out_tmin) {
    const float32x4_t tnear = vdupq_n_f32(0.0001f);
    const float32x4_t tx1 = vmulq_f32(vsubq_f32(vdupq_n_f32(bmin_x), ox), ix);
    const float32x4_t tx2 = vmulq_f32(vsubq_f32(vdupq_n_f32(bmax_x), ox), ix);
    float32x4_t tmin = neon_min_f32(tx1, tx2);
    float32x4_t tmax = neon_max_f32(tx1, tx2);

    const float32x4_t ty1 = vmulq_f32(vsubq_f32(vdupq_n_f32(bmin_y), oy), iy);
    const float32x4_t ty2 = vmulq_f32(vsubq_f32(vdupq_n_f32(bmax_y), oy), iy);
    tmin = neon_max_f32(tmin, neon_min_f32(ty1, ty2));
    tmax = neon_min_f32(tmax, neon_max_f32(ty1, ty2));

    const float32x4_t tz1 = vmulq_f32(vsubq_f32(vdupq_n_f32(bmin_z), oz), iz);
    const float32x4_t tz2 = vmulq_f32(vsubq_f32(vdupq_n_f32(bmax_z), oz), iz);
    tmin = neon_max_f32(tmin, neon_min_f32(tz1, tz2));
    tmax = neon_min_f32(tmax, neon_max_f32(tz1, tz2));

    out_tmin = tmin;
    const float32x4_t min_bound = neon_max_f32(tmin, tnear);
    const uint32x4_t hit = vandq_u32(vcgeq_f32(tmax, min_bound), vcltq_f32(tmin, best_t));
    return neon_movemask_u32(hit);
}

// 4-wide SoA TriBlock4 deferred-division intersection for 1 ray (strict no-FMA, exact fdiv)
inline bool intersect_triblock4_single_neon(
    const TriBlock4& blk,
    float32x4_t ox, float32x4_t oy, float32x4_t oz,
    float32x4_t dx, float32x4_t dy, float32x4_t dz,
    CompactHit& out_hit) {
    const uint32x4_t abs_mask  = vdupq_n_u32(0x7FFFFFFFu);
    const uint32x4_t sign_mask = vdupq_n_u32(0x80000000u);
    const float32x4_t v_eps      = vdupq_n_f32(1e-8f);
    const float32x4_t v_zero     = vdupq_n_f32(0.0f);
    const float32x4_t v_one      = vdupq_n_f32(1.0f);
    const float32x4_t v_tmin_tri = vdupq_n_f32(0.0002f);

    const float32x4_t v0x = vld1q_f32(blk.v0x);
    const float32x4_t v0y = vld1q_f32(blk.v0y);
    const float32x4_t v0z = vld1q_f32(blk.v0z);
    const float32x4_t e1x = vld1q_f32(blk.e1x);
    const float32x4_t e1y = vld1q_f32(blk.e1y);
    const float32x4_t e1z = vld1q_f32(blk.e1z);
    const float32x4_t e2x = vld1q_f32(blk.e2x);
    const float32x4_t e2y = vld1q_f32(blk.e2y);
    const float32x4_t e2z = vld1q_f32(blk.e2z);

    const float32x4_t px = vsubq_f32(vmulq_f32(dy, e2z), vmulq_f32(dz, e2y));
    const float32x4_t py = vsubq_f32(vmulq_f32(dz, e2x), vmulq_f32(dx, e2z));
    const float32x4_t pz = vsubq_f32(vmulq_f32(dx, e2y), vmulq_f32(dy, e2x));
    const float32x4_t det = vaddq_f32(vaddq_f32(vmulq_f32(e1x, px), vmulq_f32(e1y, py)), vmulq_f32(e1z, pz));
    const float32x4_t ad = neon_and_f32(det, abs_mask);
    const uint32x4_t det_ok = vcgeq_f32(ad, v_eps);
    const uint32x4_t sdet = vandq_u32(vreinterpretq_u32_f32(det), sign_mask);

    const float32x4_t tx = vsubq_f32(ox, v0x);
    const float32x4_t ty = vsubq_f32(oy, v0y);
    const float32x4_t tz = vsubq_f32(oz, v0z);
    const float32x4_t u_num = vaddq_f32(vaddq_f32(vmulq_f32(tx, px), vmulq_f32(ty, py)), vmulq_f32(tz, pz));
    const float32x4_t su = neon_xor_f32(u_num, sdet);
    const uint32x4_t u_ok = vandq_u32(vcgeq_f32(su, v_zero), vcleq_f32(su, ad));
    uint32x4_t valid = vandq_u32(det_ok, u_ok);
    if (vmaxvq_u32(valid) == 0u) {
        return false;
    }

    const float32x4_t qx = vsubq_f32(vmulq_f32(ty, e1z), vmulq_f32(tz, e1y));
    const float32x4_t qy = vsubq_f32(vmulq_f32(tz, e1x), vmulq_f32(tx, e1z));
    const float32x4_t qz = vsubq_f32(vmulq_f32(tx, e1y), vmulq_f32(ty, e1x));
    const float32x4_t v_num = vaddq_f32(vaddq_f32(vmulq_f32(dx, qx), vmulq_f32(dy, qy)), vmulq_f32(dz, qz));
    const float32x4_t sv = neon_xor_f32(v_num, sdet);
    const uint32x4_t v_ok = vandq_u32(vcgeq_f32(sv, v_zero), vcleq_f32(vaddq_f32(su, sv), ad));
    valid = vandq_u32(valid, v_ok);
    if (vmaxvq_u32(valid) == 0u) {
        return false;
    }

    const float32x4_t t_num = vaddq_f32(vaddq_f32(vmulq_f32(e2x, qx), vmulq_f32(e2y, qy)), vmulq_f32(e2z, qz));
    const float32x4_t st = neon_xor_f32(t_num, sdet);
    const float32x4_t max_st = vmulq_f32(ad, vdupq_n_f32(out_hit.t * 1.0001f));
    valid = vandq_u32(valid, vandq_u32(vcgeq_f32(st, v_zero), vcleq_f32(st, max_st)));
    if (vmaxvq_u32(valid) == 0u) {
        return false;
    }

    const float32x4_t safe_det = neon_select_f32(valid, det, v_one);
    const float32x4_t inv_det = vdivq_f32(v_one, safe_det);
    const float32x4_t t = vmulq_f32(t_num, inv_det);
    const float32x4_t v_best = vdupq_n_f32(out_hit.t);
    const uint32x4_t t_ok = vandq_u32(vcgeq_f32(t, v_tmin_tri), vcleq_f32(t, v_best));
    uint32_t mask = neon_movemask_u32(vandq_u32(valid, t_ok));
    if (mask == 0u) {
        return false;
    }

    const float32x4_t u = vmulq_f32(u_num, inv_det);
    const float32x4_t v = vmulq_f32(v_num, inv_det);
    alignas(16) float arr_t[4], arr_u[4], arr_v[4];
    vst1q_f32(arr_t, t);
    vst1q_f32(arr_u, u);
    vst1q_f32(arr_v, v);

    bool updated = false;
    while (mask != 0u) {
        const uint32_t lane = zapt_ctz32(mask);
        mask &= mask - 1u;
        const uint32_t tid = blk.tri_id[lane];
        if (tid != 0xFFFFFFFFu &&
            (arr_t[lane] < out_hit.t || (arr_t[lane] == out_hit.t && tid < out_hit.tri_id))) {
            out_hit.t = arr_t[lane];
            out_hit.u = arr_u[lane];
            out_hit.v = arr_v[lane];
            out_hit.tri_id = tid;
            updated = true;
        }
    }
    return updated;
}

struct PktStackItem4 {
    uint32_t ref;
    uint32_t active_mask;
    float sort_tmin;
    float min_tmin;
};

struct WideStackItem4 {
    uint32_t ref;
    float tmin;
};

} // namespace

const char* kernel_isa_tag_neon() {
    return "ARM NEON [Per-Bucket 128-bit AdvSIMD RayGen + 2-Way Continuous-Refill CWBVH4 + 4-Wide NEON BSDF]";
}

void intersect_packet_neon(const AccelView& accel, const PacketRay16& pkt, CompactHit* out_hits) {
    const uint32_t count = pkt.count;
    for (uint32_t i = 0; i < count; ++i) {
        out_hits[i].t = 1e30f;
        out_hits[i].u = 0.0f;
        out_hits[i].v = 0.0f;
        out_hits[i].tri_id = 0xFFFFFFFFu;
    }
    if (count == 0u || accel.qbvh4 == nullptr || accel.qbvh4_count == 0u) {
        return;
    }

    const uint32x4_t abs_mask  = vdupq_n_u32(0x7FFFFFFFu);
    const uint32x4_t sign_mask = vdupq_n_u32(0x80000000u);
    const float32x4_t v_eps      = vdupq_n_f32(1e-8f);
    const float32x4_t v_zero     = vdupq_n_f32(0.0f);
    const float32x4_t v_one      = vdupq_n_f32(1.0f);
    const float32x4_t v_tnear    = vdupq_n_f32(0.0001f);
    const float32x4_t v_tmin_tri = vdupq_n_f32(0.0002f);
    static constexpr uint32_t kLaneBits[4] = {1u, 2u, 4u, 8u};
    const uint32x4_t lane_bits = vld1q_u32(kLaneBits);

    for (uint32_t base = 0u; base < count; base += 4u) {
        const uint32_t rem = count - base;
        const uint32_t batch = (rem >= 4u) ? 4u : rem;
        const uint32_t valid_lanes = (batch == 4u) ? 0xFu : ((1u << batch) - 1u);

        alignas(16) float a_ox[4], a_oy[4], a_oz[4];
        alignas(16) float a_dx[4], a_dy[4], a_dz[4];
        alignas(16) float a_ix[4], a_iy[4], a_iz[4];
        float ix_lo = pkt.ix[base], ix_hi = pkt.ix[base];
        float iy_lo = pkt.iy[base], iy_hi = pkt.iy[base];
        float iz_lo = pkt.iz[base], iz_hi = pkt.iz[base];
        const float co_x = pkt.ox[base], co_y = pkt.oy[base], co_z = pkt.oz[base];
        bool shared_origin = true;

        for (uint32_t k = 0u; k < 4u; ++k) {
            const uint32_t src = base + ((k < batch) ? k : 0u);
            a_ox[k] = pkt.ox[src]; a_oy[k] = pkt.oy[src]; a_oz[k] = pkt.oz[src];
            a_dx[k] = pkt.dx[src]; a_dy[k] = pkt.dy[src]; a_dz[k] = pkt.dz[src];
            a_ix[k] = pkt.ix[src]; a_iy[k] = pkt.iy[src]; a_iz[k] = pkt.iz[src];
            if (k < batch) {
                if (a_ox[k] != co_x || a_oy[k] != co_y || a_oz[k] != co_z) shared_origin = false;
                if (a_ix[k] < ix_lo) ix_lo = a_ix[k];
                if (a_ix[k] > ix_hi) ix_hi = a_ix[k];
                if (a_iy[k] < iy_lo) iy_lo = a_iy[k];
                if (a_iy[k] > iy_hi) iy_hi = a_iy[k];
                if (a_iz[k] < iz_lo) iz_lo = a_iz[k];
                if (a_iz[k] > iz_hi) iz_hi = a_iz[k];
            }
        }

        const bool use_frustum = shared_origin &&
            ((ix_lo > 0.0f) || (ix_hi < 0.0f)) &&
            ((iy_lo > 0.0f) || (iy_hi < 0.0f)) &&
            ((iz_lo > 0.0f) || (iz_hi < 0.0f));
        const uint32_t fx_neg = (ix_hi < 0.0f) ? 1u : 0u;
        const uint32_t fy_neg = (iy_hi < 0.0f) ? 1u : 0u;
        const uint32_t fz_neg = (iz_hi < 0.0f) ? 1u : 0u;
        const uint32_t fx_pos = fx_neg ^ 1u;
        const uint32_t fy_pos = fy_neg ^ 1u;
        const uint32_t fz_pos = fz_neg ^ 1u;

        const float32x4_t ox = vld1q_f32(a_ox);
        const float32x4_t oy = vld1q_f32(a_oy);
        const float32x4_t oz = vld1q_f32(a_oz);
        const float32x4_t dx = vld1q_f32(a_dx);
        const float32x4_t dy = vld1q_f32(a_dy);
        const float32x4_t dz = vld1q_f32(a_dz);
        const float32x4_t ix = vld1q_f32(a_ix);
        const float32x4_t iy = vld1q_f32(a_iy);
        const float32x4_t iz = vld1q_f32(a_iz);

        float32x4_t best_t = vdupq_n_f32(1e30f);
        float32x4_t best_u = vdupq_n_f32(0.0f);
        float32x4_t best_v = vdupq_n_f32(0.0f);
        uint32x4_t best_tri = vdupq_n_u32(0xFFFFFFFFu);
        float max_best_t = 1e30f;

        PktStackItem4 stack[256];
        uint32_t sp = 0u;
        stack[sp++] = {0u, valid_lanes, -1e30f, -1e30f};

        while (sp > 0u) {
            const PktStackItem4 cur = stack[--sp];
            if (cur.min_tmin >= max_best_t) {
                continue;
            }
            if ((cur.ref & kWideLeafBit) != 0u) {
                const TriBlock4& blk = accel.tri_blocks4[cur.ref & ~kWideLeafBit];
                // Divergent single-lane fast path: test 4 triangles at once for 1 active ray
                if ((cur.active_mask & (cur.active_mask - 1u)) == 0u) {
                    const uint32_t lane = zapt_ctz32(cur.active_mask);
                    alignas(16) float bt[4], bu[4], bv[4];
                    alignas(16) uint32_t btri[4];
                    vst1q_f32(bt, best_t);
                    vst1q_f32(bu, best_u);
                    vst1q_f32(bv, best_v);
                    vst1q_u32(btri, best_tri);
                    CompactHit ch{bt[lane], bu[lane], bv[lane], btri[lane]};
                    if (intersect_triblock4_single_neon(
                            blk,
                            vdupq_n_f32(a_ox[lane]), vdupq_n_f32(a_oy[lane]), vdupq_n_f32(a_oz[lane]),
                            vdupq_n_f32(a_dx[lane]), vdupq_n_f32(a_dy[lane]), vdupq_n_f32(a_dz[lane]),
                            ch)) {
                        bt[lane] = ch.t;
                        bu[lane] = ch.u;
                        bv[lane] = ch.v;
                        btri[lane] = ch.tri_id;
                        best_t = vld1q_f32(bt);
                        best_u = vld1q_f32(bu);
                        best_v = vld1q_f32(bv);
                        best_tri = vld1q_u32(btri);
                        max_best_t = hmax_neon(best_t);
                    }
                    continue;
                }

                const uint32x4_t active_vec = vceqq_u32(vandq_u32(vdupq_n_u32(cur.active_mask), lane_bits), lane_bits);

                for (uint32_t k = 0u; k < 4u; ++k) {
                    const uint32_t tid = blk.tri_id[k];
                    if (tid == 0xFFFFFFFFu) {
                        break;
                    }
                    const float32x4_t e1x = vdupq_n_f32(blk.e1x[k]);
                    const float32x4_t e1y = vdupq_n_f32(blk.e1y[k]);
                    const float32x4_t e1z = vdupq_n_f32(blk.e1z[k]);
                    const float32x4_t e2x = vdupq_n_f32(blk.e2x[k]);
                    const float32x4_t e2y = vdupq_n_f32(blk.e2y[k]);
                    const float32x4_t e2z = vdupq_n_f32(blk.e2z[k]);

                    const float32x4_t px = vsubq_f32(vmulq_f32(dy, e2z), vmulq_f32(dz, e2y));
                    const float32x4_t py = vsubq_f32(vmulq_f32(dz, e2x), vmulq_f32(dx, e2z));
                    const float32x4_t pz = vsubq_f32(vmulq_f32(dx, e2y), vmulq_f32(dy, e2x));
                    const float32x4_t det = vaddq_f32(vaddq_f32(vmulq_f32(e1x, px), vmulq_f32(e1y, py)), vmulq_f32(e1z, pz));
                    const float32x4_t ad = neon_and_f32(det, abs_mask);
                    const uint32x4_t det_ok = vandq_u32(active_vec, vcgeq_f32(ad, v_eps));
                    if (vmaxvq_u32(det_ok) == 0u) {
                        continue;
                    }
                    const uint32x4_t sdet = vandq_u32(vreinterpretq_u32_f32(det), sign_mask);
                    const float32x4_t tx = vsubq_f32(ox, vdupq_n_f32(blk.v0x[k]));
                    const float32x4_t ty = vsubq_f32(oy, vdupq_n_f32(blk.v0y[k]));
                    const float32x4_t tz = vsubq_f32(oz, vdupq_n_f32(blk.v0z[k]));
                    const float32x4_t u_num = vaddq_f32(vaddq_f32(vmulq_f32(tx, px), vmulq_f32(ty, py)), vmulq_f32(tz, pz));
                    const float32x4_t su = neon_xor_f32(u_num, sdet);
                    uint32x4_t valid = vandq_u32(det_ok, vandq_u32(vcgeq_f32(su, v_zero), vcleq_f32(su, ad)));
                    if (vmaxvq_u32(valid) == 0u) {
                        continue;
                    }
                    const float32x4_t qx = vsubq_f32(vmulq_f32(ty, e1z), vmulq_f32(tz, e1y));
                    const float32x4_t qy = vsubq_f32(vmulq_f32(tz, e1x), vmulq_f32(tx, e1z));
                    const float32x4_t qz = vsubq_f32(vmulq_f32(tx, e1y), vmulq_f32(ty, e1x));
                    const float32x4_t v_num = vaddq_f32(vaddq_f32(vmulq_f32(dx, qx), vmulq_f32(dy, qy)), vmulq_f32(dz, qz));
                    const float32x4_t sv = neon_xor_f32(v_num, sdet);
                    valid = vandq_u32(valid, vandq_u32(vcgeq_f32(sv, v_zero), vcleq_f32(vaddq_f32(su, sv), ad)));
                    if (vmaxvq_u32(valid) == 0u) {
                        continue;
                    }
                    const float32x4_t t_num = vaddq_f32(vaddq_f32(vmulq_f32(e2x, qx), vmulq_f32(e2y, qy)), vmulq_f32(e2z, qz));
                    const float32x4_t st = neon_xor_f32(t_num, sdet);
                    valid = vandq_u32(valid, vcgeq_f32(st, v_zero));
                    if (vmaxvq_u32(valid) == 0u) {
                        continue;
                    }
                    const float32x4_t safe_det = neon_select_f32(valid, det, v_one);
                    const float32x4_t inv_det = vdivq_f32(v_one, safe_det);
                    const float32x4_t t = vmulq_f32(t_num, inv_det);
                    const uint32x4_t v_tid = vdupq_n_u32(tid);
                    const uint32x4_t closer = vorrq_u32(
                        vcltq_f32(t, best_t),
                        vandq_u32(vceqq_f32(t, best_t), vcgtq_u32(best_tri, v_tid)));
                    const uint32x4_t better = vandq_u32(valid, vandq_u32(vcgeq_f32(t, v_tmin_tri), closer));
                    if (vmaxvq_u32(better) != 0u) {
                        const float32x4_t u = vmulq_f32(u_num, inv_det);
                        const float32x4_t v = vmulq_f32(v_num, inv_det);
                        best_t   = neon_select_f32(better, t, best_t);
                        best_u   = neon_select_f32(better, u, best_u);
                        best_v   = neon_select_f32(better, v, best_v);
                        best_tri = neon_select_u32(better, v_tid, best_tri);
                        max_best_t = hmax_neon(best_t);
                    }
                }
                continue;
            }

            const QBvh4Node& node = accel.qbvh4[cur.ref];
            const float sx = exp2_i8_neon(node.ex);
            const float sy = exp2_i8_neon(node.ey);
            const float sz = exp2_i8_neon(node.ez);
            uint32_t cand_mask = node.valid_mask;
            alignas(16) float f_tmins[4] = {-1e30f, -1e30f, -1e30f, -1e30f};

            if (use_frustum) {
                const float32x4_t qxn = load_u16x4_to_f32_neon(node.qx[fx_neg]);
                const float32x4_t qxp = load_u16x4_to_f32_neon(node.qx[fx_pos]);
                const float rdx = node.ox - co_x;
                float32x4_t tmin = neon_min_f32(
                    vaddq_f32(vdupq_n_f32(rdx * ix_lo), vmulq_f32(vdupq_n_f32(sx * ix_lo), qxn)),
                    vaddq_f32(vdupq_n_f32(rdx * ix_hi), vmulq_f32(vdupq_n_f32(sx * ix_hi), qxn)));
                float32x4_t tmax = neon_max_f32(
                    vaddq_f32(vdupq_n_f32(rdx * ix_lo), vmulq_f32(vdupq_n_f32(sx * ix_lo), qxp)),
                    vaddq_f32(vdupq_n_f32(rdx * ix_hi), vmulq_f32(vdupq_n_f32(sx * ix_hi), qxp)));

                const float32x4_t qyn = load_u16x4_to_f32_neon(node.qy[fy_neg]);
                const float32x4_t qyp = load_u16x4_to_f32_neon(node.qy[fy_pos]);
                const float rdy = node.oy - co_y;
                tmin = neon_max_f32(tmin, neon_min_f32(
                    vaddq_f32(vdupq_n_f32(rdy * iy_lo), vmulq_f32(vdupq_n_f32(sy * iy_lo), qyn)),
                    vaddq_f32(vdupq_n_f32(rdy * iy_hi), vmulq_f32(vdupq_n_f32(sy * iy_hi), qyn))));
                tmax = neon_min_f32(tmax, neon_max_f32(
                    vaddq_f32(vdupq_n_f32(rdy * iy_lo), vmulq_f32(vdupq_n_f32(sy * iy_lo), qyp)),
                    vaddq_f32(vdupq_n_f32(rdy * iy_hi), vmulq_f32(vdupq_n_f32(sy * iy_hi), qyp))));

                const float32x4_t qzn = load_u16x4_to_f32_neon(node.qz[fz_neg]);
                const float32x4_t qzp = load_u16x4_to_f32_neon(node.qz[fz_pos]);
                const float rdz = node.oz - co_z;
                tmin = neon_max_f32(tmin, neon_min_f32(
                    vaddq_f32(vdupq_n_f32(rdz * iz_lo), vmulq_f32(vdupq_n_f32(sz * iz_lo), qzn)),
                    vaddq_f32(vdupq_n_f32(rdz * iz_hi), vmulq_f32(vdupq_n_f32(sz * iz_hi), qzn))));
                tmax = neon_min_f32(tmax, neon_max_f32(
                    vaddq_f32(vdupq_n_f32(rdz * iz_lo), vmulq_f32(vdupq_n_f32(sz * iz_lo), qzp)),
                    vaddq_f32(vdupq_n_f32(rdz * iz_hi), vmulq_f32(vdupq_n_f32(sz * iz_hi), qzp))));

                const float32x4_t tmin_c = neon_max_f32(tmin, v_tnear);
                const uint32x4_t f_hit = vandq_u32(vcgeq_f32(tmax, tmin_c), vcltq_f32(tmin_c, vdupq_n_f32(max_best_t)));
                cand_mask &= neon_movemask_u32(f_hit);
                if (cand_mask == 0u) {
                    continue;
                }
                vst1q_f32(f_tmins, tmin_c);
            }

            PktStackItem4 hits[4]{};
            uint32_t n_hits = 0u;
            while (cand_mask != 0u) {
                const uint32_t c = zapt_ctz32(cand_mask);
                cand_mask &= cand_mask - 1u;
                const float bmin_x = node.ox + sx * static_cast<float>(node.qx[0][c]);
                const float bmax_x = node.ox + sx * static_cast<float>(node.qx[1][c]);
                const float bmin_y = node.oy + sy * static_cast<float>(node.qy[0][c]);
                const float bmax_y = node.oy + sy * static_cast<float>(node.qy[1][c]);
                const float bmin_z = node.oz + sz * static_cast<float>(node.qz[0][c]);
                const float bmax_z = node.oz + sz * static_cast<float>(node.qz[1][c]);
                float32x4_t tmin_v{};
                const uint32_t m =
                    intersect_aabb_pkt4_neon(bmin_x, bmax_x, bmin_y, bmax_y, bmin_z, bmax_z,
                                             ox, oy, oz, ix, iy, iz, best_t, tmin_v) & cur.active_mask;
                if (m != 0u) {
                    alignas(16) float t_arr[4];
                    vst1q_f32(t_arr, tmin_v);
                    const uint32_t first_lane = zapt_ctz32(m);
                    const PktStackItem4 cand{decode_child4(node, c), m, t_arr[first_lane], f_tmins[c]};
                    uint32_t pos = n_hits++;
                    while (pos > 0u && hits[pos - 1u].sort_tmin < cand.sort_tmin) {
                        hits[pos] = hits[pos - 1u];
                        --pos;
                    }
                    hits[pos] = cand;
                }
            }
            for (uint32_t i = 0u; i < n_hits; ++i) {
                if (sp < 256u) {
                    stack[sp++] = hits[i];
                }
            }
        }

        alignas(16) float out_t[4], out_u[4], out_v[4];
        alignas(16) uint32_t out_tri[4];
        vst1q_f32(out_t, best_t);
        vst1q_f32(out_u, best_u);
        vst1q_f32(out_v, best_v);
        vst1q_u32(out_tri, best_tri);
        for (uint32_t k = 0u; k < batch; ++k) {
            if (out_tri[k] != 0xFFFFFFFFu) {
                out_hits[base + k].t = out_t[k];
                out_hits[base + k].u = out_u[k];
                out_hits[base + k].v = out_v[k];
                out_hits[base + k].tri_id = out_tri[k];
            }
        }
    }
}

void intersect_single_qbvh4_neon(const AccelView& accel, const SingleRay& r, CompactHit& out_hit) {
    out_hit.t = 1e30f;
    out_hit.u = 0.0f;
    out_hit.v = 0.0f;
    out_hit.tri_id = 0xFFFFFFFFu;
    if (accel.qbvh4 == nullptr || accel.qbvh4_count == 0u) {
        intersect_single_hot_scalar(accel, r, out_hit);
        return;
    }

    const uint32_t sx_neg = (r.ix < 0.0f) ? 1u : 0u;
    const uint32_t sy_neg = (r.iy < 0.0f) ? 1u : 0u;
    const uint32_t sz_neg = (r.iz < 0.0f) ? 1u : 0u;
    const uint32_t sx_pos = sx_neg ^ 1u;
    const uint32_t sy_pos = sy_neg ^ 1u;
    const uint32_t sz_pos = sz_neg ^ 1u;

    const float32x4_t ox = vdupq_n_f32(r.ox);
    const float32x4_t oy = vdupq_n_f32(r.oy);
    const float32x4_t oz = vdupq_n_f32(r.oz);
    const float32x4_t dx = vdupq_n_f32(r.dx);
    const float32x4_t dy = vdupq_n_f32(r.dy);
    const float32x4_t dz = vdupq_n_f32(r.dz);
    const float32x4_t v_tnear = vdupq_n_f32(0.0001f);
    float32x4_t v_best_t = vdupq_n_f32(out_hit.t);

    WideStackItem4 stack[128];
    uint32_t sp = 0u;
    uint32_t cur_ref = 0u;
    float cur_tmin = -1e30f;

    while (true) {
        if (cur_tmin < out_hit.t) {
            if ((cur_ref & kWideLeafBit) != 0u) {
                const TriBlock4& blk = accel.tri_blocks4[cur_ref & ~kWideLeafBit];
                if (intersect_triblock4_single_neon(blk, ox, oy, oz, dx, dy, dz, out_hit)) {
                    v_best_t = vdupq_n_f32(out_hit.t);
                }
            } else {
                const QBvh4Node& node = accel.qbvh4[cur_ref];
                const float32x4_t px_v = vdupq_n_f32((node.ox - r.ox) * r.ix);
                const float32x4_t sx_v = vdupq_n_f32(exp2_i8_neon(node.ex) * r.ix);
                float32x4_t tmin = neon_max_f32(v_tnear, vaddq_f32(px_v, vmulq_f32(sx_v, load_u16x4_to_f32_neon(node.qx[sx_neg]))));
                float32x4_t tmax = vaddq_f32(px_v, vmulq_f32(sx_v, load_u16x4_to_f32_neon(node.qx[sx_pos])));

                const float32x4_t py_v = vdupq_n_f32((node.oy - r.oy) * r.iy);
                const float32x4_t sy_v = vdupq_n_f32(exp2_i8_neon(node.ey) * r.iy);
                tmin = neon_max_f32(tmin, vaddq_f32(py_v, vmulq_f32(sy_v, load_u16x4_to_f32_neon(node.qy[sy_neg]))));
                tmax = neon_min_f32(tmax, vaddq_f32(py_v, vmulq_f32(sy_v, load_u16x4_to_f32_neon(node.qy[sy_pos]))));

                const float32x4_t pz_v = vdupq_n_f32((node.oz - r.oz) * r.iz);
                const float32x4_t sz_v = vdupq_n_f32(exp2_i8_neon(node.ez) * r.iz);
                tmin = neon_max_f32(tmin, vaddq_f32(pz_v, vmulq_f32(sz_v, load_u16x4_to_f32_neon(node.qz[sz_neg]))));
                tmax = neon_min_f32(tmax, vaddq_f32(pz_v, vmulq_f32(sz_v, load_u16x4_to_f32_neon(node.qz[sz_pos]))));

                const uint32x4_t hit_vec = vandq_u32(vcgeq_f32(tmax, tmin), vcltq_f32(tmin, v_best_t));
                uint32_t mask = neon_movemask_u32(hit_vec) & node.valid_mask;
                if (mask != 0u) {
                    const uint32_t l0 = zapt_ctz32(mask);
                    mask &= mask - 1u;
                    if (mask == 0u) {
                        cur_ref = decode_child4(node, l0);
                        cur_tmin = -1e30f;
                        continue;
                    }
                    alignas(16) float tmins[4];
                    vst1q_f32(tmins, tmin);
                    const uint32_t l1 = zapt_ctz32(mask);
                    mask &= mask - 1u;
                    if (mask == 0u) {
                        const uint32_t r0 = decode_child4(node, l0);
                        const uint32_t r1 = decode_child4(node, l1);
                        const float t0 = tmins[l0];
                        const float t1 = tmins[l1];
                        if (t0 <= t1) {
                            if (sp < 128u) stack[sp++] = {r1, t1};
                            cur_ref = r0;
                            cur_tmin = t0;
                        } else {
                            if (sp < 128u) stack[sp++] = {r0, t0};
                            cur_ref = r1;
                            cur_tmin = t1;
                        }
                        continue;
                    }
                    WideStackItem4 hits[4];
                    hits[0] = {decode_child4(node, l0), tmins[l0]};
                    WideStackItem4 c1{decode_child4(node, l1), tmins[l1]};
                    if (hits[0].tmin < c1.tmin) { hits[1] = hits[0]; hits[0] = c1; }
                    else { hits[1] = c1; }
                    uint32_t n_hits = 2u;
                    while (mask != 0u) {
                        const uint32_t lane = zapt_ctz32(mask);
                        mask &= mask - 1u;
                        const WideStackItem4 cand{decode_child4(node, lane), tmins[lane]};
                        uint32_t pos = n_hits++;
                        while (pos > 0u && hits[pos - 1u].tmin < cand.tmin) {
                            hits[pos] = hits[pos - 1u];
                            --pos;
                        }
                        hits[pos] = cand;
                    }
                    for (uint32_t i = 0u; i + 1u < n_hits; ++i) {
                        if (sp < 128u) stack[sp++] = hits[i];
                    }
                    cur_ref = hits[n_hits - 1u].ref;
                    cur_tmin = hits[n_hits - 1u].tmin;
                    continue;
                }
            }
        }
        if (sp == 0u) {
            break;
        }
        const WideStackItem4 next = stack[--sp];
        cur_ref = next.ref;
        cur_tmin = next.tmin;
    }
}

namespace {

// ============================================================================
// V2.0 ARM64 NEON: 2-Way Continuous-Refill CWBVH4 Pool (1.66 KB L1D footprint)
// Mirrors isa_sse42.cpp 1:1 with strict no-FMA IEEE-754 order and branchless
// 1L node / 1L leaf prefetching for mobile, laptop, and cloud ARM64 cores.
// ============================================================================
ZAPT_FORCE_INLINE void prefetch_ref4_neon(const AccelView& accel, uint32_t ref) {
    const char* p = ((ref & kWideLeafBit) != 0u)
        ? reinterpret_cast<const char*>(&accel.tri_blocks4[ref & ~kWideLeafBit])
        : reinterpret_cast<const char*>(&accel.qbvh4[ref]);
    neon_prefetch_l1(p);
}

struct alignas(64) PoolRayState4 {
    // Cache Line 0 (exact 64 bytes): hot ray + closest hit + active cursor
    SingleRay r;         // 36 B
    CompactHit hit;      // 16 B
    uint32_t sp;         // 4 B
    uint32_t cur_ref;    // 4 B
    float cur_tmin;      // 4 B
    // Cache Line 1+: sign flags + compact traversal stack (uninitialized on init)
    uint8_t sx_neg;
    uint8_t sy_neg;
    uint8_t sz_neg;
    uint8_t ray_idx;
    uint32_t pad;
    WideStackItem4 stack[96];
};

ZAPT_FORCE_INLINE bool step_ray_qbvh4_neon(
    const AccelView& accel,
    PoolRayState4& st,
    float32x4_t v_tnear) {
    while (st.cur_tmin >= st.hit.t) {
        if (st.sp == 0u) {
            return false;
        }
        const WideStackItem4 next = st.stack[--st.sp];
        st.cur_ref = next.ref;
        st.cur_tmin = next.tmin;
    }

    const SingleRay& r = st.r;
    if ((st.cur_ref & kWideLeafBit) != 0u) {
        const TriBlock4& blk = accel.tri_blocks4[st.cur_ref & ~kWideLeafBit];
        (void)intersect_triblock4_single_neon(
            blk,
            vdupq_n_f32(r.ox), vdupq_n_f32(r.oy), vdupq_n_f32(r.oz),
            vdupq_n_f32(r.dx), vdupq_n_f32(r.dy), vdupq_n_f32(r.dz),
            st.hit);
        while (st.sp > 0u) {
            const WideStackItem4 next = st.stack[--st.sp];
            if (next.tmin < st.hit.t) {
                st.cur_ref = next.ref;
                st.cur_tmin = next.tmin;
                prefetch_ref4_neon(accel, st.cur_ref);
                return true;
            }
        }
        return false;
    }

    const QBvh4Node& node = accel.qbvh4[st.cur_ref];
    const uint32_t sx_neg = st.sx_neg, sy_neg = st.sy_neg, sz_neg = st.sz_neg;
    const uint32_t sx_pos = sx_neg ^ 1u, sy_pos = sy_neg ^ 1u, sz_pos = sz_neg ^ 1u;
    const float32x4_t v_best_t = vdupq_n_f32(st.hit.t);

    const float32x4_t px_v = vdupq_n_f32((node.ox - r.ox) * r.ix);
    const float32x4_t sx_v = vdupq_n_f32(exp2_i8_neon(node.ex) * r.ix);
    float32x4_t tmin = neon_max_f32(v_tnear, vaddq_f32(px_v, vmulq_f32(sx_v, load_u16x4_to_f32_neon(node.qx[sx_neg]))));
    float32x4_t tmax = vaddq_f32(px_v, vmulq_f32(sx_v, load_u16x4_to_f32_neon(node.qx[sx_pos])));

    const float32x4_t py_v = vdupq_n_f32((node.oy - r.oy) * r.iy);
    const float32x4_t sy_v = vdupq_n_f32(exp2_i8_neon(node.ey) * r.iy);
    tmin = neon_max_f32(tmin, vaddq_f32(py_v, vmulq_f32(sy_v, load_u16x4_to_f32_neon(node.qy[sy_neg]))));
    tmax = neon_min_f32(tmax, vaddq_f32(py_v, vmulq_f32(sy_v, load_u16x4_to_f32_neon(node.qy[sy_pos]))));

    const float32x4_t pz_v = vdupq_n_f32((node.oz - r.oz) * r.iz);
    const float32x4_t sz_v = vdupq_n_f32(exp2_i8_neon(node.ez) * r.iz);
    tmin = neon_max_f32(tmin, vaddq_f32(pz_v, vmulq_f32(sz_v, load_u16x4_to_f32_neon(node.qz[sz_neg]))));
    tmax = neon_min_f32(tmax, vaddq_f32(pz_v, vmulq_f32(sz_v, load_u16x4_to_f32_neon(node.qz[sz_pos]))));

    const uint32x4_t hit_vec = vandq_u32(vcgeq_f32(tmax, tmin), vcltq_f32(tmin, v_best_t));
    uint32_t mask = neon_movemask_u32(hit_vec) & node.valid_mask;
    if (mask != 0u) {
        const uint32_t l0 = zapt_ctz32(mask);
        mask &= mask - 1u;
        if (mask == 0u) {
            st.cur_ref = decode_child4(node, l0);
            st.cur_tmin = -1e30f;
            prefetch_ref4_neon(accel, st.cur_ref);
            return true;
        }
        alignas(16) float tmins[4];
        vst1q_f32(tmins, tmin);
        const uint32_t l1 = zapt_ctz32(mask);
        mask &= mask - 1u;
        if (mask == 0u) {
            const uint32_t r0 = decode_child4(node, l0);
            const uint32_t r1 = decode_child4(node, l1);
            const float t0 = tmins[l0];
            const float t1 = tmins[l1];
            if (t0 <= t1) {
                if (st.sp < 96u) st.stack[st.sp++] = {r1, t1};
                st.cur_ref = r0;
                st.cur_tmin = t0;
            } else {
                if (st.sp < 96u) st.stack[st.sp++] = {r0, t0};
                st.cur_ref = r1;
                st.cur_tmin = t1;
            }
            prefetch_ref4_neon(accel, st.cur_ref);
            return true;
        }
        WideStackItem4 hits[4];
        hits[0] = {decode_child4(node, l0), tmins[l0]};
        const WideStackItem4 c1{decode_child4(node, l1), tmins[l1]};
        if (hits[0].tmin < c1.tmin) { hits[1] = hits[0]; hits[0] = c1; }
        else { hits[1] = c1; }
        uint32_t n_hits = 2u;
        while (mask != 0u) {
            const uint32_t lane = zapt_ctz32(mask);
            mask &= mask - 1u;
            const WideStackItem4 cand{decode_child4(node, lane), tmins[lane]};
            uint32_t pos = n_hits++;
            while (pos > 0u && hits[pos - 1u].tmin < cand.tmin) {
                hits[pos] = hits[pos - 1u];
                --pos;
            }
            hits[pos] = cand;
        }
        for (uint32_t i = 0u; i + 1u < n_hits; ++i) {
            if (st.sp < 96u) st.stack[st.sp++] = hits[i];
        }
        st.cur_ref = hits[n_hits - 1u].ref;
        st.cur_tmin = hits[n_hits - 1u].tmin;
        prefetch_ref4_neon(accel, st.cur_ref);
        return true;
    }

    while (st.sp > 0u) {
        const WideStackItem4 next = st.stack[--st.sp];
        if (next.tmin < st.hit.t) {
            st.cur_ref = next.ref;
            st.cur_tmin = next.tmin;
            prefetch_ref4_neon(accel, st.cur_ref);
            return true;
        }
    }
    return false;
}

ZAPT_NOINLINE void intersect_pool2_qbvh4_neon(
    const AccelView& accel,
    const float* ox, const float* oy, const float* oz,
    const float* dx, const float* dy, const float* dz,
    const float* ix, const float* iy, const float* iz,
    uint32_t n_act,
    CompactHit* out_hits) {
    if (n_act == 0u) return;
    if (accel.qbvh4 == nullptr || accel.qbvh4_count == 0u) {
        for (uint32_t i = 0u; i < n_act; ++i) {
            const SingleRay sr{ox[i], oy[i], oz[i], dx[i], dy[i], dz[i], ix[i], iy[i], iz[i]};
            intersect_single_hot_scalar(accel, sr, out_hits[i]);
        }
        return;
    }
    if (n_act == 1u) {
        const SingleRay sr{ox[0], oy[0], oz[0], dx[0], dy[0], dz[0], ix[0], iy[0], iz[0]};
        intersect_single_qbvh4_neon(accel, sr, out_hits[0]);
        return;
    }

    const float32x4_t v_tnear = vdupq_n_f32(0.0001f);
    PoolRayState4 s0;
    PoolRayState4 s1;

    auto init_slot = [&](PoolRayState4& st, uint32_t ri) {
        st.r.ox = ox[ri]; st.r.oy = oy[ri]; st.r.oz = oz[ri];
        st.r.dx = dx[ri]; st.r.dy = dy[ri]; st.r.dz = dz[ri];
        st.r.ix = ix[ri]; st.r.iy = iy[ri]; st.r.iz = iz[ri];
        st.hit.t = 1e30f;
        st.hit.u = 0.0f;
        st.hit.v = 0.0f;
        st.hit.tri_id = 0xFFFFFFFFu;
        st.sp = 0u;
        st.cur_ref = 0u;
        st.cur_tmin = -1e30f;
        st.sx_neg = (st.r.ix < 0.0f) ? 1u : 0u;
        st.sy_neg = (st.r.iy < 0.0f) ? 1u : 0u;
        st.sz_neg = (st.r.iz < 0.0f) ? 1u : 0u;
        st.ray_idx = static_cast<uint8_t>(ri);
    };

    init_slot(s0, 0u);
    init_slot(s1, 1u);
    uint32_t next_ray = 2u;

    PoolRayState4* cur_st = &s0;
    PoolRayState4* alt_st = &s1;
    while (true) {
        if (!step_ray_qbvh4_neon(accel, *cur_st, v_tnear)) {
            out_hits[cur_st->ray_idx] = cur_st->hit;
            if (next_ray < n_act) {
                init_slot(*cur_st, next_ray++);
            } else if (alt_st != nullptr) {
                cur_st = alt_st;
                alt_st = nullptr;
                continue;
            } else {
                return;
            }
        }
        if (alt_st != nullptr) {
            PoolRayState4* tmp = cur_st;
            cur_st = alt_st;
            alt_st = tmp;
        }
    }
}

ZAPT_FORCE_INLINE float neon_floorf(float x) {
    return vgetq_lane_f32(vrndmq_f32(vdupq_n_f32(x)), 0);
}

inline void neon_det_sincos(float x, float& out_s, float& out_c) {
    constexpr float kInvHalfPi = 0.63661977236758134308f;
    constexpr float kHalfPiHi  = 1.5703125f;
    constexpr float kHalfPiMid = 4.837512969970703e-4f;
    constexpr float kHalfPiLo  = 7.549789948768648e-8f;
    const float kf = neon_floorf(x * kInvHalfPi + 0.5f);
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

inline PodVec3 neon_sample_tex(const TexturePodView& tex, float u, float v) {
    if (tex.width == 0u || tex.height == 0u || tex.rgb == nullptr) return {1.0f, 1.0f, 1.0f};
    const float fu = u - neon_floorf(u);
    const float fv = v - neon_floorf(v);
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

inline bool neon_shade_hit_cold(const BucketTaskPod& task,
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

    if (mat.type == 3u) {
        out_emission = pv_mul(throughput, {mat.emit_x, mat.emit_y, mat.emit_z});
        return false;
    }

    PodVec3 base_color{mat.albedo_x, mat.albedo_y, mat.albedo_z};
    if (mat.texture_id >= 0 && static_cast<uint32_t>(mat.texture_id) < task.texture_count) {
        base_color = pv_mul(base_color, neon_sample_tex(task.textures[static_cast<uint32_t>(mat.texture_id)], tu, tv));
    }

    PodVec3 next_dir{0.0f, 1.0f, 0.0f};
    PodVec3 next_origin = pv_add(hit_pos, pv_scale(ff_n, 0.0005f));

    if (mat.type == 0u) {
        const float r1 = pod_pcg_next_float(rng);
        const float r2 = pod_pcg_next_float(rng);
        float sp = 0.0f, cp = 0.0f;
        neon_det_sincos(kPodTwoPi * r1, sp, cp);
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
        neon_det_sincos(kPodTwoPi * r1, sp, cp);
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

inline float32x4_t neon_safe_inv4(float32x4_t c) {
    const uint32x4_t abs_mask  = vdupq_n_u32(0x7FFFFFFFu);
    const uint32x4_t sign_mask = vdupq_n_u32(0x80000000u);
    const uint32x4_t tiny = vcltq_f32(neon_and_f32(c, abs_mask), vdupq_n_f32(1e-8f));
    const float32x4_t fallback = vreinterpretq_f32_u32(
        vorrq_u32(vandq_u32(vreinterpretq_u32_f32(c), sign_mask),
                  vreinterpretq_u32_f32(vdupq_n_f32(1e8f))));
    const float32x4_t v_one = vdupq_n_f32(1.0f);
    const float32x4_t safe_c = neon_select_f32(tiny, v_one, c);
    return neon_select_f32(tiny, fallback, vdivq_f32(v_one, safe_c));
}

inline void generate_primary_packet_neon(
    const CameraPod& cam,
    const float* px_f, const float* py_f,
    const float* jx_f, const float* jy_f,
    uint32_t n_lanes,
    PacketRay16& pkt) {
    const float32x4_t v_ox = vdupq_n_f32(cam.pos_x);
    const float32x4_t v_oy = vdupq_n_f32(cam.pos_y);
    const float32x4_t v_oz = vdupq_n_f32(cam.pos_z);
    const float32x4_t v_fx = vdupq_n_f32(cam.fwd_x);
    const float32x4_t v_fy = vdupq_n_f32(cam.fwd_y);
    const float32x4_t v_fz = vdupq_n_f32(cam.fwd_z);
    const float32x4_t v_rx = vdupq_n_f32(cam.right_x);
    const float32x4_t v_ry = vdupq_n_f32(cam.right_y);
    const float32x4_t v_rz = vdupq_n_f32(cam.right_z);
    const float32x4_t v_ux = vdupq_n_f32(cam.up_x);
    const float32x4_t v_uy = vdupq_n_f32(cam.up_y);
    const float32x4_t v_uz = vdupq_n_f32(cam.up_z);
    const float32x4_t v_inv_w = vdupq_n_f32(cam.inv_w);
    const float32x4_t v_inv_h = vdupq_n_f32(cam.inv_h);
    const float32x4_t v_hw = vdupq_n_f32(cam.half_w);
    const float32x4_t v_hh = vdupq_n_f32(cam.half_h);
    const float32x4_t v_one = vdupq_n_f32(1.0f);
    const float32x4_t v_two = vdupq_n_f32(2.0f);
    const float32x4_t v_zero = vdupq_n_f32(0.0f);
    const float32x4_t v_eps2 = vdupq_n_f32(1e-20f);

    for (uint32_t base = 0u; base < n_lanes; base += 4u) {
        const float32x4_t u = vmulq_f32(vaddq_f32(vld1q_f32(px_f + base), vld1q_f32(jx_f + base)), v_inv_w);
        const float32x4_t v = vmulq_f32(vaddq_f32(vld1q_f32(py_f + base), vld1q_f32(jy_f + base)), v_inv_h);
        const float32x4_t sx = vmulq_f32(vsubq_f32(vmulq_f32(v_two, u), v_one), v_hw);
        const float32x4_t sy = vmulq_f32(vsubq_f32(v_one, vmulq_f32(v_two, v)), v_hh);

        const float32x4_t dx = vaddq_f32(vaddq_f32(v_fx, vmulq_f32(v_rx, sx)), vmulq_f32(v_ux, sy));
        const float32x4_t dy = vaddq_f32(vaddq_f32(v_fy, vmulq_f32(v_ry, sx)), vmulq_f32(v_uy, sy));
        const float32x4_t dz = vaddq_f32(vaddq_f32(v_fz, vmulq_f32(v_rz, sx)), vmulq_f32(v_uz, sy));

        const float32x4_t lsq = vaddq_f32(vaddq_f32(vmulq_f32(dx, dx), vmulq_f32(dy, dy)), vmulq_f32(dz, dz));
        const uint32x4_t ok = vcgtq_f32(lsq, v_eps2);
        const float32x4_t safe_lsq = neon_select_f32(ok, lsq, v_one);
        const float32x4_t inv_len = vdivq_f32(v_one, vsqrtq_f32(safe_lsq));

        const float32x4_t ndx = neon_select_f32(ok, vmulq_f32(dx, inv_len), v_zero);
        const float32x4_t ndy = neon_select_f32(ok, vmulq_f32(dy, inv_len), v_one);
        const float32x4_t ndz = neon_select_f32(ok, vmulq_f32(dz, inv_len), v_zero);

        vst1q_f32(pkt.ox + base, v_ox);
        vst1q_f32(pkt.oy + base, v_oy);
        vst1q_f32(pkt.oz + base, v_oz);
        vst1q_f32(pkt.dx + base, ndx);
        vst1q_f32(pkt.dy + base, ndy);
        vst1q_f32(pkt.dz + base, ndz);
        vst1q_f32(pkt.ix + base, neon_safe_inv4(ndx));
        vst1q_f32(pkt.iy + base, neon_safe_inv4(ndy));
        vst1q_f32(pkt.iz + base, neon_safe_inv4(ndz));
    }
}

// ============================================================================
// 4-Wide ARM NEON Bit-Exact (0-ULP) BSDF Math Primitives
// Strict IEEE-754 unfused evaluation order matching bsdf_pod.h & isa_sse42.cpp
// ============================================================================
inline void neon_det_sincos4(float32x4_t vx, float32x4_t& out_s, float32x4_t& out_c) {
    const float32x4_t kf = vrndmq_f32(vaddq_f32(
        vmulq_f32(vx, vdupq_n_f32(0.63661977236758134308f)), vdupq_n_f32(0.5f)));
    const uint32x4_t qu = vreinterpretq_u32_s32(vcvtq_s32_f32(kf));
    const float32x4_t r = vsubq_f32(
        vsubq_f32(
            vsubq_f32(vx, vmulq_f32(kf, vdupq_n_f32(1.5703125f))),
            vmulq_f32(kf, vdupq_n_f32(4.837512969970703e-4f))),
        vmulq_f32(kf, vdupq_n_f32(7.549789948768648e-8f)));
    const float32x4_t r2 = vmulq_f32(r, r);

    const float32x4_t sp = vaddq_f32(r, vmulq_f32(vmulq_f32(r, r2),
        vaddq_f32(vdupq_n_f32(-1.66666667e-1f),
            vmulq_f32(r2, vaddq_f32(vdupq_n_f32(8.33333333e-3f),
                vmulq_f32(r2, vaddq_f32(vdupq_n_f32(-1.98412698e-4f),
                    vmulq_f32(r2, vdupq_n_f32(2.75573192e-6f)))))))));
    const float32x4_t cp = vaddq_f32(vdupq_n_f32(1.0f), vmulq_f32(r2,
        vaddq_f32(vdupq_n_f32(-0.5f),
            vmulq_f32(r2, vaddq_f32(vdupq_n_f32(4.16666667e-2f),
                vmulq_f32(r2, vaddq_f32(vdupq_n_f32(-1.38888889e-3f),
                    vmulq_f32(r2, vdupq_n_f32(2.48015873e-5f)))))))));

    const uint32x4_t u1 = vdupq_n_u32(1u);
    const uint32x4_t u2 = vdupq_n_u32(2u);
    const uint32x4_t swap_m = vceqq_u32(vandq_u32(qu, u1), u1);
    const float32x4_t sin_mag = neon_select_f32(swap_m, cp, sp);
    const float32x4_t cos_mag = neon_select_f32(swap_m, sp, cp);

    const uint32x4_t sin_sign = vshlq_n_u32(vandq_u32(qu, u2), 30);
    const uint32x4_t cos_sign = vshlq_n_u32(vandq_u32(vaddq_u32(qu, u1), u2), 30);

    out_s = neon_xor_f32(sin_mag, sin_sign);
    out_c = neon_xor_f32(cos_mag, cos_sign);
}

inline float32x4_t neon_dot4(float32x4_t ax, float32x4_t ay, float32x4_t az,
                             float32x4_t bx, float32x4_t by, float32x4_t bz) {
    return vaddq_f32(vaddq_f32(vmulq_f32(ax, bx), vmulq_f32(ay, by)), vmulq_f32(az, bz));
}

inline void neon_cross4(float32x4_t ax, float32x4_t ay, float32x4_t az,
                        float32x4_t bx, float32x4_t by, float32x4_t bz,
                        float32x4_t& cx, float32x4_t& cy, float32x4_t& cz) {
    cx = vsubq_f32(vmulq_f32(ay, bz), vmulq_f32(az, by));
    cy = vsubq_f32(vmulq_f32(az, bx), vmulq_f32(ax, bz));
    cz = vsubq_f32(vmulq_f32(ax, by), vmulq_f32(ay, bx));
}

inline void neon_normalize4(float32x4_t vx, float32x4_t vy, float32x4_t vz,
                            float32x4_t& ox, float32x4_t& oy, float32x4_t& oz) {
    const float32x4_t v_one = vdupq_n_f32(1.0f);
    const float32x4_t v_zero = vdupq_n_f32(0.0f);
    const float32x4_t lsq = neon_dot4(vx, vy, vz, vx, vy, vz);
    const uint32x4_t ok = vcgtq_f32(lsq, vdupq_n_f32(1e-20f));
    const float32x4_t safe_lsq = neon_select_f32(ok, lsq, v_one);
    const float32x4_t inv_len = vdivq_f32(v_one, vsqrtq_f32(safe_lsq));
    ox = neon_select_f32(ok, vmulq_f32(vx, inv_len), v_zero);
    oy = neon_select_f32(ok, vmulq_f32(vy, inv_len), v_one);
    oz = neon_select_f32(ok, vmulq_f32(vz, inv_len), v_zero);
}

inline void neon_build_onb4(float32x4_t nx, float32x4_t ny, float32x4_t nz,
                            float32x4_t& tx, float32x4_t& ty, float32x4_t& tz,
                            float32x4_t& bx, float32x4_t& by, float32x4_t& bz) {
    const uint32x4_t abs_mask = vdupq_n_u32(0x7FFFFFFFu);
    const float32x4_t v_zero = vdupq_n_f32(0.0f);
    const float32x4_t v_one = vdupq_n_f32(1.0f);
    const uint32x4_t high_x = vcgtq_f32(neon_and_f32(nx, abs_mask), vdupq_n_f32(0.9f));
    const float32x4_t ax = neon_select_f32(high_x, v_zero, v_one);
    const float32x4_t ay = neon_select_f32(high_x, v_one, v_zero);
    float32x4_t rtx{}, rty{}, rtz{};
    neon_cross4(ax, ay, v_zero, nx, ny, nz, rtx, rty, rtz);
    neon_normalize4(rtx, rty, rtz, tx, ty, tz);
    neon_cross4(nx, ny, nz, tx, ty, tz, bx, by, bz);
}

inline void neon_reflect4(float32x4_t vx, float32x4_t vy, float32x4_t vz,
                          float32x4_t nx, float32x4_t ny, float32x4_t nz,
                          float32x4_t& rx, float32x4_t& ry, float32x4_t& rz) {
    const float32x4_t s = vmulq_f32(vdupq_n_f32(2.0f), neon_dot4(vx, vy, vz, nx, ny, nz));
    rx = vsubq_f32(vx, vmulq_f32(nx, s));
    ry = vsubq_f32(vy, vmulq_f32(ny, s));
    rz = vsubq_f32(vz, vmulq_f32(nz, s));
}

inline float32x4_t neon_schlick_fresnel4(float32x4_t cos_theta, float32x4_t ior) {
    const float32x4_t v_one = vdupq_n_f32(1.0f);
    const float32x4_t v_zero = vdupq_n_f32(0.0f);
    float32x4_t r0 = vdivq_f32(vsubq_f32(v_one, ior), vaddq_f32(v_one, ior));
    r0 = vmulq_f32(r0, r0);
    const float32x4_t m = neon_min_f32(v_one, neon_max_f32(v_zero, vsubq_f32(v_one, cos_theta)));
    const float32x4_t m2 = vmulq_f32(m, m);
    const float32x4_t m5 = vmulq_f32(vmulq_f32(m2, m2), m);
    return vaddq_f32(r0, vmulq_f32(vsubq_f32(v_one, r0), m5));
}

inline void neon_refract4(float32x4_t uvx, float32x4_t uvy, float32x4_t uvz,
                          float32x4_t nx, float32x4_t ny, float32x4_t nz,
                          float32x4_t ratio,
                          float32x4_t& rx, float32x4_t& ry, float32x4_t& rz) {
    const uint32x4_t sign_mask = vdupq_n_u32(0x80000000u);
    const float32x4_t v_one = vdupq_n_f32(1.0f);
    const float32x4_t v_zero = vdupq_n_f32(0.0f);
    const float32x4_t nuvx = neon_xor_f32(uvx, sign_mask);
    const float32x4_t nuvy = neon_xor_f32(uvy, sign_mask);
    const float32x4_t nuvz = neon_xor_f32(uvz, sign_mask);
    const float32x4_t cos_theta = neon_min_f32(neon_dot4(nuvx, nuvy, nuvz, nx, ny, nz), v_one);
    const float32x4_t px = vmulq_f32(vaddq_f32(uvx, vmulq_f32(nx, cos_theta)), ratio);
    const float32x4_t py = vmulq_f32(vaddq_f32(uvy, vmulq_f32(ny, cos_theta)), ratio);
    const float32x4_t pz = vmulq_f32(vaddq_f32(uvz, vmulq_f32(nz, cos_theta)), ratio);
    const float32x4_t k = neon_max_f32(v_zero, vsubq_f32(v_one, neon_dot4(px, py, pz, px, py, pz)));
    const float32x4_t neg_sqrt_k = neon_xor_f32(vsqrtq_f32(k), sign_mask);
    const float32x4_t sx = vaddq_f32(px, vmulq_f32(nx, neg_sqrt_k));
    const float32x4_t sy = vaddq_f32(py, vmulq_f32(ny, neg_sqrt_k));
    const float32x4_t sz = vaddq_f32(pz, vmulq_f32(nz, neg_sqrt_k));
    neon_normalize4(sx, sy, sz, rx, ry, rz);
}

// ============================================================================
// 4-Wide ARM NEON Vectorized BSDF Batch Shader (0-ULP Bit-Exact)
// ============================================================================
struct NeonShadeIn4 {
    alignas(16) float ox[4], oy[4], oz[4];
    alignas(16) float dx[4], dy[4], dz[4];
    alignas(16) float tpx[4], tpy[4], tpz[4];
    alignas(16) float ht[4], hu[4], hv[4];
    uint32_t tri_id[4];
    uint8_t src_slot[4];
    uint32_t count;
};

struct NeonShadeOut4 {
    alignas(16) float nox[4], noy[4], noz[4];
    alignas(16) float ndx[4], ndy[4], ndz[4];
    alignas(16) float nix[4], niy[4], niz[4];
    alignas(16) float tpx[4], tpy[4], tpz[4];
    uint32_t alive_mask;
};

inline void neon_shade_batch4(
    const BucketTaskPod& task,
    const NeonShadeIn4& in,
    PodPcg32* rngs_by_slot,
    PodVec3* tile_accum,
    NeonShadeOut4& out) {
    const uint32_t n = in.count;
    out.alive_mask = 0u;
    if (n == 0u) return;

    alignas(16) float n0x[4]{}, n0y[4]{}, n0z[4]{};
    alignas(16) float n1x[4]{}, n1y[4]{}, n1z[4]{};
    alignas(16) float n2x[4]{}, n2y[4]{}, n2z[4]{};
    alignas(16) float bcx[4]{}, bcy[4]{}, bcz[4]{};
    alignas(16) float rough[4]{}, ior_a[4]{};
    alignas(16) float r1_a[4]{}, r2_a[4]{};
    int32_t tex_id[4]{};
    uint32_t m_matte = 0u, m_metal = 0u, m_glass = 0u, m_emit = 0u, m_tex = 0u;

    for (uint32_t k = 0u; k < n; ++k) {
        if (k + 1u < n) {
            neon_prefetch_l1(&task.cold_shade[in.tri_id[k + 1u]]);
        }
        const ColdShade& cs = task.cold_shade[in.tri_id[k]];
        n0x[k] = cs.n0x; n0y[k] = cs.n0y; n0z[k] = cs.n0z;
        n1x[k] = cs.n1x; n1y[k] = cs.n1y; n1z[k] = cs.n1z;
        n2x[k] = cs.n2x; n2y[k] = cs.n2y; n2z[k] = cs.n2z;

        const MaterialPod& mat = task.materials[cs.material_id];
        tex_id[k] = mat.texture_id;
        rough[k] = mat.roughness;
        ior_a[k] = (mat.ior > 0.0f) ? mat.ior : 1.5f;

        if (mat.type == 3u) {
            m_emit |= (1u << k);
            const uint32_t px_lane = in.src_slot[k];
            tile_accum[px_lane].x += in.tpx[k] * mat.emit_x;
            tile_accum[px_lane].y += in.tpy[k] * mat.emit_y;
            tile_accum[px_lane].z += in.tpz[k] * mat.emit_z;
            bcx[k] = 1.0f; bcy[k] = 1.0f; bcz[k] = 1.0f;
        } else {
            bcx[k] = mat.albedo_x; bcy[k] = mat.albedo_y; bcz[k] = mat.albedo_z;
            if (mat.texture_id >= 0 && static_cast<uint32_t>(mat.texture_id) < task.texture_count) {
                m_tex |= (1u << k);
            }
            if (mat.type == 0u) {
                m_matte |= (1u << k);
                PodPcg32& rng = rngs_by_slot[in.src_slot[k]];
                r1_a[k] = pod_pcg_next_float(rng);
                r2_a[k] = pod_pcg_next_float(rng);
            } else if (mat.type == 1u) {
                m_metal |= (1u << k);
                PodPcg32& rng = rngs_by_slot[in.src_slot[k]];
                r1_a[k] = pod_pcg_next_float(rng);
                r2_a[k] = pod_pcg_next_float(rng);
            } else {
                m_glass |= (1u << k);
            }
        }
    }

    const uint32_t alive_mask = ((1u << n) - 1u) & ~m_emit;
    out.alive_mask = alive_mask;
    if (alive_mask == 0u) return;

    for (uint32_t k = n; k < 4u; ++k) {
        n0y[k] = 1.0f; ior_a[k] = 1.5f; rough[k] = 0.2f;
    }

    const float32x4_t v_one = vdupq_n_f32(1.0f);
    const float32x4_t v_zero = vdupq_n_f32(0.0f);
    const uint32x4_t sign_mask = vdupq_n_u32(0x80000000u);
    const float32x4_t v_eps_off = vdupq_n_f32(0.0005f);
    static constexpr uint32_t kLaneBits[4] = {1u, 2u, 4u, 8u};
    const uint32x4_t lane_bits = vld1q_u32(kLaneBits);

    const float32x4_t hu = vld1q_f32(in.hu);
    const float32x4_t hv = vld1q_f32(in.hv);
    const float32x4_t hw = vsubq_f32(vsubq_f32(v_one, hu), hv);

    const float32x4_t inx = vaddq_f32(vaddq_f32(vmulq_f32(vld1q_f32(n0x), hw), vmulq_f32(vld1q_f32(n1x), hu)), vmulq_f32(vld1q_f32(n2x), hv));
    const float32x4_t iny = vaddq_f32(vaddq_f32(vmulq_f32(vld1q_f32(n0y), hw), vmulq_f32(vld1q_f32(n1y), hu)), vmulq_f32(vld1q_f32(n2y), hv));
    const float32x4_t inz = vaddq_f32(vaddq_f32(vmulq_f32(vld1q_f32(n0z), hw), vmulq_f32(vld1q_f32(n1z), hu)), vmulq_f32(vld1q_f32(n2z), hv));
    float32x4_t nx{}, ny{}, nz{};
    neon_normalize4(inx, iny, inz, nx, ny, nz);

    const float32x4_t rdx = vld1q_f32(in.dx);
    const float32x4_t rdy = vld1q_f32(in.dy);
    const float32x4_t rdz = vld1q_f32(in.dz);
    const uint32x4_t front_face = vcltq_f32(neon_dot4(rdx, rdy, rdz, nx, ny, nz), v_zero);
    const float32x4_t ffnx = neon_select_f32(front_face, nx, neon_xor_f32(nx, sign_mask));
    const float32x4_t ffny = neon_select_f32(front_face, ny, neon_xor_f32(ny, sign_mask));
    const float32x4_t ffnz = neon_select_f32(front_face, nz, neon_xor_f32(nz, sign_mask));

    const float32x4_t ht = vld1q_f32(in.ht);
    const float32x4_t hpx = vaddq_f32(vld1q_f32(in.ox), vmulq_f32(rdx, ht));
    const float32x4_t hpy = vaddq_f32(vld1q_f32(in.oy), vmulq_f32(rdy, ht));
    const float32x4_t hpz = vaddq_f32(vld1q_f32(in.oz), vmulq_f32(rdz, ht));

    if (m_tex != 0u) {
        alignas(16) float u0a[4]{}, u1a[4]{}, u2a[4]{};
        alignas(16) float v0a[4]{}, v1a[4]{}, v2a[4]{};
        uint32_t tgm = m_tex;
        while (tgm != 0u) {
            const uint32_t k = zapt_ctz32(tgm);
            tgm &= tgm - 1u;
            const ColdShade& cs = task.cold_shade[in.tri_id[k]];
            u0a[k] = cs.u0; u1a[k] = cs.u1; u2a[k] = cs.u2;
            v0a[k] = cs.v0_uv; v1a[k] = cs.v1_uv; v2a[k] = cs.v2_uv;
        }
        const float32x4_t tu = vaddq_f32(vaddq_f32(vmulq_f32(vld1q_f32(u0a), hw), vmulq_f32(vld1q_f32(u1a), hu)), vmulq_f32(vld1q_f32(u2a), hv));
        const float32x4_t tv = vaddq_f32(vaddq_f32(vmulq_f32(vld1q_f32(v0a), hw), vmulq_f32(vld1q_f32(v1a), hu)), vmulq_f32(vld1q_f32(v2a), hv));
        const float32x4_t fu = vsubq_f32(tu, vrndmq_f32(tu));
        const float32x4_t fv = vsubq_f32(tv, vrndmq_f32(tv));
        alignas(16) float fu_a[4], fv_a[4];
        vst1q_f32(fu_a, fu);
        vst1q_f32(fv_a, fv);
        constexpr float inv255 = 1.0f / 255.0f;
        uint32_t tm = m_tex;
        while (tm != 0u) {
            const uint32_t k = zapt_ctz32(tm);
            tm &= tm - 1u;
            const TexturePodView& tex = task.textures[static_cast<uint32_t>(tex_id[k])];
            if (tex.width > 0u && tex.height > 0u && tex.rgb != nullptr) {
                uint32_t px = static_cast<uint32_t>(fu_a[k] * static_cast<float>(tex.width));
                uint32_t py = static_cast<uint32_t>(fv_a[k] * static_cast<float>(tex.height));
                if (px >= tex.width)  px = tex.width - 1u;
                if (py >= tex.height) py = tex.height - 1u;
                const size_t idx = (static_cast<size_t>(py) * static_cast<size_t>(tex.width) + static_cast<size_t>(px)) * 3u;
                bcx[k] *= static_cast<float>(tex.rgb[idx + 0u]) * inv255;
                bcy[k] *= static_cast<float>(tex.rgb[idx + 1u]) * inv255;
                bcz[k] *= static_cast<float>(tex.rgb[idx + 2u]) * inv255;
            }
        }
    }

    const float32x4_t v_bcx = vld1q_f32(bcx);
    const float32x4_t v_bcy = vld1q_f32(bcy);
    const float32x4_t v_bcz = vld1q_f32(bcz);
    const float32x4_t tpx_in = vld1q_f32(in.tpx);
    const float32x4_t tpy_in = vld1q_f32(in.tpy);
    const float32x4_t tpz_in = vld1q_f32(in.tpz);

    float32x4_t out_ox = vaddq_f32(hpx, vmulq_f32(ffnx, v_eps_off));
    float32x4_t out_oy = vaddq_f32(hpy, vmulq_f32(ffny, v_eps_off));
    float32x4_t out_oz = vaddq_f32(hpz, vmulq_f32(ffnz, v_eps_off));
    float32x4_t out_dx = v_zero;
    float32x4_t out_dy = v_one;
    float32x4_t out_dz = v_zero;
    float32x4_t out_tpx = vmulq_f32(tpx_in, v_bcx);
    float32x4_t out_tpy = vmulq_f32(tpy_in, v_bcy);
    float32x4_t out_tpz = vmulq_f32(tpz_in, v_bcz);

    if ((m_matte | m_metal) != 0u) {
        float32x4_t tx{}, ty{}, tz{}, bx{}, by{}, bz{};
        neon_build_onb4(ffnx, ffny, ffnz, tx, ty, tz, bx, by, bz);
        float32x4_t sp{}, cp{};
        neon_det_sincos4(vmulq_f32(vdupq_n_f32(kPodTwoPi), vld1q_f32(r1_a)), sp, cp);
        const float32x4_t r2 = vld1q_f32(r2_a);

        if (m_matte != 0u) {
            const float32x4_t r = vsqrtq_f32(r2);
            const float32x4_t z = vsqrtq_f32(neon_max_f32(v_zero, vsubq_f32(v_one, r2)));
            const float32x4_t rcp = vmulq_f32(r, cp);
            const float32x4_t rsp = vmulq_f32(r, sp);
            const float32x4_t mdx = vaddq_f32(vaddq_f32(vmulq_f32(tx, rcp), vmulq_f32(bx, rsp)), vmulq_f32(ffnx, z));
            const float32x4_t mdy = vaddq_f32(vaddq_f32(vmulq_f32(ty, rcp), vmulq_f32(by, rsp)), vmulq_f32(ffny, z));
            const float32x4_t mdz = vaddq_f32(vaddq_f32(vmulq_f32(tz, rcp), vmulq_f32(bz, rsp)), vmulq_f32(ffnz, z));
            neon_normalize4(mdx, mdy, mdz, out_dx, out_dy, out_dz);
        }

        if (m_metal != 0u) {
            const float32x4_t vr = vld1q_f32(rough);
            const float32x4_t alpha = neon_max_f32(vdupq_n_f32(0.02f), vmulq_f32(vr, vr));
            const float32x4_t a2m1 = vsubq_f32(vmulq_f32(alpha, alpha), v_one);
            const float32x4_t denom = vaddq_f32(v_one, vmulq_f32(a2m1, r2));
            const float32x4_t cos_t = vsqrtq_f32(vdivq_f32(vsubq_f32(v_one, r2), denom));
            const float32x4_t sin_t = vsqrtq_f32(neon_max_f32(v_zero, vsubq_f32(v_one, vmulq_f32(cos_t, cos_t))));
            const float32x4_t scp = vmulq_f32(sin_t, cp);
            const float32x4_t ssp = vmulq_f32(sin_t, sp);
            const float32x4_t rhx = vaddq_f32(vaddq_f32(vmulq_f32(tx, scp), vmulq_f32(bx, ssp)), vmulq_f32(ffnx, cos_t));
            const float32x4_t rhy = vaddq_f32(vaddq_f32(vmulq_f32(ty, scp), vmulq_f32(by, ssp)), vmulq_f32(ffny, cos_t));
            const float32x4_t rhz = vaddq_f32(vaddq_f32(vmulq_f32(tz, scp), vmulq_f32(bz, ssp)), vmulq_f32(ffnz, cos_t));
            float32x4_t hx{}, hy{}, hz{};
            neon_normalize4(rhx, rhy, rhz, hx, hy, hz);
            float32x4_t rx{}, ry{}, rz{}, ndx{}, ndy{}, ndz{};
            neon_reflect4(rdx, rdy, rdz, hx, hy, hz, rx, ry, rz);
            neon_normalize4(rx, ry, rz, ndx, ndy, ndz);
            const uint32x4_t below = vcleq_f32(neon_dot4(ndx, ndy, ndz, ffnx, ffny, ffnz), v_zero);
            if ((neon_movemask_u32(below) & m_metal) != 0u) {
                float32x4_t fx{}, fy{}, fz{}, fdx{}, fdy{}, fdz{};
                neon_reflect4(rdx, rdy, rdz, ffnx, ffny, ffnz, fx, fy, fz);
                neon_normalize4(fx, fy, fz, fdx, fdy, fdz);
                ndx = neon_select_f32(below, fdx, ndx);
                ndy = neon_select_f32(below, fdy, ndy);
                ndz = neon_select_f32(below, fdz, ndz);
            }
            if (m_matte == 0u) {
                out_dx = ndx; out_dy = ndy; out_dz = ndz;
            } else {
                const uint32x4_t metal_v = vceqq_u32(vandq_u32(vdupq_n_u32(m_metal), lane_bits), lane_bits);
                out_dx = neon_select_f32(metal_v, ndx, out_dx);
                out_dy = neon_select_f32(metal_v, ndy, out_dy);
                out_dz = neon_select_f32(metal_v, ndz, out_dz);
            }
        }
    }

    if (m_glass != 0u) {
        const float32x4_t v_ior = vld1q_f32(ior_a);
        const float32x4_t ratio = neon_select_f32(front_face, vdivq_f32(v_one, v_ior), v_ior);
        const float32x4_t nrdx = neon_xor_f32(rdx, sign_mask);
        const float32x4_t nrdy = neon_xor_f32(rdy, sign_mask);
        const float32x4_t nrdz = neon_xor_f32(rdz, sign_mask);
        const float32x4_t cos_t = neon_min_f32(neon_dot4(nrdx, nrdy, nrdz, ffnx, ffny, ffnz), v_one);
        const float32x4_t sin_t = vsqrtq_f32(neon_max_f32(v_zero, vsubq_f32(v_one, vmulq_f32(cos_t, cos_t))));
        const uint32x4_t tir = vcgtq_f32(vmulq_f32(ratio, sin_t), v_one);
        const float32x4_t fres = neon_schlick_fresnel4(cos_t, v_ior);

        const uint32_t tir_bits = neon_movemask_u32(tir);
        alignas(16) float fres_a[4];
        vst1q_f32(fres_a, fres);

        uint32_t g_refl_mask = 0u;
        uint32_t g_refr_mask = 0u;
        uint32_t gm = m_glass;
        while (gm != 0u) {
            const uint32_t k = zapt_ctz32(gm);
            gm &= gm - 1u;
            if ((tir_bits & (1u << k)) != 0u) {
                g_refl_mask |= (1u << k); // Short-circuit: DO NOT draw rng on TIR
            } else {
                const float u_f = pod_pcg_next_float(rngs_by_slot[in.src_slot[k]]);
                if (fres_a[k] > u_f) g_refl_mask |= (1u << k);
                else                 g_refr_mask |= (1u << k);
            }
        }

        if (g_refl_mask != 0u) {
            float32x4_t rx{}, ry{}, rz{}, gdx{}, gdy{}, gdz{};
            neon_reflect4(rdx, rdy, rdz, ffnx, ffny, ffnz, rx, ry, rz);
            neon_normalize4(rx, ry, rz, gdx, gdy, gdz);
            const uint32x4_t refl_v = vceqq_u32(vandq_u32(vdupq_n_u32(g_refl_mask), lane_bits), lane_bits);
            out_dx  = neon_select_f32(refl_v, gdx,    out_dx);
            out_dy  = neon_select_f32(refl_v, gdy,    out_dy);
            out_dz  = neon_select_f32(refl_v, gdz,    out_dz);
            out_tpx = neon_select_f32(refl_v, tpx_in, out_tpx);
            out_tpy = neon_select_f32(refl_v, tpy_in, out_tpy);
            out_tpz = neon_select_f32(refl_v, tpz_in, out_tpz);
        }
        if (g_refr_mask != 0u) {
            float32x4_t gdx{}, gdy{}, gdz{};
            neon_refract4(rdx, rdy, rdz, ffnx, ffny, ffnz, ratio, gdx, gdy, gdz);
            const uint32x4_t refr_v = vceqq_u32(vandq_u32(vdupq_n_u32(g_refr_mask), lane_bits), lane_bits);
            out_dx = neon_select_f32(refr_v, gdx, out_dx);
            out_dy = neon_select_f32(refr_v, gdy, out_dy);
            out_dz = neon_select_f32(refr_v, gdz, out_dz);
            out_ox = neon_select_f32(refr_v, vsubq_f32(hpx, vmulq_f32(ffnx, v_eps_off)), out_ox);
            out_oy = neon_select_f32(refr_v, vsubq_f32(hpy, vmulq_f32(ffny, v_eps_off)), out_oy);
            out_oz = neon_select_f32(refr_v, vsubq_f32(hpz, vmulq_f32(ffnz, v_eps_off)), out_oz);
        }
    }

    float32x4_t fdx{}, fdy{}, fdz{};
    neon_normalize4(out_dx, out_dy, out_dz, fdx, fdy, fdz);
    vst1q_f32(out.nox, out_ox);
    vst1q_f32(out.noy, out_oy);
    vst1q_f32(out.noz, out_oz);
    vst1q_f32(out.ndx, fdx);
    vst1q_f32(out.ndy, fdy);
    vst1q_f32(out.ndz, fdz);
    vst1q_f32(out.nix, neon_safe_inv4(fdx));
    vst1q_f32(out.niy, neon_safe_inv4(fdy));
    vst1q_f32(out.niz, neon_safe_inv4(fdz));
    vst1q_f32(out.tpx, out_tpx);
    vst1q_f32(out.tpy, out_tpy);
    vst1q_f32(out.tpz, out_tpz);
}

} // namespace

bool render_bucket_neon(const BucketTaskPod& task) {
    const uint32_t w = task.img_w;
    const uint32_t bw = task.x1 - task.x0;
    const uint32_t spp = task.spp;
    const uint32_t max_bounces = task.max_bounces;

    struct alignas(16) ActiveRays16 {
        float ox[16], oy[16], oz[16];
        float dx[16], dy[16], dz[16];
        float ix[16], iy[16], iz[16];
        float tpx[16], tpy[16], tpz[16];
        uint8_t px_lane[16];
        uint32_t count;
    };

    for (uint32_t ty = task.y0; ty < task.y1; ty += 4u) {
        const uint32_t th = (task.y1 - ty < 4u) ? (task.y1 - ty) : 4u;
        for (uint32_t tx = task.x0; tx < task.x1; tx += 4u) {
            if (pod_is_cancelled(task)) {
                return false;
            }
            const uint32_t tw = (task.x1 - tx < 4u) ? (task.x1 - tx) : 4u;
            PodVec3 tile_accum[16]{};
            uint8_t lane_x[16]{};
            uint8_t lane_y[16]{};
            alignas(16) float lane_px_f[16]{};
            alignas(16) float lane_py_f[16]{};
            uint64_t lane_pid_hash[16]{};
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

            PacketRay16 pkt{};
            PodPcg32 rngs[16];
            alignas(16) float jx_f[16]{};
            alignas(16) float jy_f[16]{};
            CompactHit hits[16];
            ActiveRays16 buf_a;
            ActiveRays16 buf_b;
            NeonShadeIn4 sh_in{};
            NeonShadeOut4 sh_out;

            for (uint32_t s = 0u; s < spp; ++s) {
                if ((s & 63u) == 63u && pod_is_cancelled(task)) {
                    return false;
                }
                pkt.count = n_lanes;
                const uint64_t sample_offset = static_cast<uint64_t>(s) * 0xBF58476D1CE4E5B9ull;
                const uint64_t sample_seq = static_cast<uint64_t>(s) + 1u;

                for (uint32_t k = 0u; k < n_lanes; ++k) {
                    pod_pcg_seed(rngs[k], lane_pid_hash[k] + sample_offset, sample_seq);
                    jx_f[k] = pod_pcg_next_float(rngs[k]);
                    jy_f[k] = pod_pcg_next_float(rngs[k]);
                }

                generate_primary_packet_neon(task.cam, lane_px_f, lane_py_f, jx_f, jy_f, n_lanes, pkt);
                intersect_packet_neon(task.accel, pkt, hits);

                if (max_bounces <= 1u) {
                    for (uint32_t k = 0u; k < n_lanes; ++k) {
                        if (hits[k].tri_id == 0xFFFFFFFFu) {
                            tile_accum[k] = pv_add(tile_accum[k], pod_env_background({pkt.dx[k], pkt.dy[k], pkt.dz[k]}));
                        } else {
                            const MaterialPod& mat = task.materials[task.cold_shade[hits[k].tri_id].material_id];
                            if (mat.type == 3u) {
                                tile_accum[k].x += mat.emit_x;
                                tile_accum[k].y += mat.emit_y;
                                tile_accum[k].z += mat.emit_z;
                            }
                        }
                    }
                    continue;
                }

                buf_a.count = 0u;
                buf_b.count = 0u;
                ActiveRays16* cur = &buf_a;
                ActiveRays16* nxt = &buf_b;
                sh_in.count = 0u;
                auto flush_shade_into = [&](ActiveRays16& dst) {
                    if (sh_in.count == 0u) return;
                    neon_shade_batch4(task, sh_in, rngs, tile_accum, sh_out);
                    uint32_t am = sh_out.alive_mask;
                    while (am != 0u) {
                        const uint32_t j = zapt_ctz32(am);
                        am &= am - 1u;
                        const uint32_t d = dst.count++;
                        dst.ox[d] = sh_out.nox[j];  dst.oy[d] = sh_out.noy[j];  dst.oz[d] = sh_out.noz[j];
                        dst.dx[d] = sh_out.ndx[j];  dst.dy[d] = sh_out.ndy[j];  dst.dz[d] = sh_out.ndz[j];
                        dst.ix[d] = sh_out.nix[j];  dst.iy[d] = sh_out.niy[j];  dst.iz[d] = sh_out.niz[j];
                        dst.tpx[d] = sh_out.tpx[j]; dst.tpy[d] = sh_out.tpy[j]; dst.tpz[d] = sh_out.tpz[j];
                        dst.px_lane[d] = sh_in.src_slot[j];
                    }
                    sh_in.count = 0u;
                };

                for (uint32_t k = 0u; k < n_lanes; ++k) {
                    if (hits[k].tri_id == 0xFFFFFFFFu) {
                        tile_accum[k] = pv_add(tile_accum[k], pod_env_background({pkt.dx[k], pkt.dy[k], pkt.dz[k]}));
                        continue;
                    }
                    const uint32_t c = sh_in.count++;
                    sh_in.ox[c] = pkt.ox[k]; sh_in.oy[c] = pkt.oy[k]; sh_in.oz[c] = pkt.oz[k];
                    sh_in.dx[c] = pkt.dx[k]; sh_in.dy[c] = pkt.dy[k]; sh_in.dz[c] = pkt.dz[k];
                    sh_in.tpx[c] = 1.0f;     sh_in.tpy[c] = 1.0f;     sh_in.tpz[c] = 1.0f;
                    sh_in.ht[c] = hits[k].t; sh_in.hu[c] = hits[k].u; sh_in.hv[c] = hits[k].v;
                    sh_in.tri_id[c] = hits[k].tri_id;
                    sh_in.src_slot[c] = static_cast<uint8_t>(k);
                    if (sh_in.count == 4u) {
                        flush_shade_into(*cur);
                    }
                }
                flush_shade_into(*cur);

                for (uint32_t bounce = 1u; bounce < max_bounces && cur->count > 0u; ++bounce) {
                    const uint32_t n_act = cur->count;

                    if (n_act == 1u) {
                        const uint32_t lane = cur->px_lane[0];
                        PodRay ray{
                            {cur->ox[0], cur->oy[0], cur->oz[0]},
                            {cur->dx[0], cur->dy[0], cur->dz[0]},
                            {cur->ix[0], cur->iy[0], cur->iz[0]}
                        };
                        PodVec3 tp{cur->tpx[0], cur->tpy[0], cur->tpz[0]};
                        PodPcg32 rng = rngs[lane];
                        for (uint32_t b = bounce; b < max_bounces; ++b) {
                            CompactHit hit{};
                            intersect_single_qbvh4_neon(task.accel, pod_to_single_ray(ray), hit);
                            if (hit.tri_id == 0xFFFFFFFFu) {
                                tile_accum[lane] = pv_add(tile_accum[lane], pv_mul(tp, pod_env_background(ray.dir)));
                                break;
                            }
                            if (b + 1u == max_bounces) {
                                const MaterialPod& mat = task.materials[task.cold_shade[hit.tri_id].material_id];
                                if (mat.type == 3u) {
                                    tile_accum[lane].x += tp.x * mat.emit_x;
                                    tile_accum[lane].y += tp.y * mat.emit_y;
                                    tile_accum[lane].z += tp.z * mat.emit_z;
                                }
                                break;
                            }
                            PodVec3 emission{};
                            PodRay next_ray{};
                            if (!neon_shade_hit_cold(task, ray, hit, tp, rng, emission, next_ray)) {
                                tile_accum[lane] = pv_add(tile_accum[lane], emission);
                                break;
                            }
                            ray = next_ray;
                        }
                        break;
                    }

                    intersect_pool2_qbvh4_neon(
                        task.accel,
                        cur->ox, cur->oy, cur->oz,
                        cur->dx, cur->dy, cur->dz,
                        cur->ix, cur->iy, cur->iz,
                        n_act, hits);

                    if (bounce + 1u == max_bounces) {
                        for (uint32_t i = 0u; i < n_act; ++i) {
                            const uint32_t lane = cur->px_lane[i];
                            if (hits[i].tri_id == 0xFFFFFFFFu) {
                                const PodVec3 env = pod_env_background({cur->dx[i], cur->dy[i], cur->dz[i]});
                                tile_accum[lane].x += cur->tpx[i] * env.x;
                                tile_accum[lane].y += cur->tpy[i] * env.y;
                                tile_accum[lane].z += cur->tpz[i] * env.z;
                            } else {
                                const MaterialPod& mat = task.materials[task.cold_shade[hits[i].tri_id].material_id];
                                if (mat.type == 3u) {
                                    tile_accum[lane].x += cur->tpx[i] * mat.emit_x;
                                    tile_accum[lane].y += cur->tpy[i] * mat.emit_y;
                                    tile_accum[lane].z += cur->tpz[i] * mat.emit_z;
                                }
                            }
                        }
                        break;
                    }

                    nxt->count = 0u;
                    sh_in.count = 0u;
                    for (uint32_t i = 0u; i < n_act; ++i) {
                        const uint32_t lane = cur->px_lane[i];
                        if (hits[i].tri_id == 0xFFFFFFFFu) {
                            const PodVec3 env = pod_env_background({cur->dx[i], cur->dy[i], cur->dz[i]});
                            tile_accum[lane].x += cur->tpx[i] * env.x;
                            tile_accum[lane].y += cur->tpy[i] * env.y;
                            tile_accum[lane].z += cur->tpz[i] * env.z;
                            continue;
                        }
                        const uint32_t c = sh_in.count++;
                        sh_in.ox[c] = cur->ox[i];   sh_in.oy[c] = cur->oy[i];   sh_in.oz[c] = cur->oz[i];
                        sh_in.dx[c] = cur->dx[i];   sh_in.dy[c] = cur->dy[i];   sh_in.dz[c] = cur->dz[i];
                        sh_in.tpx[c] = cur->tpx[i]; sh_in.tpy[c] = cur->tpy[i]; sh_in.tpz[c] = cur->tpz[i];
                        sh_in.ht[c] = hits[i].t;    sh_in.hu[c] = hits[i].u;    sh_in.hv[c] = hits[i].v;
                        sh_in.tri_id[c] = hits[i].tri_id;
                        sh_in.src_slot[c] = static_cast<uint8_t>(lane);
                        if (sh_in.count == 4u) {
                            flush_shade_into(*nxt);
                        }
                    }
                    flush_shade_into(*nxt);
                    ActiveRays16* tmp_ptr = cur;
                    cur = nxt;
                    nxt = tmp_ptr;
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
