#define ZAPT_SIMD_KERNEL_ONLY
#include "contracts/accel_types.h"
#include "contracts/bsdf_pod.h"
#include <cstring>
#ifdef _MSC_VER
#include <intrin.h>
#endif
#include <immintrin.h>

#if !defined(__AVX512F__)
#error "isa_avx512.cpp must be compiled with /arch:AVX512"
#endif

#ifdef _MSC_VER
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
#ifdef _MSC_VER
    unsigned long idx = 0;
    _BitScanForward(&idx, mask);
    return static_cast<uint32_t>(idx);
#else
    return static_cast<uint32_t>(__builtin_ctz(mask));
#endif
}

inline float exp2_i8_avx512(int8_t e) {
    const uint32_t bits = static_cast<uint32_t>(static_cast<int32_t>(e) + 127) << 23u;
    float f = 1.0f;
    std::memcpy(&f, &bits, sizeof(f));
    return f;
}

inline uint32_t decode_child8(const QBvh8Node& node, uint32_t lane) {
    const uint8_t m = node.child_meta[lane];
    return ((m & 0x80u) != 0u)
        ? (kWideLeafBit | (node.tri_base + static_cast<uint32_t>(m & 0x07u)))
        : (node.child_base + static_cast<uint32_t>(m & 0x07u));
}

inline __m256 load_u16x8_to_f32_evex(const uint16_t* ptr8) {
    const __m128i v_u16 = _mm_loadu_si128(reinterpret_cast<const __m128i*>(ptr8));
    return _mm256_cvtepi32_ps(_mm256_cvtepu16_epi32(v_u16));
}

inline __m512 pack_dual_f32(float a, float b) {
    return _mm512_insertf32x8(_mm512_castps256_ps512(_mm256_set1_ps(a)), _mm256_set1_ps(b), 1);
}

inline __m512 broadcast_f32x8_to_zmm(const float* ptr8) {
    const __m256 v = _mm256_load_ps(ptr8);
    return _mm512_insertf32x8(_mm512_castps256_ps512(v), v, 1);
}

// Fast 11-op sign-indexed shared-origin 512-bit slab test (exact IEEE-754 bit-identical when use_frustum==true)
inline __mmask16 intersect_aabb_pkt16_signed_avx512(
    float bx_near_rel, float bx_far_rel,
    float by_near_rel, float by_far_rel,
    float bz_near_rel, float bz_far_rel,
    __m512 ix, __m512 iy, __m512 iz,
    __m512 best_t,
    __m512 tnear,
    __mmask16 active_mask,
    __m512& out_tmin) {
    const __m512 tx_n = _mm512_mul_ps(_mm512_set1_ps(bx_near_rel), ix);
    const __m512 tx_f = _mm512_mul_ps(_mm512_set1_ps(bx_far_rel),  ix);
    const __m512 ty_n = _mm512_mul_ps(_mm512_set1_ps(by_near_rel), iy);
    const __m512 ty_f = _mm512_mul_ps(_mm512_set1_ps(by_far_rel),  iy);
    const __m512 tz_n = _mm512_mul_ps(_mm512_set1_ps(bz_near_rel), iz);
    const __m512 tz_f = _mm512_mul_ps(_mm512_set1_ps(bz_far_rel),  iz);
    const __m512 tmin = _mm512_max_ps(_mm512_max_ps(tx_n, ty_n), tz_n);
    const __m512 tmax = _mm512_min_ps(_mm512_min_ps(tx_f, ty_f), tz_f);
    out_tmin = tmin;
    const __m512 min_bound = _mm512_max_ps(tmin, tnear);
    const __mmask16 m1 = _mm512_mask_cmp_ps_mask(active_mask, tmax, min_bound, _CMP_GE_OQ);
    return _mm512_mask_cmp_ps_mask(m1, tmin, best_t, _CMP_LT_OQ);
}

// General fallback 512-bit slab test (mixed direction signs or non-shared origins)
inline __mmask16 intersect_aabb_pkt16_avx512(
    float bmin_x, float bmax_x,
    float bmin_y, float bmax_y,
    float bmin_z, float bmax_z,
    __m512 ox, __m512 oy, __m512 oz,
    __m512 ix, __m512 iy, __m512 iz,
    __m512 best_t,
    __m512 tnear,
    __mmask16 active_mask,
    __m512& out_tmin) {
    const __m512 tx1 = _mm512_mul_ps(_mm512_sub_ps(_mm512_set1_ps(bmin_x), ox), ix);
    const __m512 tx2 = _mm512_mul_ps(_mm512_sub_ps(_mm512_set1_ps(bmax_x), ox), ix);
    __m512 tmin = _mm512_min_ps(tx1, tx2);
    __m512 tmax = _mm512_max_ps(tx1, tx2);
    const __m512 ty1 = _mm512_mul_ps(_mm512_sub_ps(_mm512_set1_ps(bmin_y), oy), iy);
    const __m512 ty2 = _mm512_mul_ps(_mm512_sub_ps(_mm512_set1_ps(bmax_y), oy), iy);
    tmin = _mm512_max_ps(tmin, _mm512_min_ps(ty1, ty2));
    tmax = _mm512_min_ps(tmax, _mm512_max_ps(ty1, ty2));
    const __m512 tz1 = _mm512_mul_ps(_mm512_sub_ps(_mm512_set1_ps(bmin_z), oz), iz);
    const __m512 tz2 = _mm512_mul_ps(_mm512_sub_ps(_mm512_set1_ps(bmax_z), oz), iz);
    tmin = _mm512_max_ps(tmin, _mm512_min_ps(tz1, tz2));
    tmax = _mm512_min_ps(tmax, _mm512_max_ps(tz1, tz2));
    out_tmin = tmin;
    const __m512 min_bound = _mm512_max_ps(tmin, tnear);
    const __mmask16 m1 = _mm512_mask_cmp_ps_mask(active_mask, tmax, min_bound, _CMP_GE_OQ);
    return _mm512_mask_cmp_ps_mask(m1, tmin, best_t, _CMP_LT_OQ);
}

// 8-wide EVEX deferred-division TriBlock8 test using hoisted register constants + conservative pre-div cull
ZAPT_FORCE_INLINE bool intersect_triblock8_evex_hoisted(
    const TriBlock8& blk,
    __m256 ox, __m256 oy, __m256 oz,
    __m256 dx, __m256 dy, __m256 dz,
    __m256 abs_mask, __m256 sign_mask,
    __m256 v_eps, __m256 v_zero, __m256 v_one, __m256 v_tmin_tri,
    __m256 v_best_t, __m256 v_best_pad,
    CompactHit& out_hit) {
    const __m256 v0x = _mm256_load_ps(blk.v0x);
    const __m256 v0y = _mm256_load_ps(blk.v0y);
    const __m256 v0z = _mm256_load_ps(blk.v0z);
    const __m256 e1x = _mm256_load_ps(blk.e1x);
    const __m256 e1y = _mm256_load_ps(blk.e1y);
    const __m256 e1z = _mm256_load_ps(blk.e1z);
    const __m256 e2x = _mm256_load_ps(blk.e2x);
    const __m256 e2y = _mm256_load_ps(blk.e2y);
    const __m256 e2z = _mm256_load_ps(blk.e2z);

    const __m256 px = _mm256_sub_ps(_mm256_mul_ps(dy, e2z), _mm256_mul_ps(dz, e2y));
    const __m256 py = _mm256_sub_ps(_mm256_mul_ps(dz, e2x), _mm256_mul_ps(dx, e2z));
    const __m256 pz = _mm256_sub_ps(_mm256_mul_ps(dx, e2y), _mm256_mul_ps(dy, e2x));
    const __m256 det = _mm256_add_ps(_mm256_add_ps(_mm256_mul_ps(e1x, px), _mm256_mul_ps(e1y, py)), _mm256_mul_ps(e1z, pz));
    const __m256 ad = _mm256_and_ps(det, abs_mask);
    const __mmask8 det_ok = _mm256_cmp_ps_mask(ad, v_eps, _CMP_GE_OQ);
    const __m256 sdet = _mm256_and_ps(det, sign_mask);

    const __m256 tx = _mm256_sub_ps(ox, v0x);
    const __m256 ty = _mm256_sub_ps(oy, v0y);
    const __m256 tz = _mm256_sub_ps(oz, v0z);
    const __m256 u_num = _mm256_add_ps(_mm256_add_ps(_mm256_mul_ps(tx, px), _mm256_mul_ps(ty, py)), _mm256_mul_ps(tz, pz));
    const __m256 su = _mm256_xor_ps(u_num, sdet);
    __mmask8 valid = _mm256_mask_cmp_ps_mask(det_ok, su, v_zero, _CMP_GE_OQ);
    valid = _mm256_mask_cmp_ps_mask(valid, su, ad, _CMP_LE_OQ);
    if (valid == 0u) {
        return false;
    }

    const __m256 qx = _mm256_sub_ps(_mm256_mul_ps(ty, e1z), _mm256_mul_ps(tz, e1y));
    const __m256 qy = _mm256_sub_ps(_mm256_mul_ps(tz, e1x), _mm256_mul_ps(tx, e1z));
    const __m256 qz = _mm256_sub_ps(_mm256_mul_ps(tx, e1y), _mm256_mul_ps(ty, e1x));
    const __m256 v_num = _mm256_add_ps(_mm256_add_ps(_mm256_mul_ps(dx, qx), _mm256_mul_ps(dy, qy)), _mm256_mul_ps(dz, qz));
    const __m256 sv = _mm256_xor_ps(v_num, sdet);
    valid = _mm256_mask_cmp_ps_mask(valid, sv, v_zero, _CMP_GE_OQ);
    valid = _mm256_mask_cmp_ps_mask(valid, _mm256_add_ps(su, sv), ad, _CMP_LE_OQ);
    if (valid == 0u) {
        return false;
    }

    const __m256 t_num = _mm256_add_ps(_mm256_add_ps(_mm256_mul_ps(e2x, qx), _mm256_mul_ps(e2y, qy)), _mm256_mul_ps(e2z, qz));
    const __m256 st = _mm256_xor_ps(t_num, sdet);
    valid = _mm256_mask_cmp_ps_mask(valid, st, v_zero, _CMP_GE_OQ);
    // Conservative pre-division best_t cull (hoisted v_best_pad skips per-leaf mul+broadcast)
    valid = _mm256_mask_cmp_ps_mask(valid, st, _mm256_mul_ps(ad, v_best_pad), _CMP_LE_OQ);
    if (valid == 0u) {
        return false;
    }

    const __m256 safe_det = _mm256_mask_blend_ps(valid, v_one, det);
    const __m256 inv_det = _mm256_div_ps(v_one, safe_det);
    const __m256 t = _mm256_mul_ps(t_num, inv_det);
    valid = _mm256_mask_cmp_ps_mask(valid, t, v_tmin_tri, _CMP_GE_OQ);
    valid = _mm256_mask_cmp_ps_mask(valid, t, v_best_t, _CMP_LE_OQ);
    uint32_t mask = static_cast<uint32_t>(valid);
    if (mask == 0u) {
        return false;
    }

    const __m256 u = _mm256_mul_ps(u_num, inv_det);
    const __m256 v = _mm256_mul_ps(v_num, inv_det);
    alignas(32) float arr_t[8], arr_u[8], arr_v[8];
    _mm256_store_ps(arr_t, t);
    _mm256_store_ps(arr_u, u);
    _mm256_store_ps(arr_v, v);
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

// 512-bit ZMM Dual-Ray leaf test for 2 divergent primary silhouette rays against 1 TriBlock8 in 1 pass
inline uint32_t intersect_triblock8_dual_zmm(
    const TriBlock8& blk,
    const PacketRay16& pkt,
    uint32_t l0, uint32_t l1,
    CompactHit& h0, CompactHit& h1) {
    const __m512 ox = pack_dual_f32(pkt.ox[l0], pkt.ox[l1]);
    const __m512 oy = pack_dual_f32(pkt.oy[l0], pkt.oy[l1]);
    const __m512 oz = pack_dual_f32(pkt.oz[l0], pkt.oz[l1]);
    const __m512 dx = pack_dual_f32(pkt.dx[l0], pkt.dx[l1]);
    const __m512 dy = pack_dual_f32(pkt.dy[l0], pkt.dy[l1]);
    const __m512 dz = pack_dual_f32(pkt.dz[l0], pkt.dz[l1]);
    const __m512 v_best = pack_dual_f32(h0.t, h1.t);

    const __m512i abs_mask_i = _mm512_set1_epi32(0x7FFFFFFF);
    const __m512i sign_mask_i = _mm512_set1_epi32(static_cast<int>(0x80000000u));
    const __m512 v_eps = _mm512_set1_ps(1e-8f);
    const __m512 v_zero = _mm512_setzero_ps();
    const __m512 v_one = _mm512_set1_ps(1.0f);
    const __m512 v_tmin_tri = _mm512_set1_ps(0.0002f);

    const __m512 v0x = broadcast_f32x8_to_zmm(blk.v0x);
    const __m512 v0y = broadcast_f32x8_to_zmm(blk.v0y);
    const __m512 v0z = broadcast_f32x8_to_zmm(blk.v0z);
    const __m512 e1x = broadcast_f32x8_to_zmm(blk.e1x);
    const __m512 e1y = broadcast_f32x8_to_zmm(blk.e1y);
    const __m512 e1z = broadcast_f32x8_to_zmm(blk.e1z);
    const __m512 e2x = broadcast_f32x8_to_zmm(blk.e2x);
    const __m512 e2y = broadcast_f32x8_to_zmm(blk.e2y);
    const __m512 e2z = broadcast_f32x8_to_zmm(blk.e2z);

    const __m512 px = _mm512_sub_ps(_mm512_mul_ps(dy, e2z), _mm512_mul_ps(dz, e2y));
    const __m512 py = _mm512_sub_ps(_mm512_mul_ps(dz, e2x), _mm512_mul_ps(dx, e2z));
    const __m512 pz = _mm512_sub_ps(_mm512_mul_ps(dx, e2y), _mm512_mul_ps(dy, e2x));
    const __m512 det = _mm512_add_ps(_mm512_add_ps(_mm512_mul_ps(e1x, px), _mm512_mul_ps(e1y, py)), _mm512_mul_ps(e1z, pz));
    const __m512i det_i = _mm512_castps_si512(det);
    const __m512 ad = _mm512_castsi512_ps(_mm512_and_epi32(det_i, abs_mask_i));
    const __mmask16 det_ok = _mm512_cmp_ps_mask(ad, v_eps, _CMP_GE_OQ);
    if (det_ok == 0u) return 0u;

    const __m512i sdet_i = _mm512_and_epi32(det_i, sign_mask_i);
    const __m512 tx = _mm512_sub_ps(ox, v0x);
    const __m512 ty = _mm512_sub_ps(oy, v0y);
    const __m512 tz = _mm512_sub_ps(oz, v0z);
    const __m512 u_num = _mm512_add_ps(_mm512_add_ps(_mm512_mul_ps(tx, px), _mm512_mul_ps(ty, py)), _mm512_mul_ps(tz, pz));
    const __m512 su = _mm512_castsi512_ps(_mm512_xor_epi32(_mm512_castps_si512(u_num), sdet_i));
    __mmask16 valid = _mm512_mask_cmp_ps_mask(det_ok, su, v_zero, _CMP_GE_OQ);
    valid = _mm512_mask_cmp_ps_mask(valid, su, ad, _CMP_LE_OQ);
    if (valid == 0u) return 0u;

    const __m512 qx = _mm512_sub_ps(_mm512_mul_ps(ty, e1z), _mm512_mul_ps(tz, e1y));
    const __m512 qy = _mm512_sub_ps(_mm512_mul_ps(tz, e1x), _mm512_mul_ps(tx, e1z));
    const __m512 qz = _mm512_sub_ps(_mm512_mul_ps(tx, e1y), _mm512_mul_ps(ty, e1x));
    const __m512 v_num = _mm512_add_ps(_mm512_add_ps(_mm512_mul_ps(dx, qx), _mm512_mul_ps(dy, qy)), _mm512_mul_ps(dz, qz));
    const __m512 sv = _mm512_castsi512_ps(_mm512_xor_epi32(_mm512_castps_si512(v_num), sdet_i));
    valid = _mm512_mask_cmp_ps_mask(valid, sv, v_zero, _CMP_GE_OQ);
    valid = _mm512_mask_cmp_ps_mask(valid, _mm512_add_ps(su, sv), ad, _CMP_LE_OQ);
    if (valid == 0u) return 0u;

    const __m512 t_num = _mm512_add_ps(_mm512_add_ps(_mm512_mul_ps(e2x, qx), _mm512_mul_ps(e2y, qy)), _mm512_mul_ps(e2z, qz));
    const __m512 st = _mm512_castsi512_ps(_mm512_xor_epi32(_mm512_castps_si512(t_num), sdet_i));
    valid = _mm512_mask_cmp_ps_mask(valid, st, v_zero, _CMP_GE_OQ);
    if (valid == 0u) return 0u;

    const __m512 safe_det = _mm512_mask_blend_ps(valid, v_one, det);
    const __m512 inv_det = _mm512_div_ps(v_one, safe_det);
    const __m512 t = _mm512_mul_ps(t_num, inv_det);
    valid = _mm512_mask_cmp_ps_mask(valid, t, v_tmin_tri, _CMP_GE_OQ);
    valid = _mm512_mask_cmp_ps_mask(valid, t, v_best, _CMP_LE_OQ);
    const uint32_t hit_both = static_cast<uint32_t>(valid);
    if (hit_both == 0u) return 0u;

    const __m512 u = _mm512_mul_ps(u_num, inv_det);
    const __m512 v = _mm512_mul_ps(v_num, inv_det);
    alignas(64) float arr_t[16], arr_u[16], arr_v[16];
    _mm512_store_ps(arr_t, t);
    _mm512_store_ps(arr_u, u);
    _mm512_store_ps(arr_v, v);

    uint32_t updated_mask = 0u;
    uint32_t m0 = hit_both & 0xFFu;
    while (m0 != 0u) {
        const uint32_t lane = zapt_ctz32(m0);
        m0 &= m0 - 1u;
        const uint32_t tid = blk.tri_id[lane];
        if (tid != 0xFFFFFFFFu &&
            (arr_t[lane] < h0.t || (arr_t[lane] == h0.t && tid < h0.tri_id))) {
            h0.t = arr_t[lane]; h0.u = arr_u[lane]; h0.v = arr_v[lane]; h0.tri_id = tid;
            updated_mask |= 1u;
        }
    }
    uint32_t m1 = (hit_both >> 8u) & 0xFFu;
    while (m1 != 0u) {
        const uint32_t lane = zapt_ctz32(m1);
        m1 &= m1 - 1u;
        const uint32_t tid = blk.tri_id[lane];
        const uint32_t idx = lane + 8u;
        if (tid != 0xFFFFFFFFu &&
            (arr_t[idx] < h1.t || (arr_t[idx] == h1.t && tid < h1.tri_id))) {
            h1.t = arr_t[idx]; h1.u = arr_u[idx]; h1.v = arr_v[idx]; h1.tri_id = tid;
            updated_mask |= 2u;
        }
    }
    return updated_mask;
}

struct PktStackItem16 {
    uint32_t ref;
    __mmask16 active_mask;
    float sort_tmin;
    float min_tmin;
};

struct WideStackItem8Avx512 {
    uint32_t ref;
    float tmin;
};

} // namespace

const char* kernel_isa_tag_avx512() {
    return "AVX-512 [Per-Bucket 512-bit ZMM RayGen + Coherent Octant ZMM + 2-Way Continuous-Refill 32-YMM EVEX + 16-Wide ZMM BSDF]";
}

void intersect_packet_avx512(const AccelView& accel, const PacketRay16& pkt, CompactHit* out_hits) {
    const uint32_t count = (pkt.count <= 16u) ? pkt.count : 16u;
    for (uint32_t i = 0; i < count; ++i) {
        out_hits[i].t = 1e30f;
        out_hits[i].u = 0.0f;
        out_hits[i].v = 0.0f;
        out_hits[i].tri_id = 0xFFFFFFFFu;
    }
    if (count == 0u || accel.qbvh8 == nullptr || accel.qbvh8_count == 0u) {
        return;
    }

    const __mmask16 valid_lanes =
        (count == 16u) ? static_cast<__mmask16>(0xFFFFu) : static_cast<__mmask16>((1u << count) - 1u);

    float ix_lo = pkt.ix[0], ix_hi = pkt.ix[0];
    float iy_lo = pkt.iy[0], iy_hi = pkt.iy[0];
    float iz_lo = pkt.iz[0], iz_hi = pkt.iz[0];
    const float co_x = pkt.ox[0], co_y = pkt.oy[0], co_z = pkt.oz[0];
    bool shared_origin = true;
    for (uint32_t k = 1u; k < count; ++k) {
        if (pkt.ox[k] != co_x || pkt.oy[k] != co_y || pkt.oz[k] != co_z) shared_origin = false;
        if (pkt.ix[k] < ix_lo) ix_lo = pkt.ix[k];
        if (pkt.ix[k] > ix_hi) ix_hi = pkt.ix[k];
        if (pkt.iy[k] < iy_lo) iy_lo = pkt.iy[k];
        if (pkt.iy[k] > iy_hi) iy_hi = pkt.iy[k];
        if (pkt.iz[k] < iz_lo) iz_lo = pkt.iz[k];
        if (pkt.iz[k] > iz_hi) iz_hi = pkt.iz[k];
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

    __m512 ox, oy, oz, dx, dy, dz, ix, iy, iz;
    if (count == 16u) {
        ox = _mm512_load_ps(pkt.ox);
        oy = _mm512_load_ps(pkt.oy);
        oz = _mm512_load_ps(pkt.oz);
        dx = _mm512_load_ps(pkt.dx);
        dy = _mm512_load_ps(pkt.dy);
        dz = _mm512_load_ps(pkt.dz);
        ix = _mm512_load_ps(pkt.ix);
        iy = _mm512_load_ps(pkt.iy);
        iz = _mm512_load_ps(pkt.iz);
    } else {
        alignas(64) float a_ox[16], a_oy[16], a_oz[16];
        alignas(64) float a_dx[16], a_dy[16], a_dz[16];
        alignas(64) float a_ix[16], a_iy[16], a_iz[16];
        for (uint32_t k = 0; k < 16u; ++k) {
            const uint32_t src = (k < count) ? k : 0u;
            a_ox[k] = pkt.ox[src]; a_oy[k] = pkt.oy[src]; a_oz[k] = pkt.oz[src];
            a_dx[k] = pkt.dx[src]; a_dy[k] = pkt.dy[src]; a_dz[k] = pkt.dz[src];
            a_ix[k] = pkt.ix[src]; a_iy[k] = pkt.iy[src]; a_iz[k] = pkt.iz[src];
        }
        ox = _mm512_load_ps(a_ox);
        oy = _mm512_load_ps(a_oy);
        oz = _mm512_load_ps(a_oz);
        dx = _mm512_load_ps(a_dx);
        dy = _mm512_load_ps(a_dy);
        dz = _mm512_load_ps(a_dz);
        ix = _mm512_load_ps(a_ix);
        iy = _mm512_load_ps(a_iy);
        iz = _mm512_load_ps(a_iz);
    }

    const __m512i abs_mask_i = _mm512_set1_epi32(0x7FFFFFFF);
    const __m512i sign_mask_i = _mm512_set1_epi32(static_cast<int>(0x80000000u));
    const __m512 v_eps = _mm512_set1_ps(1e-8f);
    const __m512 v_zero = _mm512_setzero_ps();
    const __m512 v_one = _mm512_set1_ps(1.0f);
    const __m512 v_tnear512 = _mm512_set1_ps(0.0001f);
    const __m512 v_tmin_tri = _mm512_set1_ps(0.0002f);
    const __m256 v_tnear256 = _mm256_set1_ps(0.0001f);
    const __m256 abs_mask256 = _mm256_castsi256_ps(_mm256_set1_epi32(0x7FFFFFFF));
    const __m256 sign_mask256 = _mm256_castsi256_ps(_mm256_set1_epi32(static_cast<int>(0x80000000u)));
    const __m256 v_eps256 = _mm256_set1_ps(1e-8f);
    const __m256 v_zero256 = _mm256_setzero_ps();
    const __m256 v_one256 = _mm256_set1_ps(1.0f);
    const __m256 v_tmin_tri256 = _mm256_set1_ps(0.0002f);

    __m512 best_t = _mm512_set1_ps(1e30f);
    __m512 best_u = _mm512_setzero_ps();
    __m512 best_v = _mm512_setzero_ps();
    __m512i best_tri = _mm512_set1_epi32(-1);
    float max_best_t = 1e30f;

    PktStackItem16 stack[256];
    uint32_t sp = 0u;
    PktStackItem16 cur{0u, valid_lanes, -1e30f, -1e30f};

    while (true) {
        if (cur.min_tmin < max_best_t) {
            if ((cur.ref & kWideLeafBit) != 0u) {
                const TriBlock8& blk = accel.tri_blocks8[cur.ref & ~kWideLeafBit];
                const uint32_t am = static_cast<uint32_t>(cur.active_mask);
                const uint32_t am_rem1 = am & (am - 1u);

                if (am_rem1 == 0u) {
                    // 1-lane silhouette fast path: 1 EVEX pass (8 tris) + register masked blend on hit
                    const uint32_t lane = zapt_ctz32(am);
                    alignas(64) float bt[16];
                    alignas(64) uint32_t btri[16];
                    _mm512_store_ps(bt, best_t);
                    _mm512_store_si512(btri, best_tri);
                    CompactHit ch{bt[lane], 0.0f, 0.0f, btri[lane]};
                    if (intersect_triblock8_evex_hoisted(
                            blk,
                            _mm256_set1_ps(pkt.ox[lane]), _mm256_set1_ps(pkt.oy[lane]), _mm256_set1_ps(pkt.oz[lane]),
                            _mm256_set1_ps(pkt.dx[lane]), _mm256_set1_ps(pkt.dy[lane]), _mm256_set1_ps(pkt.dz[lane]),
                            abs_mask256, sign_mask256, v_eps256, v_zero256, v_one256, v_tmin_tri256,
                            _mm256_set1_ps(ch.t), _mm256_set1_ps(ch.t * 1.0001f), ch)) {
                        best_t   = _mm512_mask_blend_ps(cur.active_mask, best_t, _mm512_set1_ps(ch.t));
                        best_u   = _mm512_mask_blend_ps(cur.active_mask, best_u, _mm512_set1_ps(ch.u));
                        best_v   = _mm512_mask_blend_ps(cur.active_mask, best_v, _mm512_set1_ps(ch.v));
                        best_tri = _mm512_mask_blend_epi32(cur.active_mask, best_tri, _mm512_set1_epi32(static_cast<int>(ch.tri_id)));
                        max_best_t = _mm512_mask_reduce_max_ps(valid_lanes, best_t);
                    }
                } else if ((am_rem1 & (am_rem1 - 1u)) == 0u) {
                    // 2-lane silhouette fast path: 1 single 512-bit ZMM dual-ray pass (2 rays x 8 tris)
                    const uint32_t l0 = zapt_ctz32(am);
                    const uint32_t l1 = zapt_ctz32(am_rem1);
                    alignas(64) float bt[16];
                    alignas(64) uint32_t btri[16];
                    _mm512_store_ps(bt, best_t);
                    _mm512_store_si512(btri, best_tri);
                    CompactHit h0{bt[l0], 0.0f, 0.0f, btri[l0]};
                    CompactHit h1{bt[l1], 0.0f, 0.0f, btri[l1]};
                    const uint32_t upd = intersect_triblock8_dual_zmm(blk, pkt, l0, l1, h0, h1);
                    if (upd != 0u) {
                        if ((upd & 1u) != 0u) {
                            const __mmask16 k0 = static_cast<__mmask16>(1u << l0);
                            best_t   = _mm512_mask_blend_ps(k0, best_t, _mm512_set1_ps(h0.t));
                            best_u   = _mm512_mask_blend_ps(k0, best_u, _mm512_set1_ps(h0.u));
                            best_v   = _mm512_mask_blend_ps(k0, best_v, _mm512_set1_ps(h0.v));
                            best_tri = _mm512_mask_blend_epi32(k0, best_tri, _mm512_set1_epi32(static_cast<int>(h0.tri_id)));
                        }
                        if ((upd & 2u) != 0u) {
                            const __mmask16 k1 = static_cast<__mmask16>(1u << l1);
                            best_t   = _mm512_mask_blend_ps(k1, best_t, _mm512_set1_ps(h1.t));
                            best_u   = _mm512_mask_blend_ps(k1, best_u, _mm512_set1_ps(h1.u));
                            best_v   = _mm512_mask_blend_ps(k1, best_v, _mm512_set1_ps(h1.v));
                            best_tri = _mm512_mask_blend_epi32(k1, best_tri, _mm512_set1_epi32(static_cast<int>(h1.tri_id)));
                        }
                        max_best_t = _mm512_mask_reduce_max_ps(valid_lanes, best_t);
                    }
                } else {
                    for (uint32_t k = 0u; k < 8u; ++k) {
                        const uint32_t tid = blk.tri_id[k];
                        if (tid == 0xFFFFFFFFu) {
                            break;
                        }
                        const __m512 e1x = _mm512_set1_ps(blk.e1x[k]);
                        const __m512 e1y = _mm512_set1_ps(blk.e1y[k]);
                        const __m512 e1z = _mm512_set1_ps(blk.e1z[k]);
                        const __m512 e2x = _mm512_set1_ps(blk.e2x[k]);
                        const __m512 e2y = _mm512_set1_ps(blk.e2y[k]);
                        const __m512 e2z = _mm512_set1_ps(blk.e2z[k]);

                        const __m512 px = _mm512_sub_ps(_mm512_mul_ps(dy, e2z), _mm512_mul_ps(dz, e2y));
                        const __m512 py = _mm512_sub_ps(_mm512_mul_ps(dz, e2x), _mm512_mul_ps(dx, e2z));
                        const __m512 pz = _mm512_sub_ps(_mm512_mul_ps(dx, e2y), _mm512_mul_ps(dy, e2x));
                        const __m512 det = _mm512_add_ps(_mm512_add_ps(_mm512_mul_ps(e1x, px), _mm512_mul_ps(e1y, py)), _mm512_mul_ps(e1z, pz));
                        const __m512i det_i = _mm512_castps_si512(det);
                        const __m512 ad = _mm512_castsi512_ps(_mm512_and_epi32(det_i, abs_mask_i));
                        const __mmask16 det_ok = _mm512_mask_cmp_ps_mask(cur.active_mask, ad, v_eps, _CMP_GE_OQ);
                        if (det_ok == 0u) {
                            continue;
                        }
                        const __m512i sdet_i = _mm512_and_epi32(det_i, sign_mask_i);
                        const __m512 tx = shared_origin ? _mm512_set1_ps(co_x - blk.v0x[k]) : _mm512_sub_ps(ox, _mm512_set1_ps(blk.v0x[k]));
                        const __m512 ty = shared_origin ? _mm512_set1_ps(co_y - blk.v0y[k]) : _mm512_sub_ps(oy, _mm512_set1_ps(blk.v0y[k]));
                        const __m512 tz = shared_origin ? _mm512_set1_ps(co_z - blk.v0z[k]) : _mm512_sub_ps(oz, _mm512_set1_ps(blk.v0z[k]));
                        const __m512 u_num = _mm512_add_ps(_mm512_add_ps(_mm512_mul_ps(tx, px), _mm512_mul_ps(ty, py)), _mm512_mul_ps(tz, pz));
                        const __m512 su = _mm512_castsi512_ps(_mm512_xor_epi32(_mm512_castps_si512(u_num), sdet_i));
                        __mmask16 valid = _mm512_mask_cmp_ps_mask(det_ok, su, v_zero, _CMP_GE_OQ);
                        valid = _mm512_mask_cmp_ps_mask(valid, su, ad, _CMP_LE_OQ);
                        if (valid == 0u) {
                            continue;
                        }
                        const __m512 qx = _mm512_sub_ps(_mm512_mul_ps(ty, e1z), _mm512_mul_ps(tz, e1y));
                        const __m512 qy = _mm512_sub_ps(_mm512_mul_ps(tz, e1x), _mm512_mul_ps(tx, e1z));
                        const __m512 qz = _mm512_sub_ps(_mm512_mul_ps(tx, e1y), _mm512_mul_ps(ty, e1x));
                        const __m512 v_num = _mm512_add_ps(_mm512_add_ps(_mm512_mul_ps(dx, qx), _mm512_mul_ps(dy, qy)), _mm512_mul_ps(dz, qz));
                        const __m512 sv = _mm512_castsi512_ps(_mm512_xor_epi32(_mm512_castps_si512(v_num), sdet_i));
                        valid = _mm512_mask_cmp_ps_mask(valid, sv, v_zero, _CMP_GE_OQ);
                        valid = _mm512_mask_cmp_ps_mask(valid, _mm512_add_ps(su, sv), ad, _CMP_LE_OQ);
                        if (valid == 0u) {
                            continue;
                        }
                        const __m512 t_num = _mm512_add_ps(_mm512_add_ps(_mm512_mul_ps(e2x, qx), _mm512_mul_ps(e2y, qy)), _mm512_mul_ps(e2z, qz));
                        const __m512 st = _mm512_castsi512_ps(_mm512_xor_epi32(_mm512_castps_si512(t_num), sdet_i));
                        valid = _mm512_mask_cmp_ps_mask(valid, st, v_zero, _CMP_GE_OQ);
                        if (valid == 0u) {
                            continue;
                        }
                        const __m512 safe_det = _mm512_mask_blend_ps(valid, v_one, det);
                        const __m512 inv_det = _mm512_div_ps(v_one, safe_det);
                        const __m512 t = _mm512_mul_ps(t_num, inv_det);
                        const __mmask16 t_ge = _mm512_mask_cmp_ps_mask(valid, t, v_tmin_tri, _CMP_GE_OQ);
                        if (t_ge == 0u) {
                            continue;
                        }
                        const __m512i v_tid = _mm512_set1_epi32(static_cast<int>(tid));
                        const __mmask16 lt_t = _mm512_mask_cmp_ps_mask(t_ge, t, best_t, _CMP_LT_OQ);
                        const __mmask16 eq_t = _mm512_mask_cmp_ps_mask(t_ge, t, best_t, _CMP_EQ_OQ);
                        const __mmask16 tie_win = (eq_t != 0u)
                            ? _mm512_mask_cmp_epu32_mask(eq_t, v_tid, best_tri, _MM_CMPINT_LT)
                            : static_cast<__mmask16>(0u);
                        const __mmask16 better = static_cast<__mmask16>(lt_t | tie_win);
                        if (better != 0u) {
                            const __m512 u = _mm512_mul_ps(u_num, inv_det);
                            const __m512 v = _mm512_mul_ps(v_num, inv_det);
                            best_t = _mm512_mask_blend_ps(better, best_t, t);
                            best_u = _mm512_mask_blend_ps(better, best_u, u);
                            best_v = _mm512_mask_blend_ps(better, best_v, v);
                            best_tri = _mm512_mask_blend_epi32(better, best_tri, v_tid);
                            max_best_t = _mm512_mask_reduce_max_ps(valid_lanes, best_t);
                        }
                    }
                }
            } else {
                const QBvh8Node& node = accel.qbvh8[cur.ref];
                const float sx = exp2_i8_avx512(node.ex);
                const float sy = exp2_i8_avx512(node.ey);
                const float sz = exp2_i8_avx512(node.ez);
                uint32_t c_mask = node.valid_mask;
                alignas(32) float f_tmins[8] = {-1e30f,-1e30f,-1e30f,-1e30f,-1e30f,-1e30f,-1e30f,-1e30f};

                if (use_frustum) {
                    const __m256 qxn = load_u16x8_to_f32_evex(node.qx[fx_neg]);
                    const __m256 qxp = load_u16x8_to_f32_evex(node.qx[fx_pos]);
                    const float rdx = node.ox - co_x;
                    __m256 tmin = _mm256_min_ps(
                        _mm256_add_ps(_mm256_set1_ps(rdx * ix_lo), _mm256_mul_ps(_mm256_set1_ps(sx * ix_lo), qxn)),
                        _mm256_add_ps(_mm256_set1_ps(rdx * ix_hi), _mm256_mul_ps(_mm256_set1_ps(sx * ix_hi), qxn)));
                    __m256 tmax = _mm256_max_ps(
                        _mm256_add_ps(_mm256_set1_ps(rdx * ix_lo), _mm256_mul_ps(_mm256_set1_ps(sx * ix_lo), qxp)),
                        _mm256_add_ps(_mm256_set1_ps(rdx * ix_hi), _mm256_mul_ps(_mm256_set1_ps(sx * ix_hi), qxp)));

                    const __m256 qyn = load_u16x8_to_f32_evex(node.qy[fy_neg]);
                    const __m256 qyp = load_u16x8_to_f32_evex(node.qy[fy_pos]);
                    const float rdy = node.oy - co_y;
                    tmin = _mm256_max_ps(tmin, _mm256_min_ps(
                        _mm256_add_ps(_mm256_set1_ps(rdy * iy_lo), _mm256_mul_ps(_mm256_set1_ps(sy * iy_lo), qyn)),
                        _mm256_add_ps(_mm256_set1_ps(rdy * iy_hi), _mm256_mul_ps(_mm256_set1_ps(sy * iy_hi), qyn))));
                    tmax = _mm256_min_ps(tmax, _mm256_max_ps(
                        _mm256_add_ps(_mm256_set1_ps(rdy * iy_lo), _mm256_mul_ps(_mm256_set1_ps(sy * iy_lo), qyp)),
                        _mm256_add_ps(_mm256_set1_ps(rdy * iy_hi), _mm256_mul_ps(_mm256_set1_ps(sy * iy_hi), qyp))));

                    const __m256 qzn = load_u16x8_to_f32_evex(node.qz[fz_neg]);
                    const __m256 qzp = load_u16x8_to_f32_evex(node.qz[fz_pos]);
                    const float rdz = node.oz - co_z;
                    tmin = _mm256_max_ps(tmin, _mm256_min_ps(
                        _mm256_add_ps(_mm256_set1_ps(rdz * iz_lo), _mm256_mul_ps(_mm256_set1_ps(sz * iz_lo), qzn)),
                        _mm256_add_ps(_mm256_set1_ps(rdz * iz_hi), _mm256_mul_ps(_mm256_set1_ps(sz * iz_hi), qzn))));
                    tmax = _mm256_min_ps(tmax, _mm256_max_ps(
                        _mm256_add_ps(_mm256_set1_ps(rdz * iz_lo), _mm256_mul_ps(_mm256_set1_ps(sz * iz_lo), qzp)),
                        _mm256_add_ps(_mm256_set1_ps(rdz * iz_hi), _mm256_mul_ps(_mm256_set1_ps(sz * iz_hi), qzp))));

                    const __m256 tmin_c = _mm256_max_ps(tmin, v_tnear256);
                    const __mmask8 m1 = _mm256_mask_cmp_ps_mask(static_cast<__mmask8>(c_mask), tmax, tmin_c, _CMP_GE_OQ);
                    c_mask = static_cast<uint32_t>(_mm256_mask_cmp_ps_mask(m1, tmin_c, _mm256_set1_ps(max_best_t), _CMP_LT_OQ));
                    if (c_mask != 0u) {
                        _mm256_store_ps(f_tmins, tmin_c);
                    }
                }

                if (c_mask != 0u) {
                    PktStackItem16 hits[8]{};
                    uint32_t n_hits = 0u;
                    while (c_mask != 0u) {
                        const uint32_t c = zapt_ctz32(c_mask);
                        c_mask &= c_mask - 1u;
                        __m512 tmin_v{};
                        __mmask16 m = 0u;
                        if (use_frustum) {
                            const float bx_n = (node.ox + sx * static_cast<float>(node.qx[fx_neg][c])) - co_x;
                            const float bx_f = (node.ox + sx * static_cast<float>(node.qx[fx_pos][c])) - co_x;
                            const float by_n = (node.oy + sy * static_cast<float>(node.qy[fy_neg][c])) - co_y;
                            const float by_f = (node.oy + sy * static_cast<float>(node.qy[fy_pos][c])) - co_y;
                            const float bz_n = (node.oz + sz * static_cast<float>(node.qz[fz_neg][c])) - co_z;
                            const float bz_f = (node.oz + sz * static_cast<float>(node.qz[fz_pos][c])) - co_z;
                            m = intersect_aabb_pkt16_signed_avx512(
                                bx_n, bx_f, by_n, by_f, bz_n, bz_f,
                                ix, iy, iz, best_t, v_tnear512, cur.active_mask, tmin_v);
                        } else {
                            const float bmin_x = node.ox + sx * static_cast<float>(node.qx[0][c]);
                            const float bmax_x = node.ox + sx * static_cast<float>(node.qx[1][c]);
                            const float bmin_y = node.oy + sy * static_cast<float>(node.qy[0][c]);
                            const float bmax_y = node.oy + sy * static_cast<float>(node.qy[1][c]);
                            const float bmin_z = node.oz + sz * static_cast<float>(node.qz[0][c]);
                            const float bmax_z = node.oz + sz * static_cast<float>(node.qz[1][c]);
                            m = intersect_aabb_pkt16_avx512(
                                bmin_x, bmax_x, bmin_y, bmax_y, bmin_z, bmax_z,
                                ox, oy, oz, ix, iy, iz, best_t, v_tnear512, cur.active_mask, tmin_v);
                        }
                        if (m != 0u) {
                            alignas(64) float t_arr[16];
                            _mm512_store_ps(t_arr, tmin_v);
                            const uint32_t first_lane = zapt_ctz32(static_cast<uint32_t>(m));
                            const PktStackItem16 cand{decode_child8(node, c), m, t_arr[first_lane], f_tmins[c]};
                            uint32_t pos = n_hits++;
                            while (pos > 0u && hits[pos - 1u].sort_tmin < cand.sort_tmin) {
                                hits[pos] = hits[pos - 1u];
                                --pos;
                            }
                            hits[pos] = cand;
                        }
                    }
                    if (n_hits > 0u) {
                        for (uint32_t i = 0u; i + 1u < n_hits; ++i) {
                            if (sp < 256u) {
                                stack[sp++] = hits[i];
                            }
                        }
                        cur = hits[n_hits - 1u];
                        continue;
                    }
                }
            }
        }
        if (sp == 0u) {
            break;
        }
        cur = stack[--sp];
    }

    alignas(64) float out_t[16], out_u[16], out_v[16];
    alignas(64) uint32_t out_tri[16];
    _mm512_store_ps(out_t, best_t);
    _mm512_store_ps(out_u, best_u);
    _mm512_store_ps(out_v, best_v);
    _mm512_store_si512(out_tri, best_tri);
    for (uint32_t k = 0; k < count; ++k) {
        if (out_tri[k] != 0xFFFFFFFFu) {
            out_hits[k].t = out_t[k];
            out_hits[k].u = out_u[k];
            out_hits[k].v = out_v[k];
            out_hits[k].tri_id = out_tri[k];
        }
    }
}

// Lean 32-YMM EVEX Register-Descent Secondary Kernel (AVX-512VL + k-mask predicates).
// Keeps all ray & constant vectors live in AVX-512's 32 YMM registers (zero spills),
// visits nearest leaves immediately for optimal early-t pruning, and skips stack/sort on 1-hit & 2-hit nodes.
void intersect_single_qbvh8_avx512(const AccelView& accel, const SingleRay& r, CompactHit& out_hit) {
    out_hit.t = 1e30f;
    out_hit.u = 0.0f;
    out_hit.v = 0.0f;
    out_hit.tri_id = 0xFFFFFFFFu;
    if (accel.qbvh8 == nullptr || accel.qbvh8_count == 0u) {
        intersect_single_hot_scalar(accel, r, out_hit);
        return;
    }

    const uint32_t sx_neg = (r.ix < 0.0f) ? 1u : 0u;
    const uint32_t sy_neg = (r.iy < 0.0f) ? 1u : 0u;
    const uint32_t sz_neg = (r.iz < 0.0f) ? 1u : 0u;
    const uint32_t sx_pos = sx_neg ^ 1u;
    const uint32_t sy_pos = sy_neg ^ 1u;
    const uint32_t sz_pos = sz_neg ^ 1u;

    // Hoisted into EVEX YMM0..YMM31 once per ray (zero register spills on AVX-512)
    const __m256 ox = _mm256_set1_ps(r.ox);
    const __m256 oy = _mm256_set1_ps(r.oy);
    const __m256 oz = _mm256_set1_ps(r.oz);
    const __m256 dx = _mm256_set1_ps(r.dx);
    const __m256 dy = _mm256_set1_ps(r.dy);
    const __m256 dz = _mm256_set1_ps(r.dz);
    const __m256 abs_mask = _mm256_castsi256_ps(_mm256_set1_epi32(0x7FFFFFFF));
    const __m256 sign_mask = _mm256_castsi256_ps(_mm256_set1_epi32(static_cast<int>(0x80000000u)));
    const __m256 v_tnear = _mm256_set1_ps(0.0001f);
    const __m256 v_tmin_tri = _mm256_set1_ps(0.0002f);
    const __m256 v_eps = _mm256_set1_ps(1e-8f);
    const __m256 v_zero = _mm256_setzero_ps();
    const __m256 v_one = _mm256_set1_ps(1.0f);
    __m256 v_best_t = _mm256_set1_ps(out_hit.t);
    __m256 v_best_pad = _mm256_set1_ps(out_hit.t * 1.0001f);

    WideStackItem8Avx512 stack[128];
    uint32_t sp = 0u;
    uint32_t cur_ref = 0u;
    float cur_tmin = -1e30f;

    while (true) {
        if (cur_tmin < out_hit.t) {
            if ((cur_ref & kWideLeafBit) != 0u) {
                const TriBlock8& blk = accel.tri_blocks8[cur_ref & ~kWideLeafBit];
                if (intersect_triblock8_evex_hoisted(
                        blk, ox, oy, oz, dx, dy, dz,
                        abs_mask, sign_mask, v_eps, v_zero, v_one, v_tmin_tri,
                        v_best_t, v_best_pad, out_hit)) {
                    v_best_t = _mm256_set1_ps(out_hit.t);
                    v_best_pad = _mm256_set1_ps(out_hit.t * 1.0001f);
                }
            } else {
                const QBvh8Node& node = accel.qbvh8[cur_ref];
                const __m256 px_v = _mm256_set1_ps((node.ox - r.ox) * r.ix);
                const __m256 sx_v = _mm256_set1_ps(exp2_i8_avx512(node.ex) * r.ix);
                __m256 tmin = _mm256_max_ps(v_tnear, _mm256_add_ps(px_v, _mm256_mul_ps(sx_v, load_u16x8_to_f32_evex(node.qx[sx_neg]))));
                __m256 tmax = _mm256_add_ps(px_v, _mm256_mul_ps(sx_v, load_u16x8_to_f32_evex(node.qx[sx_pos])));

                const __m256 py_v = _mm256_set1_ps((node.oy - r.oy) * r.iy);
                const __m256 sy_v = _mm256_set1_ps(exp2_i8_avx512(node.ey) * r.iy);
                tmin = _mm256_max_ps(tmin, _mm256_add_ps(py_v, _mm256_mul_ps(sy_v, load_u16x8_to_f32_evex(node.qy[sy_neg]))));
                tmax = _mm256_min_ps(tmax, _mm256_add_ps(py_v, _mm256_mul_ps(sy_v, load_u16x8_to_f32_evex(node.qy[sy_pos]))));

                const __m256 pz_v = _mm256_set1_ps((node.oz - r.oz) * r.iz);
                const __m256 sz_v = _mm256_set1_ps(exp2_i8_avx512(node.ez) * r.iz);
                tmin = _mm256_max_ps(tmin, _mm256_add_ps(pz_v, _mm256_mul_ps(sz_v, load_u16x8_to_f32_evex(node.qz[sz_neg]))));
                tmax = _mm256_min_ps(tmax, _mm256_add_ps(pz_v, _mm256_mul_ps(sz_v, load_u16x8_to_f32_evex(node.qz[sz_pos]))));

                const __mmask8 m1 = _mm256_mask_cmp_ps_mask(static_cast<__mmask8>(node.valid_mask), tmax, tmin, _CMP_GE_OQ);
                uint32_t mask = static_cast<uint32_t>(_mm256_mask_cmp_ps_mask(m1, tmin, v_best_t, _CMP_LT_OQ));
                if (mask != 0u) {
                    const uint32_t l0 = zapt_ctz32(mask);
                    mask &= mask - 1u;
                    if (mask == 0u) {
                        // 1-hit fast path: immediate register descent + L1D stack-top prefetch
                        cur_ref = decode_child8(node, l0);
                        cur_tmin = -1e30f;
                        if (sp > 0u) {
                            const uint32_t pref = stack[sp - 1u].ref;
                            if ((pref & kWideLeafBit) != 0u)
                                _mm_prefetch(reinterpret_cast<const char*>(&accel.tri_blocks8[pref & ~kWideLeafBit]), _MM_HINT_T0);
                            else
                                _mm_prefetch(reinterpret_cast<const char*>(&accel.qbvh8[pref]), _MM_HINT_T0);
                        }
                        continue;
                    }
                    alignas(32) float tmins[8];
                    _mm256_store_ps(tmins, tmin);
                    const uint32_t l1 = zapt_ctz32(mask);
                    mask &= mask - 1u;
                    if (mask == 0u) {
                        // 2-hit fast path: single compare-swap + immediate descent
                        const uint32_t r0 = decode_child8(node, l0);
                        const uint32_t r1 = decode_child8(node, l1);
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
                    // 3..8 hits: descending insertion sort + immediate descent on nearest
                    WideStackItem8Avx512 hits[8];
                    hits[0] = {decode_child8(node, l0), tmins[l0]};
                    const WideStackItem8Avx512 c1{decode_child8(node, l1), tmins[l1]};
                    if (hits[0].tmin < c1.tmin) { hits[1] = hits[0]; hits[0] = c1; }
                    else { hits[1] = c1; }
                    uint32_t n_hits = 2u;
                    while (mask != 0u) {
                        const uint32_t lane = zapt_ctz32(mask);
                        mask &= mask - 1u;
                        const WideStackItem8Avx512 cand{decode_child8(node, lane), tmins[lane]};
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
        const WideStackItem8Avx512 next = stack[--sp];
        cur_ref = next.ref;
        cur_tmin = next.tmin;
    }
}


namespace {

// ============================================================================
// V2.0 Pass 2: Cross-Architecture 2-Way Continuous-Refill 32-YMM EVEX Pool
// - Strict-LCD DDR5/LPDDR5 tuned (512-bit desktop, workstation, server, and
//   non-SMT wide cores): 1.66 KB total state (~5% of
//   32 KB L1D), LFB-safe branchless 1L node / 1L leaf prefetch (fixes D4
//   over-prefetch congestion & GCC DCE), single-site force-inlined step loop
//   (compact L1I footprint, zero per-step call/vzeroupper overhead, all 7
//   shared constants hoisted in YMM16..YMM31), and continuous slot refill.
// ============================================================================
ZAPT_FORCE_INLINE void prefetch_ref8_avx512(const AccelView& accel, uint32_t ref) {
    const char* p = ((ref & kWideLeafBit) != 0u)
        ? reinterpret_cast<const char*>(&accel.tri_blocks8[ref & ~kWideLeafBit])
        : reinterpret_cast<const char*>(&accel.qbvh8[ref]);
    _mm_prefetch(p, _MM_HINT_T0);
}

struct alignas(64) PoolRayState8Avx512 {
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
    WideStackItem8Avx512 stack[96];
};

ZAPT_FORCE_INLINE bool step_ray_qbvh8_avx512(
    const AccelView& accel,
    PoolRayState8Avx512& st,
    __m256 abs_mask, __m256 sign_mask,
    __m256 v_eps, __m256 v_zero, __m256 v_one,
    __m256 v_tnear, __m256 v_tmin_tri) {
    // Drain culled stack entries until a live candidate is found or the stack empties
    while (st.cur_tmin >= st.hit.t) {
        if (st.sp == 0u) {
            return false;
        }
        const WideStackItem8Avx512 next = st.stack[--st.sp];
        st.cur_ref = next.ref;
        st.cur_tmin = next.tmin;
    }

    const SingleRay& r = st.r;
    if ((st.cur_ref & kWideLeafBit) != 0u) {
        const TriBlock8& blk = accel.tri_blocks8[st.cur_ref & ~kWideLeafBit];
        (void)intersect_triblock8_evex_hoisted(
            blk,
            _mm256_set1_ps(r.ox), _mm256_set1_ps(r.oy), _mm256_set1_ps(r.oz),
            _mm256_set1_ps(r.dx), _mm256_set1_ps(r.dy), _mm256_set1_ps(r.dz),
            abs_mask, sign_mask, v_eps, v_zero, v_one, v_tmin_tri,
            _mm256_set1_ps(st.hit.t), _mm256_set1_ps(st.hit.t * 1.0001f),
            st.hit);
        // Pop next live candidate and prefetch it before switching to the sibling ray
        while (st.sp > 0u) {
            const WideStackItem8Avx512 next = st.stack[--st.sp];
            if (next.tmin < st.hit.t) {
                st.cur_ref = next.ref;
                st.cur_tmin = next.tmin;
                prefetch_ref8_avx512(accel, st.cur_ref);
                return true;
            }
        }
        return false;
    }

    const QBvh8Node& node = accel.qbvh8[st.cur_ref];
    const uint32_t sx_neg = st.sx_neg, sy_neg = st.sy_neg, sz_neg = st.sz_neg;
    const uint32_t sx_pos = sx_neg ^ 1u, sy_pos = sy_neg ^ 1u, sz_pos = sz_neg ^ 1u;
    const __m256 v_best_t = _mm256_set1_ps(st.hit.t);

    const __m256 px_v = _mm256_set1_ps((node.ox - r.ox) * r.ix);
    const __m256 sx_v = _mm256_set1_ps(exp2_i8_avx512(node.ex) * r.ix);
    __m256 tmin = _mm256_max_ps(v_tnear, _mm256_add_ps(px_v, _mm256_mul_ps(sx_v, load_u16x8_to_f32_evex(node.qx[sx_neg]))));
    __m256 tmax = _mm256_add_ps(px_v, _mm256_mul_ps(sx_v, load_u16x8_to_f32_evex(node.qx[sx_pos])));

    const __m256 py_v = _mm256_set1_ps((node.oy - r.oy) * r.iy);
    const __m256 sy_v = _mm256_set1_ps(exp2_i8_avx512(node.ey) * r.iy);
    tmin = _mm256_max_ps(tmin, _mm256_add_ps(py_v, _mm256_mul_ps(sy_v, load_u16x8_to_f32_evex(node.qy[sy_neg]))));
    tmax = _mm256_min_ps(tmax, _mm256_add_ps(py_v, _mm256_mul_ps(sy_v, load_u16x8_to_f32_evex(node.qy[sy_pos]))));

    const __m256 pz_v = _mm256_set1_ps((node.oz - r.oz) * r.iz);
    const __m256 sz_v = _mm256_set1_ps(exp2_i8_avx512(node.ez) * r.iz);
    tmin = _mm256_max_ps(tmin, _mm256_add_ps(pz_v, _mm256_mul_ps(sz_v, load_u16x8_to_f32_evex(node.qz[sz_neg]))));
    tmax = _mm256_min_ps(tmax, _mm256_add_ps(pz_v, _mm256_mul_ps(sz_v, load_u16x8_to_f32_evex(node.qz[sz_pos]))));

    const __mmask8 m1 = _mm256_mask_cmp_ps_mask(static_cast<__mmask8>(node.valid_mask), tmax, tmin, _CMP_GE_OQ);
    uint32_t mask = static_cast<uint32_t>(_mm256_mask_cmp_ps_mask(m1, tmin, v_best_t, _CMP_LT_OQ));
    if (mask != 0u) {
        const uint32_t l0 = zapt_ctz32(mask);
        mask &= mask - 1u;
        if (mask == 0u) {
            st.cur_ref = decode_child8(node, l0);
            st.cur_tmin = -1e30f;
            prefetch_ref8_avx512(accel, st.cur_ref);
            return true;
        }
        alignas(32) float tmins[8];
        _mm256_store_ps(tmins, tmin);
        const uint32_t l1 = zapt_ctz32(mask);
        mask &= mask - 1u;
        if (mask == 0u) {
            const uint32_t r0 = decode_child8(node, l0);
            const uint32_t r1 = decode_child8(node, l1);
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
            prefetch_ref8_avx512(accel, st.cur_ref);
            return true;
        }
        WideStackItem8Avx512 hits[8];
        hits[0] = {decode_child8(node, l0), tmins[l0]};
        const WideStackItem8Avx512 c1{decode_child8(node, l1), tmins[l1]};
        if (hits[0].tmin < c1.tmin) { hits[1] = hits[0]; hits[0] = c1; }
        else { hits[1] = c1; }
        uint32_t n_hits = 2u;
        while (mask != 0u) {
            const uint32_t lane = zapt_ctz32(mask);
            mask &= mask - 1u;
            const WideStackItem8Avx512 cand{decode_child8(node, lane), tmins[lane]};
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
        prefetch_ref8_avx512(accel, st.cur_ref);
        return true;
    }

    while (st.sp > 0u) {
        const WideStackItem8Avx512 next = st.stack[--st.sp];
        if (next.tmin < st.hit.t) {
            st.cur_ref = next.ref;
            st.cur_tmin = next.tmin;
            prefetch_ref8_avx512(accel, st.cur_ref);
            return true;
        }
    }
    return false;
}

ZAPT_NOINLINE void intersect_pool2_qbvh8_avx512(
    const AccelView& accel,
    const float* ox, const float* oy, const float* oz,
    const float* dx, const float* dy, const float* dz,
    const float* ix, const float* iy, const float* iz,
    const uint8_t* idx_map,
    uint32_t n_act,
    CompactHit* out_hits) {
    if (n_act == 0u) return;

    auto ray_of = [&](uint32_t k) -> uint32_t {
        return (idx_map != nullptr) ? static_cast<uint32_t>(idx_map[k]) : k;
    };

    if (accel.qbvh8 == nullptr || accel.qbvh8_count == 0u) {
        for (uint32_t k = 0u; k < n_act; ++k) {
            const uint32_t ri = ray_of(k);
            const SingleRay sr{ox[ri], oy[ri], oz[ri], dx[ri], dy[ri], dz[ri], ix[ri], iy[ri], iz[ri]};
            intersect_single_hot_scalar(accel, sr, out_hits[ri]);
        }
        return;
    }
    if (n_act == 1u) {
        const uint32_t ri = ray_of(0u);
        const SingleRay sr{ox[ri], oy[ri], oz[ri], dx[ri], dy[ri], dz[ri], ix[ri], iy[ri], iz[ri]};
        intersect_single_qbvh8_avx512(accel, sr, out_hits[ri]);
        return;
    }

    const __m256 abs_mask   = _mm256_castsi256_ps(_mm256_set1_epi32(0x7FFFFFFF));
    const __m256 sign_mask  = _mm256_castsi256_ps(_mm256_set1_epi32(static_cast<int>(0x80000000u)));
    const __m256 v_eps      = _mm256_set1_ps(1e-8f);
    const __m256 v_zero     = _mm256_setzero_ps();
    const __m256 v_one      = _mm256_set1_ps(1.0f);
    const __m256 v_tnear    = _mm256_set1_ps(0.0001f);
    const __m256 v_tmin_tri = _mm256_set1_ps(0.0002f);

    PoolRayState8Avx512 s0; // stack[] intentionally uninitialized (only popped when sp > 0)
    PoolRayState8Avx512 s1;

    auto init_slot = [&](PoolRayState8Avx512& st, uint32_t ri) {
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

    init_slot(s0, ray_of(0u));
    init_slot(s1, ray_of(1u));
    uint32_t next_k = 2u;

    // Single-site pointer-swap 2-way continuous refill:
    // - 1 inlined copy of step_ray_qbvh8_avx512 (compact L1I, zero per-step call/vzeroupper)
    // - All 7 constants live in YMM16..YMM31 across every step
    // - Eliminates static-pair tail collapse across both Bounce-1 fallback & Bounces 2..N-1
    PoolRayState8Avx512* cur_st = &s0;
    PoolRayState8Avx512* alt_st = &s1;
    while (true) {
        if (!step_ray_qbvh8_avx512(accel, *cur_st, abs_mask, sign_mask, v_eps, v_zero, v_one, v_tnear, v_tmin_tri)) {
            out_hits[cur_st->ray_idx] = cur_st->hit;
            if (next_k < n_act) {
                init_slot(*cur_st, ray_of(next_k++));
            } else if (alt_st != nullptr) {
                cur_st = alt_st;
                alt_st = nullptr;
                continue;
            } else {
                return;
            }
        }
        if (alt_st != nullptr) {
            PoolRayState8Avx512* tmp = cur_st;
            cur_st = alt_st;
            alt_st = tmp;
        }
    }
}

inline float avx512_floorf(float x) {
    return _mm_cvtss_f32(_mm_floor_ss(_mm_setzero_ps(), _mm_set_ss(x)));
}

inline void avx512_det_sincos_scalar(float x, float& out_s, float& out_c) {
    constexpr float kInvHalfPi = 0.63661977236758134308f;
    constexpr float kHalfPiHi  = 1.5703125f;
    constexpr float kHalfPiMid = 4.837512969970703e-4f;
    constexpr float kHalfPiLo  = 7.549789948768648e-8f;
    const float kf = avx512_floorf(x * kInvHalfPi + 0.5f);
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

// Single-pass 512-bit ZMM bit-exact sin/cos for up to 16 angles (0-ULP match with scalar det_sincos)
[[maybe_unused]] inline void avx512_det_sincos16(const float* x, float* out_s, float* out_c, uint32_t count) {
    const __mmask16 k_rem = (count >= 16u)
        ? static_cast<__mmask16>(0xFFFFu)
        : static_cast<__mmask16>((1u << count) - 1u);
    const __m512 vx = _mm512_maskz_loadu_ps(k_rem, x);
    const __m512 kf = _mm512_roundscale_ps(
        _mm512_add_ps(_mm512_mul_ps(vx, _mm512_set1_ps(0.63661977236758134308f)), _mm512_set1_ps(0.5f)),
        _MM_FROUND_TO_NEG_INF | _MM_FROUND_NO_EXC);
    const __m512i q = _mm512_cvttps_epi32(kf);
    const __m512 r = _mm512_sub_ps(
        _mm512_sub_ps(
            _mm512_sub_ps(vx, _mm512_mul_ps(kf, _mm512_set1_ps(1.5703125f))),
            _mm512_mul_ps(kf, _mm512_set1_ps(4.837512969970703e-4f))),
        _mm512_mul_ps(kf, _mm512_set1_ps(7.549789948768648e-8f)));
    const __m512 r2 = _mm512_mul_ps(r, r);

    const __m512 sp = _mm512_add_ps(r, _mm512_mul_ps(_mm512_mul_ps(r, r2),
        _mm512_add_ps(_mm512_set1_ps(-1.66666667e-1f),
            _mm512_mul_ps(r2, _mm512_add_ps(_mm512_set1_ps(8.33333333e-3f),
                _mm512_mul_ps(r2, _mm512_add_ps(_mm512_set1_ps(-1.98412698e-4f),
                    _mm512_mul_ps(r2, _mm512_set1_ps(2.75573192e-6f)))))))));
    const __m512 cp = _mm512_add_ps(_mm512_set1_ps(1.0f), _mm512_mul_ps(r2,
        _mm512_add_ps(_mm512_set1_ps(-0.5f),
            _mm512_mul_ps(r2, _mm512_add_ps(_mm512_set1_ps(4.16666667e-2f),
                _mm512_mul_ps(r2, _mm512_add_ps(_mm512_set1_ps(-1.38888889e-3f),
                    _mm512_mul_ps(r2, _mm512_set1_ps(2.48015873e-5f)))))))));

    const __m512i v_i1 = _mm512_set1_epi32(1);
    const __m512i v_i2 = _mm512_set1_epi32(2);
    const __mmask16 swap_m = _mm512_test_epi32_mask(q, v_i1);
    const __m512 sin_mag = _mm512_mask_blend_ps(swap_m, sp, cp);
    const __m512 cos_mag = _mm512_mask_blend_ps(swap_m, cp, sp);

    const __m512i sin_sign = _mm512_slli_epi32(_mm512_and_epi32(q, v_i2), 30);
    const __m512i cos_sign = _mm512_slli_epi32(_mm512_and_epi32(_mm512_add_epi32(q, v_i1), v_i2), 30);

    const __m512 res_s = _mm512_castsi512_ps(_mm512_xor_epi32(_mm512_castps_si512(sin_mag), sin_sign));
    const __m512 res_c = _mm512_castsi512_ps(_mm512_xor_epi32(_mm512_castps_si512(cos_mag), cos_sign));

    _mm512_mask_storeu_ps(out_s, k_rem, res_s);
    _mm512_mask_storeu_ps(out_c, k_rem, res_c);
}

inline PodVec3 avx512_sample_tex(const TexturePodView& tex, float u, float v) {
    if (tex.width == 0u || tex.height == 0u || tex.rgb == nullptr) return {1.0f, 1.0f, 1.0f};
    const float fu = u - avx512_floorf(u);
    const float fv = v - avx512_floorf(v);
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

inline bool avx512_shade_hit_common(const BucketTaskPod& task,
                                    const PodRay& ray,
                                    const CompactHit& hit,
                                    bool use_pretrig,
                                    float pre_sp, float pre_cp, float pre_r2,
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
        base_color = pv_mul(base_color, avx512_sample_tex(task.textures[static_cast<uint32_t>(mat.texture_id)], tu, tv));
    }

    PodVec3 next_dir{0.0f, 1.0f, 0.0f};
    PodVec3 next_origin = pv_add(hit_pos, pv_scale(ff_n, 0.0005f));

    if (mat.type == 0u) {
        float sp = pre_sp, cp = pre_cp, r2 = pre_r2;
        if (!use_pretrig) {
            const float r1 = pod_pcg_next_float(rng);
            r2 = pod_pcg_next_float(rng);
            avx512_det_sincos_scalar(kPodTwoPi * r1, sp, cp);
        }
        const float r = pod_sqrtf(r2);
        const float z = pod_sqrtf(pod_maxf(0.0f, 1.0f - r2));
        PodVec3 t{}, b{};
        pod_build_onb(ff_n, t, b);
        next_dir = pv_normalize(pv_add(pv_add(pv_scale(t, r * cp), pv_scale(b, r * sp)), pv_scale(ff_n, z)));
        throughput = pv_mul(throughput, base_color);
    } else if (mat.type == 1u) {
        const float alpha = pod_maxf(0.02f, mat.roughness * mat.roughness);
        float sp = pre_sp, cp = pre_cp, r2 = pre_r2;
        if (!use_pretrig) {
            const float r1 = pod_pcg_next_float(rng);
            r2 = pod_pcg_next_float(rng);
            avx512_det_sincos_scalar(kPodTwoPi * r1, sp, cp);
        }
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

// ============================================================================
// Stage 2B-1: 16-Wide ZMM Bit-Exact (0-ULP) BSDF Math Primitives
// All ops match bsdf_pod.h IEEE-754 evaluation order under fp_contract(off),
// using pure AVX-512F integer-cast bit-ops + native __mmask16 predicates.
// ============================================================================
[[maybe_unused]] inline void avx512_det_sincos16_vec(__m512 vx, __m512& out_s, __m512& out_c) {
    const __m512 kf = _mm512_roundscale_ps(
        _mm512_add_ps(_mm512_mul_ps(vx, _mm512_set1_ps(0.63661977236758134308f)), _mm512_set1_ps(0.5f)),
        _MM_FROUND_TO_NEG_INF | _MM_FROUND_NO_EXC);
    const __m512i q = _mm512_cvttps_epi32(kf);
    const __m512 r = _mm512_sub_ps(
        _mm512_sub_ps(
            _mm512_sub_ps(vx, _mm512_mul_ps(kf, _mm512_set1_ps(1.5703125f))),
            _mm512_mul_ps(kf, _mm512_set1_ps(4.837512969970703e-4f))),
        _mm512_mul_ps(kf, _mm512_set1_ps(7.549789948768648e-8f)));
    const __m512 r2 = _mm512_mul_ps(r, r);

    const __m512 sp = _mm512_add_ps(r, _mm512_mul_ps(_mm512_mul_ps(r, r2),
        _mm512_add_ps(_mm512_set1_ps(-1.66666667e-1f),
            _mm512_mul_ps(r2, _mm512_add_ps(_mm512_set1_ps(8.33333333e-3f),
                _mm512_mul_ps(r2, _mm512_add_ps(_mm512_set1_ps(-1.98412698e-4f),
                    _mm512_mul_ps(r2, _mm512_set1_ps(2.75573192e-6f)))))))));
    const __m512 cp = _mm512_add_ps(_mm512_set1_ps(1.0f), _mm512_mul_ps(r2,
        _mm512_add_ps(_mm512_set1_ps(-0.5f),
            _mm512_mul_ps(r2, _mm512_add_ps(_mm512_set1_ps(4.16666667e-2f),
                _mm512_mul_ps(r2, _mm512_add_ps(_mm512_set1_ps(-1.38888889e-3f),
                    _mm512_mul_ps(r2, _mm512_set1_ps(2.48015873e-5f)))))))));

    const __m512i v_i1 = _mm512_set1_epi32(1);
    const __m512i v_i2 = _mm512_set1_epi32(2);
    const __mmask16 swap_m = _mm512_test_epi32_mask(q, v_i1);
    const __m512 sin_mag = _mm512_mask_blend_ps(swap_m, sp, cp);
    const __m512 cos_mag = _mm512_mask_blend_ps(swap_m, cp, sp);

    const __m512i sin_sign = _mm512_slli_epi32(_mm512_and_epi32(q, v_i2), 30);
    const __m512i cos_sign = _mm512_slli_epi32(_mm512_and_epi32(_mm512_add_epi32(q, v_i1), v_i2), 30);

    out_s = _mm512_castsi512_ps(_mm512_xor_epi32(_mm512_castps_si512(sin_mag), sin_sign));
    out_c = _mm512_castsi512_ps(_mm512_xor_epi32(_mm512_castps_si512(cos_mag), cos_sign));
}

[[maybe_unused]] inline __m512 avx512_dot16(__m512 ax, __m512 ay, __m512 az,
                                            __m512 bx, __m512 by, __m512 bz) {
    return _mm512_add_ps(_mm512_add_ps(_mm512_mul_ps(ax, bx), _mm512_mul_ps(ay, by)), _mm512_mul_ps(az, bz));
}

[[maybe_unused]] inline void avx512_cross16(__m512 ax, __m512 ay, __m512 az,
                                            __m512 bx, __m512 by, __m512 bz,
                                            __m512& cx, __m512& cy, __m512& cz) {
    cx = _mm512_sub_ps(_mm512_mul_ps(ay, bz), _mm512_mul_ps(az, by));
    cy = _mm512_sub_ps(_mm512_mul_ps(az, bx), _mm512_mul_ps(ax, bz));
    cz = _mm512_sub_ps(_mm512_mul_ps(ax, by), _mm512_mul_ps(ay, bx));
}

[[maybe_unused]] inline void avx512_normalize16(__m512 vx, __m512 vy, __m512 vz,
                                                __m512& ox, __m512& oy, __m512& oz) {
    const __m512 v_one = _mm512_set1_ps(1.0f);
    const __m512 v_zero = _mm512_setzero_ps();
    const __m512 lsq = avx512_dot16(vx, vy, vz, vx, vy, vz);
    const __mmask16 ok = _mm512_cmp_ps_mask(lsq, _mm512_set1_ps(1e-20f), _CMP_GT_OQ);
    const __m512 safe_lsq = _mm512_mask_blend_ps(ok, v_one, lsq);
    const __m512 inv_len = _mm512_div_ps(v_one, _mm512_sqrt_ps(safe_lsq));
    ox = _mm512_mask_blend_ps(ok, v_zero, _mm512_mul_ps(vx, inv_len));
    oy = _mm512_mask_blend_ps(ok, v_one,  _mm512_mul_ps(vy, inv_len));
    oz = _mm512_mask_blend_ps(ok, v_zero, _mm512_mul_ps(vz, inv_len));
}

[[maybe_unused]] inline void avx512_build_onb16(__m512 nx, __m512 ny, __m512 nz,
                                                __m512& tx, __m512& ty, __m512& tz,
                                                __m512& bx, __m512& by, __m512& bz) {
    const __m512i abs_mask_i = _mm512_set1_epi32(0x7FFFFFFF);
    const __m512 v_zero = _mm512_setzero_ps();
    const __m512 v_one = _mm512_set1_ps(1.0f);
    const __m512 abs_nx = _mm512_castsi512_ps(_mm512_and_epi32(_mm512_castps_si512(nx), abs_mask_i));
    const __mmask16 high_x = _mm512_cmp_ps_mask(abs_nx, _mm512_set1_ps(0.9f), _CMP_GT_OQ);
    const __m512 ax = _mm512_mask_blend_ps(high_x, v_one, v_zero);
    const __m512 ay = _mm512_mask_blend_ps(high_x, v_zero, v_one);
    __m512 rtx{}, rty{}, rtz{};
    avx512_cross16(ax, ay, v_zero, nx, ny, nz, rtx, rty, rtz);
    avx512_normalize16(rtx, rty, rtz, tx, ty, tz);
    avx512_cross16(nx, ny, nz, tx, ty, tz, bx, by, bz);
}

[[maybe_unused]] inline void avx512_reflect16(__m512 vx, __m512 vy, __m512 vz,
                                              __m512 nx, __m512 ny, __m512 nz,
                                              __m512& rx, __m512& ry, __m512& rz) {
    const __m512 s = _mm512_mul_ps(_mm512_set1_ps(2.0f), avx512_dot16(vx, vy, vz, nx, ny, nz));
    rx = _mm512_sub_ps(vx, _mm512_mul_ps(nx, s));
    ry = _mm512_sub_ps(vy, _mm512_mul_ps(ny, s));
    rz = _mm512_sub_ps(vz, _mm512_mul_ps(nz, s));
}

[[maybe_unused]] inline __m512 avx512_schlick_fresnel16(__m512 cos_theta, __m512 ior) {
    const __m512 v_one = _mm512_set1_ps(1.0f);
    const __m512 v_zero = _mm512_setzero_ps();
    __m512 r0 = _mm512_div_ps(_mm512_sub_ps(v_one, ior), _mm512_add_ps(v_one, ior));
    r0 = _mm512_mul_ps(r0, r0);
    const __m512 m = _mm512_min_ps(v_one, _mm512_max_ps(v_zero, _mm512_sub_ps(v_one, cos_theta)));
    const __m512 m2 = _mm512_mul_ps(m, m);
    const __m512 m5 = _mm512_mul_ps(_mm512_mul_ps(m2, m2), m);
    return _mm512_add_ps(r0, _mm512_mul_ps(_mm512_sub_ps(v_one, r0), m5));
}

[[maybe_unused]] inline void avx512_refract16(__m512 uvx, __m512 uvy, __m512 uvz,
                                              __m512 nx, __m512 ny, __m512 nz,
                                              __m512 ratio,
                                              __m512& rx, __m512& ry, __m512& rz) {
    const __m512i sign_mask_i = _mm512_set1_epi32(static_cast<int>(0x80000000u));
    const __m512 v_one = _mm512_set1_ps(1.0f);
    const __m512 v_zero = _mm512_setzero_ps();
    const __m512 nuvx = _mm512_castsi512_ps(_mm512_xor_epi32(_mm512_castps_si512(uvx), sign_mask_i));
    const __m512 nuvy = _mm512_castsi512_ps(_mm512_xor_epi32(_mm512_castps_si512(uvy), sign_mask_i));
    const __m512 nuvz = _mm512_castsi512_ps(_mm512_xor_epi32(_mm512_castps_si512(uvz), sign_mask_i));
    const __m512 cos_theta = _mm512_min_ps(avx512_dot16(nuvx, nuvy, nuvz, nx, ny, nz), v_one);
    const __m512 px = _mm512_mul_ps(_mm512_add_ps(uvx, _mm512_mul_ps(nx, cos_theta)), ratio);
    const __m512 py = _mm512_mul_ps(_mm512_add_ps(uvy, _mm512_mul_ps(ny, cos_theta)), ratio);
    const __m512 pz = _mm512_mul_ps(_mm512_add_ps(uvz, _mm512_mul_ps(nz, cos_theta)), ratio);
    const __m512 k = _mm512_max_ps(v_zero, _mm512_sub_ps(v_one, avx512_dot16(px, py, pz, px, py, pz)));
    const __m512 neg_sqrt_k = _mm512_castsi512_ps(_mm512_xor_epi32(_mm512_castps_si512(_mm512_sqrt_ps(k)), sign_mask_i));
    const __m512 sx = _mm512_add_ps(px, _mm512_mul_ps(nx, neg_sqrt_k));
    const __m512 sy = _mm512_add_ps(py, _mm512_mul_ps(ny, neg_sqrt_k));
    const __m512 sz = _mm512_add_ps(pz, _mm512_mul_ps(nz, neg_sqrt_k));
    avx512_normalize16(sx, sy, sz, rx, ry, rz);
}

inline __m512 avx512_safe_inv16(__m512 c) {
    const __m512i abs_mask_i  = _mm512_set1_epi32(0x7FFFFFFF);
    const __m512i sign_mask_i = _mm512_set1_epi32(static_cast<int>(0x80000000u));
    const __m512i ci = _mm512_castps_si512(c);
    const __m512 ac = _mm512_castsi512_ps(_mm512_and_epi32(ci, abs_mask_i));
    const __mmask16 tiny = _mm512_cmp_ps_mask(ac, _mm512_set1_ps(1e-8f), _CMP_LT_OQ);
    const __m512 fallback = _mm512_castsi512_ps(
        _mm512_or_epi32(_mm512_and_epi32(ci, sign_mask_i), _mm512_castps_si512(_mm512_set1_ps(1e8f))));
    const __m512 safe_c = _mm512_mask_blend_ps(tiny, c, _mm512_set1_ps(1.0f));
    return _mm512_mask_blend_ps(tiny, _mm512_div_ps(_mm512_set1_ps(1.0f), safe_c), fallback);
}

// Single-pass 512-bit ZMM Primary Camera Ray Generator (all <=16 rays in 1 ZMM pass, 0-ULP exact)
inline void generate_primary_packet_avx512(
    const CameraPod& cam,
    const float* px_f, const float* py_f,
    const float* jx_f, const float* jy_f,
    PacketRay16& pkt) {
    const __m512 v_ox = _mm512_set1_ps(cam.pos_x);
    const __m512 v_oy = _mm512_set1_ps(cam.pos_y);
    const __m512 v_oz = _mm512_set1_ps(cam.pos_z);
    const __m512 v_fx = _mm512_set1_ps(cam.fwd_x);
    const __m512 v_fy = _mm512_set1_ps(cam.fwd_y);
    const __m512 v_fz = _mm512_set1_ps(cam.fwd_z);
    const __m512 v_rx = _mm512_set1_ps(cam.right_x);
    const __m512 v_ry = _mm512_set1_ps(cam.right_y);
    const __m512 v_rz = _mm512_set1_ps(cam.right_z);
    const __m512 v_ux = _mm512_set1_ps(cam.up_x);
    const __m512 v_uy = _mm512_set1_ps(cam.up_y);
    const __m512 v_uz = _mm512_set1_ps(cam.up_z);
    const __m512 v_one = _mm512_set1_ps(1.0f);
    const __m512 v_two = _mm512_set1_ps(2.0f);
    const __m512 v_zero = _mm512_setzero_ps();

    const __m512 u = _mm512_mul_ps(_mm512_add_ps(_mm512_load_ps(px_f), _mm512_load_ps(jx_f)), _mm512_set1_ps(cam.inv_w));
    const __m512 v = _mm512_mul_ps(_mm512_add_ps(_mm512_load_ps(py_f), _mm512_load_ps(jy_f)), _mm512_set1_ps(cam.inv_h));
    const __m512 sx = _mm512_mul_ps(_mm512_sub_ps(_mm512_mul_ps(v_two, u), v_one), _mm512_set1_ps(cam.half_w));
    const __m512 sy = _mm512_mul_ps(_mm512_sub_ps(v_one, _mm512_mul_ps(v_two, v)), _mm512_set1_ps(cam.half_h));

    const __m512 dx = _mm512_add_ps(_mm512_add_ps(v_fx, _mm512_mul_ps(v_rx, sx)), _mm512_mul_ps(v_ux, sy));
    const __m512 dy = _mm512_add_ps(_mm512_add_ps(v_fy, _mm512_mul_ps(v_ry, sx)), _mm512_mul_ps(v_uy, sy));
    const __m512 dz = _mm512_add_ps(_mm512_add_ps(v_fz, _mm512_mul_ps(v_rz, sx)), _mm512_mul_ps(v_uz, sy));

    const __m512 lsq = _mm512_add_ps(_mm512_add_ps(_mm512_mul_ps(dx, dx), _mm512_mul_ps(dy, dy)), _mm512_mul_ps(dz, dz));
    const __mmask16 ok = _mm512_cmp_ps_mask(lsq, _mm512_set1_ps(1e-20f), _CMP_GT_OQ);
    const __m512 safe_lsq = _mm512_mask_blend_ps(ok, v_one, lsq);
    const __m512 inv_len = _mm512_div_ps(v_one, _mm512_sqrt_ps(safe_lsq));

    const __m512 ndx = _mm512_mask_blend_ps(ok, v_zero, _mm512_mul_ps(dx, inv_len));
    const __m512 ndy = _mm512_mask_blend_ps(ok, v_one,  _mm512_mul_ps(dy, inv_len));
    const __m512 ndz = _mm512_mask_blend_ps(ok, v_zero, _mm512_mul_ps(dz, inv_len));

    _mm512_store_ps(pkt.ox, v_ox);
    _mm512_store_ps(pkt.oy, v_oy);
    _mm512_store_ps(pkt.oz, v_oz);
    _mm512_store_ps(pkt.dx, ndx);
    _mm512_store_ps(pkt.dy, ndy);
    _mm512_store_ps(pkt.dz, ndz);
    _mm512_store_ps(pkt.ix, avx512_safe_inv16(ndx));
    _mm512_store_ps(pkt.iy, avx512_safe_inv16(ndy));
    _mm512_store_ps(pkt.iz, avx512_safe_inv16(ndz));
}

// Fast 15-op sign-indexed general-origin 512-bit ZMM slab test for same-octant secondary packets
inline __mmask16 intersect_aabb_pkt16_octant_avx512(
    float b_near_x, float b_far_x,
    float b_near_y, float b_far_y,
    float b_near_z, float b_far_z,
    __m512 ox, __m512 oy, __m512 oz,
    __m512 ix, __m512 iy, __m512 iz,
    __m512 best_t,
    __m512 tnear,
    __mmask16 active_mask,
    __m512& out_tmin) {
    const __m512 tx_n = _mm512_mul_ps(_mm512_sub_ps(_mm512_set1_ps(b_near_x), ox), ix);
    const __m512 tx_f = _mm512_mul_ps(_mm512_sub_ps(_mm512_set1_ps(b_far_x),  ox), ix);
    const __m512 ty_n = _mm512_mul_ps(_mm512_sub_ps(_mm512_set1_ps(b_near_y), oy), iy);
    const __m512 ty_f = _mm512_mul_ps(_mm512_sub_ps(_mm512_set1_ps(b_far_y),  oy), iy);
    const __m512 tz_n = _mm512_mul_ps(_mm512_sub_ps(_mm512_set1_ps(b_near_z), oz), iz);
    const __m512 tz_f = _mm512_mul_ps(_mm512_sub_ps(_mm512_set1_ps(b_far_z),  oz), iz);
    const __m512 tmin = _mm512_max_ps(_mm512_max_ps(tx_n, ty_n), tz_n);
    const __m512 tmax = _mm512_min_ps(_mm512_min_ps(tx_f, ty_f), tz_f);
    out_tmin = tmin;
    const __m512 min_bound = _mm512_max_ps(tmin, tnear);
    const __mmask16 m1 = _mm512_mask_cmp_ps_mask(active_mask, tmax, min_bound, _CMP_GE_OQ);
    return _mm512_mask_cmp_ps_mask(m1, tmin, best_t, _CMP_LT_OQ);
}

// Coherent Same-Octant 512-bit ZMM Secondary Packet Traversal (for 4..16 coherent secondary rays).
// Uses a provably conservative non-shared-origin 8-wide EVEX frustum pre-cull, sign-indexed 512-bit
// ZMM slab tests, and 1-lane EVEX / 2-lane ZMM dual-ray leaf fast paths for 0-byte SHA-256 parity.
inline void intersect_packet_secondary_avx512(
    const AccelView& accel,
    const PacketRay16& pkt,
    uint32_t oct_bits,
    float ox_min, float ox_max,
    float oy_min, float oy_max,
    float oz_min, float oz_max,
    float ix_lo, float ix_hi,
    float iy_lo, float iy_hi,
    float iz_lo, float iz_hi,
    CompactHit* out_hits) {
    const uint32_t count = pkt.count;
    for (uint32_t i = 0u; i < count; ++i) {
        out_hits[i].t = 1e30f;
        out_hits[i].u = 0.0f;
        out_hits[i].v = 0.0f;
        out_hits[i].tri_id = 0xFFFFFFFFu;
    }
    if (count == 0u || accel.qbvh8 == nullptr || accel.qbvh8_count == 0u) {
        return;
    }

    const __mmask16 valid_lanes =
        (count == 16u) ? static_cast<__mmask16>(0xFFFFu) : static_cast<__mmask16>((1u << count) - 1u);

    const uint32_t fx_neg = (oct_bits >> 0u) & 1u;
    const uint32_t fy_neg = (oct_bits >> 1u) & 1u;
    const uint32_t fz_neg = (oct_bits >> 2u) & 1u;
    const uint32_t fx_pos = fx_neg ^ 1u;
    const uint32_t fy_pos = fy_neg ^ 1u;
    const uint32_t fz_pos = fz_neg ^ 1u;

    const float ox_nb = fx_neg ? ox_min : ox_max;
    const float ox_fb = fx_neg ? ox_max : ox_min;
    const float oy_nb = fy_neg ? oy_min : oy_max;
    const float oy_fb = fy_neg ? oy_max : oy_min;
    const float oz_nb = fz_neg ? oz_min : oz_max;
    const float oz_fb = fz_neg ? oz_max : oz_min;

    // Pad unused lanes with lane 0 so ZMM registers never hold NaN/denormals
    alignas(64) float a_ox[16], a_oy[16], a_oz[16];
    alignas(64) float a_dx[16], a_dy[16], a_dz[16];
    alignas(64) float a_ix[16], a_iy[16], a_iz[16];
    for (uint32_t k = 0u; k < 16u; ++k) {
        const uint32_t src = (k < count) ? k : 0u;
        a_ox[k] = pkt.ox[src]; a_oy[k] = pkt.oy[src]; a_oz[k] = pkt.oz[src];
        a_dx[k] = pkt.dx[src]; a_dy[k] = pkt.dy[src]; a_dz[k] = pkt.dz[src];
        a_ix[k] = pkt.ix[src]; a_iy[k] = pkt.iy[src]; a_iz[k] = pkt.iz[src];
    }
    const __m512 ox = _mm512_load_ps(a_ox);
    const __m512 oy = _mm512_load_ps(a_oy);
    const __m512 oz = _mm512_load_ps(a_oz);
    const __m512 dx = _mm512_load_ps(a_dx);
    const __m512 dy = _mm512_load_ps(a_dy);
    const __m512 dz = _mm512_load_ps(a_dz);
    const __m512 ix = _mm512_load_ps(a_ix);
    const __m512 iy = _mm512_load_ps(a_iy);
    const __m512 iz = _mm512_load_ps(a_iz);

    const __m512i abs_mask_i = _mm512_set1_epi32(0x7FFFFFFF);
    const __m512i sign_mask_i = _mm512_set1_epi32(static_cast<int>(0x80000000u));
    const __m512 v_eps = _mm512_set1_ps(1e-8f);
    const __m512 v_zero = _mm512_setzero_ps();
    const __m512 v_one = _mm512_set1_ps(1.0f);
    const __m512 v_tnear512 = _mm512_set1_ps(0.0001f);
    const __m512 v_tmin_tri = _mm512_set1_ps(0.0002f);

    const __m256 v_tnear256 = _mm256_set1_ps(0.0001f);
    const __m256 v_f_lo_pad = _mm256_set1_ps(1e-4f);
    const __m256 abs_mask256 = _mm256_castsi256_ps(_mm256_set1_epi32(0x7FFFFFFF));
    const __m256 sign_mask256 = _mm256_castsi256_ps(_mm256_set1_epi32(static_cast<int>(0x80000000u)));
    const __m256 v_eps256 = _mm256_set1_ps(1e-8f);
    const __m256 v_zero256 = _mm256_setzero_ps();
    const __m256 v_one256 = _mm256_set1_ps(1.0f);
    const __m256 v_tmin_tri256 = _mm256_set1_ps(0.0002f);

    __m512 best_t = _mm512_set1_ps(1e30f);
    __m512 best_u = _mm512_setzero_ps();
    __m512 best_v = _mm512_setzero_ps();
    __m512i best_tri = _mm512_set1_epi32(-1);
    float max_best_t = 1e30f;

    PktStackItem16 stack[256];
    uint32_t sp = 0u;
    PktStackItem16 cur{0u, valid_lanes, -1e30f, -1e30f};

    while (true) {
        if (cur.min_tmin < max_best_t) {
            if ((cur.ref & kWideLeafBit) != 0u) {
                const TriBlock8& blk = accel.tri_blocks8[cur.ref & ~kWideLeafBit];
                const uint32_t am = static_cast<uint32_t>(cur.active_mask);
                const uint32_t am_rem1 = am & (am - 1u);

                if (am_rem1 == 0u) {
                    const uint32_t lane = zapt_ctz32(am);
                    alignas(64) float bt[16];
                    alignas(64) uint32_t btri[16];
                    _mm512_store_ps(bt, best_t);
                    _mm512_store_si512(btri, best_tri);
                    CompactHit ch{bt[lane], 0.0f, 0.0f, btri[lane]};
                    if (intersect_triblock8_evex_hoisted(
                            blk,
                            _mm256_set1_ps(a_ox[lane]), _mm256_set1_ps(a_oy[lane]), _mm256_set1_ps(a_oz[lane]),
                            _mm256_set1_ps(a_dx[lane]), _mm256_set1_ps(a_dy[lane]), _mm256_set1_ps(a_dz[lane]),
                            abs_mask256, sign_mask256, v_eps256, v_zero256, v_one256, v_tmin_tri256,
                            _mm256_set1_ps(ch.t), _mm256_set1_ps(ch.t * 1.0001f), ch)) {
                        best_t   = _mm512_mask_blend_ps(cur.active_mask, best_t, _mm512_set1_ps(ch.t));
                        best_u   = _mm512_mask_blend_ps(cur.active_mask, best_u, _mm512_set1_ps(ch.u));
                        best_v   = _mm512_mask_blend_ps(cur.active_mask, best_v, _mm512_set1_ps(ch.v));
                        best_tri = _mm512_mask_blend_epi32(cur.active_mask, best_tri, _mm512_set1_epi32(static_cast<int>(ch.tri_id)));
                        max_best_t = _mm512_mask_reduce_max_ps(valid_lanes, best_t);
                    }
                } else if ((am_rem1 & (am_rem1 - 1u)) == 0u) {
                    const uint32_t l0 = zapt_ctz32(am);
                    const uint32_t l1 = zapt_ctz32(am_rem1);
                    alignas(64) float bt[16];
                    alignas(64) uint32_t btri[16];
                    _mm512_store_ps(bt, best_t);
                    _mm512_store_si512(btri, best_tri);
                    CompactHit h0{bt[l0], 0.0f, 0.0f, btri[l0]};
                    CompactHit h1{bt[l1], 0.0f, 0.0f, btri[l1]};
                    const uint32_t upd = intersect_triblock8_dual_zmm(blk, pkt, l0, l1, h0, h1);
                    if (upd != 0u) {
                        if ((upd & 1u) != 0u) {
                            const __mmask16 k0 = static_cast<__mmask16>(1u << l0);
                            best_t   = _mm512_mask_blend_ps(k0, best_t, _mm512_set1_ps(h0.t));
                            best_u   = _mm512_mask_blend_ps(k0, best_u, _mm512_set1_ps(h0.u));
                            best_v   = _mm512_mask_blend_ps(k0, best_v, _mm512_set1_ps(h0.v));
                            best_tri = _mm512_mask_blend_epi32(k0, best_tri, _mm512_set1_epi32(static_cast<int>(h0.tri_id)));
                        }
                        if ((upd & 2u) != 0u) {
                            const __mmask16 k1 = static_cast<__mmask16>(1u << l1);
                            best_t   = _mm512_mask_blend_ps(k1, best_t, _mm512_set1_ps(h1.t));
                            best_u   = _mm512_mask_blend_ps(k1, best_u, _mm512_set1_ps(h1.u));
                            best_v   = _mm512_mask_blend_ps(k1, best_v, _mm512_set1_ps(h1.v));
                            best_tri = _mm512_mask_blend_epi32(k1, best_tri, _mm512_set1_epi32(static_cast<int>(h1.tri_id)));
                        }
                        max_best_t = _mm512_mask_reduce_max_ps(valid_lanes, best_t);
                    }
                } else {
                    for (uint32_t k = 0u; k < 8u; ++k) {
                        const uint32_t tid = blk.tri_id[k];
                        if (tid == 0xFFFFFFFFu) {
                            break;
                        }
                        const __m512 e1x = _mm512_set1_ps(blk.e1x[k]);
                        const __m512 e1y = _mm512_set1_ps(blk.e1y[k]);
                        const __m512 e1z = _mm512_set1_ps(blk.e1z[k]);
                        const __m512 e2x = _mm512_set1_ps(blk.e2x[k]);
                        const __m512 e2y = _mm512_set1_ps(blk.e2y[k]);
                        const __m512 e2z = _mm512_set1_ps(blk.e2z[k]);

                        const __m512 px = _mm512_sub_ps(_mm512_mul_ps(dy, e2z), _mm512_mul_ps(dz, e2y));
                        const __m512 py = _mm512_sub_ps(_mm512_mul_ps(dz, e2x), _mm512_mul_ps(dx, e2z));
                        const __m512 pz = _mm512_sub_ps(_mm512_mul_ps(dx, e2y), _mm512_mul_ps(dy, e2x));
                        const __m512 det = _mm512_add_ps(_mm512_add_ps(_mm512_mul_ps(e1x, px), _mm512_mul_ps(e1y, py)), _mm512_mul_ps(e1z, pz));
                        const __m512i det_i = _mm512_castps_si512(det);
                        const __m512 ad = _mm512_castsi512_ps(_mm512_and_epi32(det_i, abs_mask_i));
                        const __mmask16 det_ok = _mm512_mask_cmp_ps_mask(cur.active_mask, ad, v_eps, _CMP_GE_OQ);
                        if (det_ok == 0u) continue;

                        const __m512i sdet_i = _mm512_and_epi32(det_i, sign_mask_i);
                        const __m512 tx = _mm512_sub_ps(ox, _mm512_set1_ps(blk.v0x[k]));
                        const __m512 ty = _mm512_sub_ps(oy, _mm512_set1_ps(blk.v0y[k]));
                        const __m512 tz = _mm512_sub_ps(oz, _mm512_set1_ps(blk.v0z[k]));
                        const __m512 u_num = _mm512_add_ps(_mm512_add_ps(_mm512_mul_ps(tx, px), _mm512_mul_ps(ty, py)), _mm512_mul_ps(tz, pz));
                        const __m512 su = _mm512_castsi512_ps(_mm512_xor_epi32(_mm512_castps_si512(u_num), sdet_i));
                        __mmask16 valid = _mm512_mask_cmp_ps_mask(det_ok, su, v_zero, _CMP_GE_OQ);
                        valid = _mm512_mask_cmp_ps_mask(valid, su, ad, _CMP_LE_OQ);
                        if (valid == 0u) continue;

                        const __m512 qx = _mm512_sub_ps(_mm512_mul_ps(ty, e1z), _mm512_mul_ps(tz, e1y));
                        const __m512 qy = _mm512_sub_ps(_mm512_mul_ps(tz, e1x), _mm512_mul_ps(tx, e1z));
                        const __m512 qz = _mm512_sub_ps(_mm512_mul_ps(tx, e1y), _mm512_mul_ps(ty, e1x));
                        const __m512 v_num = _mm512_add_ps(_mm512_add_ps(_mm512_mul_ps(dx, qx), _mm512_mul_ps(dy, qy)), _mm512_mul_ps(dz, qz));
                        const __m512 sv = _mm512_castsi512_ps(_mm512_xor_epi32(_mm512_castps_si512(v_num), sdet_i));
                        valid = _mm512_mask_cmp_ps_mask(valid, sv, v_zero, _CMP_GE_OQ);
                        valid = _mm512_mask_cmp_ps_mask(valid, _mm512_add_ps(su, sv), ad, _CMP_LE_OQ);
                        if (valid == 0u) continue;

                        const __m512 t_num = _mm512_add_ps(_mm512_add_ps(_mm512_mul_ps(e2x, qx), _mm512_mul_ps(e2y, qy)), _mm512_mul_ps(e2z, qz));
                        const __m512 st = _mm512_castsi512_ps(_mm512_xor_epi32(_mm512_castps_si512(t_num), sdet_i));
                        valid = _mm512_mask_cmp_ps_mask(valid, st, v_zero, _CMP_GE_OQ);
                        if (valid == 0u) continue;

                        const __m512 safe_det = _mm512_mask_blend_ps(valid, v_one, det);
                        const __m512 inv_det = _mm512_div_ps(v_one, safe_det);
                        const __m512 t = _mm512_mul_ps(t_num, inv_det);
                        const __mmask16 t_ge = _mm512_mask_cmp_ps_mask(valid, t, v_tmin_tri, _CMP_GE_OQ);
                        if (t_ge == 0u) continue;

                        const __m512i v_tid = _mm512_set1_epi32(static_cast<int>(tid));
                        const __mmask16 lt_t = _mm512_mask_cmp_ps_mask(t_ge, t, best_t, _CMP_LT_OQ);
                        const __mmask16 eq_t = _mm512_mask_cmp_ps_mask(t_ge, t, best_t, _CMP_EQ_OQ);
                        const __mmask16 tie_win = (eq_t != 0u)
                            ? _mm512_mask_cmp_epu32_mask(eq_t, v_tid, best_tri, _MM_CMPINT_LT)
                            : static_cast<__mmask16>(0u);
                        const __mmask16 better = static_cast<__mmask16>(lt_t | tie_win);
                        if (better != 0u) {
                            const __m512 u = _mm512_mul_ps(u_num, inv_det);
                            const __m512 v = _mm512_mul_ps(v_num, inv_det);
                            best_t = _mm512_mask_blend_ps(better, best_t, t);
                            best_u = _mm512_mask_blend_ps(better, best_u, u);
                            best_v = _mm512_mask_blend_ps(better, best_v, v);
                            best_tri = _mm512_mask_blend_epi32(better, best_tri, v_tid);
                            max_best_t = _mm512_mask_reduce_max_ps(valid_lanes, best_t);
                        }
                    }
                }
            } else {
                const QBvh8Node& node = accel.qbvh8[cur.ref];
                const float sx = exp2_i8_avx512(node.ex);
                const float sy = exp2_i8_avx512(node.ey);
                const float sz = exp2_i8_avx512(node.ez);

                // Conservative non-shared-origin 8-wide EVEX octant frustum pre-cull
                const __m256 bxn = _mm256_add_ps(_mm256_set1_ps(node.ox), _mm256_mul_ps(_mm256_set1_ps(sx), load_u16x8_to_f32_evex(node.qx[fx_neg])));
                const __m256 bxf = _mm256_add_ps(_mm256_set1_ps(node.ox), _mm256_mul_ps(_mm256_set1_ps(sx), load_u16x8_to_f32_evex(node.qx[fx_pos])));
                const __m256 dnx = _mm256_sub_ps(bxn, _mm256_set1_ps(ox_nb));
                const __m256 dfx = _mm256_sub_ps(bxf, _mm256_set1_ps(ox_fb));
                __m256 tmin = _mm256_min_ps(_mm256_mul_ps(dnx, _mm256_set1_ps(ix_lo)), _mm256_mul_ps(dnx, _mm256_set1_ps(ix_hi)));
                __m256 tmax = _mm256_max_ps(_mm256_mul_ps(dfx, _mm256_set1_ps(ix_lo)), _mm256_mul_ps(dfx, _mm256_set1_ps(ix_hi)));

                const __m256 byn = _mm256_add_ps(_mm256_set1_ps(node.oy), _mm256_mul_ps(_mm256_set1_ps(sy), load_u16x8_to_f32_evex(node.qy[fy_neg])));
                const __m256 byf = _mm256_add_ps(_mm256_set1_ps(node.oy), _mm256_mul_ps(_mm256_set1_ps(sy), load_u16x8_to_f32_evex(node.qy[fy_pos])));
                const __m256 dny = _mm256_sub_ps(byn, _mm256_set1_ps(oy_nb));
                const __m256 dfy = _mm256_sub_ps(byf, _mm256_set1_ps(oy_fb));
                tmin = _mm256_max_ps(tmin, _mm256_min_ps(_mm256_mul_ps(dny, _mm256_set1_ps(iy_lo)), _mm256_mul_ps(dny, _mm256_set1_ps(iy_hi))));
                tmax = _mm256_min_ps(tmax, _mm256_max_ps(_mm256_mul_ps(dfy, _mm256_set1_ps(iy_lo)), _mm256_mul_ps(dfy, _mm256_set1_ps(iy_hi))));

                const __m256 bzn = _mm256_add_ps(_mm256_set1_ps(node.oz), _mm256_mul_ps(_mm256_set1_ps(sz), load_u16x8_to_f32_evex(node.qz[fz_neg])));
                const __m256 bzf = _mm256_add_ps(_mm256_set1_ps(node.oz), _mm256_mul_ps(_mm256_set1_ps(sz), load_u16x8_to_f32_evex(node.qz[fz_pos])));
                const __m256 dnz = _mm256_sub_ps(bzn, _mm256_set1_ps(oz_nb));
                const __m256 dfz = _mm256_sub_ps(bzf, _mm256_set1_ps(oz_fb));
                tmin = _mm256_max_ps(tmin, _mm256_min_ps(_mm256_mul_ps(dnz, _mm256_set1_ps(iz_lo)), _mm256_mul_ps(dnz, _mm256_set1_ps(iz_hi))));
                tmax = _mm256_min_ps(tmax, _mm256_max_ps(_mm256_mul_ps(dfz, _mm256_set1_ps(iz_lo)), _mm256_mul_ps(dfz, _mm256_set1_ps(iz_hi))));

                // Conservative 1-ULP guard on frustum bounds so exact per-ray slab test never loses a grazing hit
                const __m256 tmin_safe = _mm256_sub_ps(tmin, v_f_lo_pad);
                const __m256 tmax_safe = _mm256_add_ps(tmax, v_f_lo_pad);
                const __m256 tmin_c = _mm256_max_ps(tmin_safe, v_tnear256);
                const __mmask8 m1 = _mm256_mask_cmp_ps_mask(static_cast<__mmask8>(node.valid_mask), tmax_safe, tmin_c, _CMP_GE_OQ);
                uint32_t c_mask = static_cast<uint32_t>(_mm256_mask_cmp_ps_mask(m1, tmin_safe, _mm256_set1_ps(max_best_t), _CMP_LT_OQ));

                if (c_mask != 0u) {
                    alignas(32) float f_tmins[8], arr_bxn[8], arr_bxf[8], arr_byn[8], arr_byf[8], arr_bzn[8], arr_bzf[8];
                    _mm256_store_ps(f_tmins, tmin_safe);
                    _mm256_store_ps(arr_bxn, bxn); _mm256_store_ps(arr_bxf, bxf);
                    _mm256_store_ps(arr_byn, byn); _mm256_store_ps(arr_byf, byf);
                    _mm256_store_ps(arr_bzn, bzn); _mm256_store_ps(arr_bzf, bzf);

                    PktStackItem16 hits[8]{};
                    uint32_t n_hits = 0u;
                    while (c_mask != 0u) {
                        const uint32_t c = zapt_ctz32(c_mask);
                        c_mask &= c_mask - 1u;
                        __m512 tmin_v{};
                        const __mmask16 m = intersect_aabb_pkt16_octant_avx512(
                            arr_bxn[c], arr_bxf[c], arr_byn[c], arr_byf[c], arr_bzn[c], arr_bzf[c],
                            ox, oy, oz, ix, iy, iz, best_t, v_tnear512, cur.active_mask, tmin_v);
                        if (m != 0u) {
                            alignas(64) float t_arr[16];
                            _mm512_store_ps(t_arr, tmin_v);
                            const uint32_t first_lane = zapt_ctz32(static_cast<uint32_t>(m));
                            const PktStackItem16 cand{decode_child8(node, c), m, t_arr[first_lane], f_tmins[c]};
                            uint32_t pos = n_hits++;
                            while (pos > 0u && hits[pos - 1u].sort_tmin < cand.sort_tmin) {
                                hits[pos] = hits[pos - 1u];
                                --pos;
                            }
                            hits[pos] = cand;
                        }
                    }
                    if (n_hits > 0u) {
                        for (uint32_t i = 0u; i + 1u < n_hits; ++i) {
                            if (sp < 256u) stack[sp++] = hits[i];
                        }
                        cur = hits[n_hits - 1u];
                        continue;
                    }
                }
            }
        }
        if (sp == 0u) {
            break;
        }
        cur = stack[--sp];
    }

    alignas(64) float out_t[16], out_u[16], out_v[16];
    alignas(64) uint32_t out_tri[16];
    _mm512_store_ps(out_t, best_t);
    _mm512_store_ps(out_u, best_u);
    _mm512_store_ps(out_v, best_v);
    _mm512_store_si512(out_tri, best_tri);
    for (uint32_t k = 0u; k < count; ++k) {
        if (out_tri[k] != 0xFFFFFFFFu) {
            out_hits[k].t = out_t[k];
            out_hits[k].u = out_u[k];
            out_hits[k].v = out_v[k];
            out_hits[k].tri_id = out_tri[k];
        }
    }
}

// ============================================================================
// V1.27X Polish: 16-Wide ZMM Vectorized BSDF Batch Shader (0-ULP Bit-Exact)
// - Integer-port scalar PodPcg32 (zero STLF stalls, zero ZMM port contention)
// - Direct 64B-aligned ColdShade normal staging (zero Port-5 shuffle bottleneck)
// - Lazy UV gather (zero UV stack work on untextured hits)
// - Exact short-circuit RNG consumption on Glass TIR
// - Native __mmask16 predicate blending + vectorized make_ray (safe_inv16)
// ============================================================================
struct Avx512ShadeIn16 {
    alignas(64) float ox[16], oy[16], oz[16];
    alignas(64) float dx[16], dy[16], dz[16];
    alignas(64) float tpx[16], tpy[16], tpz[16];
    alignas(64) float ht[16], hu[16], hv[16];
    uint32_t tri_id[16];
    uint8_t src_slot[16];
    uint32_t count;
};

struct Avx512ShadeOut16 {
    alignas(64) float nox[16], noy[16], noz[16];
    alignas(64) float ndx[16], ndy[16], ndz[16];
    alignas(64) float nix[16], niy[16], niz[16];
    alignas(64) float tpx[16], tpy[16], tpz[16];
    uint32_t alive_mask; // bit k == 1 -> lane k survived (non-emissive)
};

inline void avx512_shade_batch16(
    const BucketTaskPod& task,
    const Avx512ShadeIn16& in,
    PodPcg32* rngs_by_slot,
    PodVec3* tile_accum,
    Avx512ShadeOut16& out) {
    const uint32_t n = in.count;
    out.alive_mask = 0u;
    if (n == 0u) return;

    alignas(64) float n0x[16]{}, n0y[16]{}, n0z[16]{};
    alignas(64) float n1x[16]{}, n1y[16]{}, n1z[16]{};
    alignas(64) float n2x[16]{}, n2y[16]{}, n2z[16]{};
    alignas(64) float bcx[16]{}, bcy[16]{}, bcz[16]{};
    alignas(64) float rough[16]{}, ior_a[16]{};
    alignas(64) float r1_a[16]{}, r2_a[16]{};
    int32_t tex_id[16]{};
    uint32_t m_matte = 0u, m_metal = 0u, m_glass = 0u, m_emit = 0u, m_tex = 0u;

    for (uint32_t k = 0u; k < n; ++k) {
        if (k + 1u < n) {
            _mm_prefetch(reinterpret_cast<const char*>(&task.cold_shade[in.tri_id[k + 1u]]), _MM_HINT_T0);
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

    const uint32_t full_mask = (n >= 16u) ? 0xFFFFu : ((1u << n) - 1u);
    const uint32_t alive_mask = full_mask & ~m_emit;
    out.alive_mask = alive_mask;
    if (alive_mask == 0u) return;

    // Pad unused lanes with safe non-zero values so ZMM sqrt/div never hits NaN/denormals
    for (uint32_t k = n; k < 16u; ++k) {
        n0y[k] = 1.0f;
        ior_a[k] = 1.5f;
        rough[k] = 0.2f;
    }

    const __m512 v_one = _mm512_set1_ps(1.0f);
    const __m512 v_zero = _mm512_setzero_ps();
    const __m512i sign_mask_i = _mm512_set1_epi32(static_cast<int>(0x80000000u));
    const __m512 v_eps_off = _mm512_set1_ps(0.0005f);

    const __m512 hu = _mm512_load_ps(in.hu);
    const __m512 hv = _mm512_load_ps(in.hv);
    const __m512 hw = _mm512_sub_ps(_mm512_sub_ps(v_one, hu), hv);

    // 16-wide interpolated normal & front-face normal
    const __m512 inx = _mm512_add_ps(_mm512_add_ps(_mm512_mul_ps(_mm512_load_ps(n0x), hw), _mm512_mul_ps(_mm512_load_ps(n1x), hu)), _mm512_mul_ps(_mm512_load_ps(n2x), hv));
    const __m512 iny = _mm512_add_ps(_mm512_add_ps(_mm512_mul_ps(_mm512_load_ps(n0y), hw), _mm512_mul_ps(_mm512_load_ps(n1y), hu)), _mm512_mul_ps(_mm512_load_ps(n2y), hv));
    const __m512 inz = _mm512_add_ps(_mm512_add_ps(_mm512_mul_ps(_mm512_load_ps(n0z), hw), _mm512_mul_ps(_mm512_load_ps(n1z), hu)), _mm512_mul_ps(_mm512_load_ps(n2z), hv));
    __m512 nx{}, ny{}, nz{};
    avx512_normalize16(inx, iny, inz, nx, ny, nz);

    const __m512 rdx = _mm512_load_ps(in.dx);
    const __m512 rdy = _mm512_load_ps(in.dy);
    const __m512 rdz = _mm512_load_ps(in.dz);
    const __mmask16 front_face = _mm512_cmp_ps_mask(avx512_dot16(rdx, rdy, rdz, nx, ny, nz), v_zero, _CMP_LT_OQ);
    const __m512 neg_nx = _mm512_castsi512_ps(_mm512_xor_epi32(_mm512_castps_si512(nx), sign_mask_i));
    const __m512 neg_ny = _mm512_castsi512_ps(_mm512_xor_epi32(_mm512_castps_si512(ny), sign_mask_i));
    const __m512 neg_nz = _mm512_castsi512_ps(_mm512_xor_epi32(_mm512_castps_si512(nz), sign_mask_i));
    const __m512 ffnx = _mm512_mask_blend_ps(front_face, neg_nx, nx);
    const __m512 ffny = _mm512_mask_blend_ps(front_face, neg_ny, ny);
    const __m512 ffnz = _mm512_mask_blend_ps(front_face, neg_nz, nz);

    const __m512 ht = _mm512_load_ps(in.ht);
    const __m512 hpx = _mm512_add_ps(_mm512_load_ps(in.ox), _mm512_mul_ps(rdx, ht));
    const __m512 hpy = _mm512_add_ps(_mm512_load_ps(in.oy), _mm512_mul_ps(rdy, ht));
    const __m512 hpz = _mm512_add_ps(_mm512_load_ps(in.oz), _mm512_mul_ps(rdz, ht));

    // Lazy texture UV gather & sampling (zero UV stack work on untextured hits)
    if (m_tex != 0u) {
        alignas(64) float u0a[16]{}, u1a[16]{}, u2a[16]{};
        alignas(64) float v0a[16]{}, v1a[16]{}, v2a[16]{};
        uint32_t tm = m_tex;
        while (tm != 0u) {
            const uint32_t k = zapt_ctz32(tm);
            tm &= tm - 1u;
            const ColdShade& cs = task.cold_shade[in.tri_id[k]];
            u0a[k] = cs.u0; u1a[k] = cs.u1; u2a[k] = cs.u2;
            v0a[k] = cs.v0_uv; v1a[k] = cs.v1_uv; v2a[k] = cs.v2_uv;
        }
        const __m512 tu = _mm512_add_ps(_mm512_add_ps(_mm512_mul_ps(_mm512_load_ps(u0a), hw), _mm512_mul_ps(_mm512_load_ps(u1a), hu)), _mm512_mul_ps(_mm512_load_ps(u2a), hv));
        const __m512 tv = _mm512_add_ps(_mm512_add_ps(_mm512_mul_ps(_mm512_load_ps(v0a), hw), _mm512_mul_ps(_mm512_load_ps(v1a), hu)), _mm512_mul_ps(_mm512_load_ps(v2a), hv));
        const __m512 fu = _mm512_sub_ps(tu, _mm512_roundscale_ps(tu, _MM_FROUND_TO_NEG_INF | _MM_FROUND_NO_EXC));
        const __m512 fv = _mm512_sub_ps(tv, _mm512_roundscale_ps(tv, _MM_FROUND_TO_NEG_INF | _MM_FROUND_NO_EXC));
        alignas(64) float fu_a[16], fv_a[16];
        _mm512_store_ps(fu_a, fu);
        _mm512_store_ps(fv_a, fv);
        constexpr float inv255 = 1.0f / 255.0f;
        tm = m_tex;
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

    const __m512 v_bcx = _mm512_load_ps(bcx);
    const __m512 v_bcy = _mm512_load_ps(bcy);
    const __m512 v_bcz = _mm512_load_ps(bcz);
    const __m512 tpx_in = _mm512_load_ps(in.tpx);
    const __m512 tpy_in = _mm512_load_ps(in.tpy);
    const __m512 tpz_in = _mm512_load_ps(in.tpz);

    __m512 out_ox = _mm512_add_ps(hpx, _mm512_mul_ps(ffnx, v_eps_off));
    __m512 out_oy = _mm512_add_ps(hpy, _mm512_mul_ps(ffny, v_eps_off));
    __m512 out_oz = _mm512_add_ps(hpz, _mm512_mul_ps(ffnz, v_eps_off));
    __m512 out_dx = v_zero;
    __m512 out_dy = v_one;
    __m512 out_dz = v_zero;
    __m512 out_tpx = _mm512_mul_ps(tpx_in, v_bcx);
    __m512 out_tpy = _mm512_mul_ps(tpy_in, v_bcy);
    __m512 out_tpz = _mm512_mul_ps(tpz_in, v_bcz);

    // Shared 16-wide ZMM ONB + det_sincos16_vec for all Matte and/or MetalGGX lanes
    if ((m_matte | m_metal) != 0u) {
        __m512 tx{}, ty{}, tz{}, bx{}, by{}, bz{};
        avx512_build_onb16(ffnx, ffny, ffnz, tx, ty, tz, bx, by, bz);
        __m512 sp{}, cp{};
        avx512_det_sincos16_vec(_mm512_mul_ps(_mm512_set1_ps(kPodTwoPi), _mm512_load_ps(r1_a)), sp, cp);
        const __m512 r2 = _mm512_load_ps(r2_a);

        if (m_matte != 0u) {
            const __m512 r = _mm512_sqrt_ps(r2);
            const __m512 z = _mm512_sqrt_ps(_mm512_max_ps(v_zero, _mm512_sub_ps(v_one, r2)));
            const __m512 rcp = _mm512_mul_ps(r, cp);
            const __m512 rsp = _mm512_mul_ps(r, sp);
            const __m512 mdx = _mm512_add_ps(_mm512_add_ps(_mm512_mul_ps(tx, rcp), _mm512_mul_ps(bx, rsp)), _mm512_mul_ps(ffnx, z));
            const __m512 mdy = _mm512_add_ps(_mm512_add_ps(_mm512_mul_ps(ty, rcp), _mm512_mul_ps(by, rsp)), _mm512_mul_ps(ffny, z));
            const __m512 mdz = _mm512_add_ps(_mm512_add_ps(_mm512_mul_ps(tz, rcp), _mm512_mul_ps(bz, rsp)), _mm512_mul_ps(ffnz, z));
            avx512_normalize16(mdx, mdy, mdz, out_dx, out_dy, out_dz);
        }

        if (m_metal != 0u) {
            const __m512 vr = _mm512_load_ps(rough);
            const __m512 alpha = _mm512_max_ps(_mm512_set1_ps(0.02f), _mm512_mul_ps(vr, vr));
            const __m512 a2m1 = _mm512_sub_ps(_mm512_mul_ps(alpha, alpha), v_one);
            const __m512 denom = _mm512_add_ps(v_one, _mm512_mul_ps(a2m1, r2));
            const __m512 cos_t = _mm512_sqrt_ps(_mm512_div_ps(_mm512_sub_ps(v_one, r2), denom));
            const __m512 sin_t = _mm512_sqrt_ps(_mm512_max_ps(v_zero, _mm512_sub_ps(v_one, _mm512_mul_ps(cos_t, cos_t))));
            const __m512 scp = _mm512_mul_ps(sin_t, cp);
            const __m512 ssp = _mm512_mul_ps(sin_t, sp);
            const __m512 rhx = _mm512_add_ps(_mm512_add_ps(_mm512_mul_ps(tx, scp), _mm512_mul_ps(bx, ssp)), _mm512_mul_ps(ffnx, cos_t));
            const __m512 rhy = _mm512_add_ps(_mm512_add_ps(_mm512_mul_ps(ty, scp), _mm512_mul_ps(by, ssp)), _mm512_mul_ps(ffny, cos_t));
            const __m512 rhz = _mm512_add_ps(_mm512_add_ps(_mm512_mul_ps(tz, scp), _mm512_mul_ps(bz, ssp)), _mm512_mul_ps(ffnz, cos_t));
            __m512 hx{}, hy{}, hz{};
            avx512_normalize16(rhx, rhy, rhz, hx, hy, hz);
            __m512 rx{}, ry{}, rz{}, ndx{}, ndy{}, ndz{};
            avx512_reflect16(rdx, rdy, rdz, hx, hy, hz, rx, ry, rz);
            avx512_normalize16(rx, ry, rz, ndx, ndy, ndz);
            const __mmask16 k_metal = static_cast<__mmask16>(m_metal);
            const __mmask16 below = _mm512_mask_cmp_ps_mask(k_metal, avx512_dot16(ndx, ndy, ndz, ffnx, ffny, ffnz), v_zero, _CMP_LE_OQ);
            if (below != 0u) {
                __m512 fx{}, fy{}, fz{}, fdx{}, fdy{}, fdz{};
                avx512_reflect16(rdx, rdy, rdz, ffnx, ffny, ffnz, fx, fy, fz);
                avx512_normalize16(fx, fy, fz, fdx, fdy, fdz);
                ndx = _mm512_mask_blend_ps(below, ndx, fdx);
                ndy = _mm512_mask_blend_ps(below, ndy, fdy);
                ndz = _mm512_mask_blend_ps(below, ndz, fdz);
            }
            if (m_matte == 0u) {
                out_dx = ndx; out_dy = ndy; out_dz = ndz;
            } else {
                out_dx = _mm512_mask_blend_ps(k_metal, out_dx, ndx);
                out_dy = _mm512_mask_blend_ps(k_metal, out_dy, ndy);
                out_dz = _mm512_mask_blend_ps(k_metal, out_dz, ndz);
            }
        }
    }

    // 16-wide Glass (Dielectric Fresnel + TIR with exact short-circuit RNG)
    if (m_glass != 0u) {
        const __m512 v_ior = _mm512_load_ps(ior_a);
        const __m512 ratio = _mm512_mask_blend_ps(front_face, v_ior, _mm512_div_ps(v_one, v_ior));
        const __m512 nrdx = _mm512_castsi512_ps(_mm512_xor_epi32(_mm512_castps_si512(rdx), sign_mask_i));
        const __m512 nrdy = _mm512_castsi512_ps(_mm512_xor_epi32(_mm512_castps_si512(rdy), sign_mask_i));
        const __m512 nrdz = _mm512_castsi512_ps(_mm512_xor_epi32(_mm512_castps_si512(rdz), sign_mask_i));
        const __m512 cos_t = _mm512_min_ps(avx512_dot16(nrdx, nrdy, nrdz, ffnx, ffny, ffnz), v_one);
        const __m512 sin_t = _mm512_sqrt_ps(_mm512_max_ps(v_zero, _mm512_sub_ps(v_one, _mm512_mul_ps(cos_t, cos_t))));
        const __mmask16 tir = _mm512_mask_cmp_ps_mask(static_cast<__mmask16>(m_glass), _mm512_mul_ps(ratio, sin_t), v_one, _CMP_GT_OQ);
        const __m512 fres = avx512_schlick_fresnel16(cos_t, v_ior);

        const uint32_t tir_bits = static_cast<uint32_t>(tir);
        alignas(64) float fres_a[16];
        _mm512_store_ps(fres_a, fres);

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
            __m512 rx{}, ry{}, rz{}, gdx{}, gdy{}, gdz{};
            avx512_reflect16(rdx, rdy, rdz, ffnx, ffny, ffnz, rx, ry, rz);
            avx512_normalize16(rx, ry, rz, gdx, gdy, gdz);
            const __mmask16 k_refl = static_cast<__mmask16>(g_refl_mask);
            out_dx  = _mm512_mask_blend_ps(k_refl, out_dx,  gdx);
            out_dy  = _mm512_mask_blend_ps(k_refl, out_dy,  gdy);
            out_dz  = _mm512_mask_blend_ps(k_refl, out_dz,  gdz);
            out_tpx = _mm512_mask_blend_ps(k_refl, out_tpx, tpx_in);
            out_tpy = _mm512_mask_blend_ps(k_refl, out_tpy, tpy_in);
            out_tpz = _mm512_mask_blend_ps(k_refl, out_tpz, tpz_in);
        }
        if (g_refr_mask != 0u) {
            __m512 gdx{}, gdy{}, gdz{};
            avx512_refract16(rdx, rdy, rdz, ffnx, ffny, ffnz, ratio, gdx, gdy, gdz);
            const __mmask16 k_refr = static_cast<__mmask16>(g_refr_mask);
            out_dx = _mm512_mask_blend_ps(k_refr, out_dx, gdx);
            out_dy = _mm512_mask_blend_ps(k_refr, out_dy, gdy);
            out_dz = _mm512_mask_blend_ps(k_refr, out_dz, gdz);
            out_ox = _mm512_mask_blend_ps(k_refr, out_ox, _mm512_sub_ps(hpx, _mm512_mul_ps(ffnx, v_eps_off)));
            out_oy = _mm512_mask_blend_ps(k_refr, out_oy, _mm512_sub_ps(hpy, _mm512_mul_ps(ffny, v_eps_off)));
            out_oz = _mm512_mask_blend_ps(k_refr, out_oz, _mm512_sub_ps(hpz, _mm512_mul_ps(ffnz, v_eps_off)));
        }
    }

    // Exact pod_make_ray normalization + safe_inv16 in 1 ZMM pass (0-ULP bit-exact)
    __m512 fdx{}, fdy{}, fdz{};
    avx512_normalize16(out_dx, out_dy, out_dz, fdx, fdy, fdz);
    _mm512_store_ps(out.nox, out_ox);
    _mm512_store_ps(out.noy, out_oy);
    _mm512_store_ps(out.noz, out_oz);
    _mm512_store_ps(out.ndx, fdx);
    _mm512_store_ps(out.ndy, fdy);
    _mm512_store_ps(out.ndz, fdz);
    _mm512_store_ps(out.nix, avx512_safe_inv16(fdx));
    _mm512_store_ps(out.niy, avx512_safe_inv16(fdy));
    _mm512_store_ps(out.niz, avx512_safe_inv16(fdz));
    _mm512_store_ps(out.tpx, out_tpx);
    _mm512_store_ps(out.tpy, out_tpy);
    _mm512_store_ps(out.tpz, out_tpz);
}

} // namespace

bool render_bucket_avx512(const BucketTaskPod& task) {
    const uint32_t w = task.img_w;
    const uint32_t bw = task.x1 - task.x0;
    const uint32_t spp = task.spp;
    const uint32_t max_bounces = task.max_bounces;

    // Compact 64B-aligned active-ray SoA buffer (zero-copy pointer-swapped across bounces)
    struct alignas(64) ActiveRays16 {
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
            alignas(64) float lane_px_f[16]{};
            alignas(64) float lane_py_f[16]{};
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

            // Hoist per-tile scratch buffers out of the spp loop (zero per-sample rep stosq storms)
            PacketRay16 pkt{};
            PacketRay16 spkt{};
            PodPcg32 rngs[16];
            alignas(64) float jx_f[16]{};
            alignas(64) float jy_f[16]{};
            CompactHit hits[16];
            CompactHit sh[16];
            Avx512ShadeIn16 sh_in{};
            Avx512ShadeOut16 sh_out;
            ActiveRays16 buf_a;
            ActiveRays16 buf_b;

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

                // Bounce 0: 1 single 512-bit ZMM pass for primary raygen + 16-wide ZMM packet traversal
                generate_primary_packet_avx512(task.cam, lane_px_f, lane_py_f, jx_f, jy_f, pkt);

                intersect_packet_avx512(task.accel, pkt, hits);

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

                // Bounce 0 Shading: ALL <= 16 hits shaded in ONE single 512-bit ZMM pass
                sh_in.count = 0u;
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
                }

                avx512_shade_batch16(task, sh_in, rngs, tile_accum, sh_out);

                // Compact surviving Bounce-1 rays into ActiveRays16 + octant bins (0..7)
                buf_a.count = 0u;
                buf_b.count = 0u;
                ActiveRays16* cur = &buf_a;
                ActiveRays16* nxt = &buf_b;
                uint8_t oct_bins[8][16];
                uint8_t oct_cnt[8]{};

                uint32_t am = sh_out.alive_mask;
                while (am != 0u) {
                    const uint32_t j = zapt_ctz32(am);
                    am &= am - 1u;
                    const uint32_t d = cur->count++;
                    cur->ox[d] = sh_out.nox[j];  cur->oy[d] = sh_out.noy[j];  cur->oz[d] = sh_out.noz[j];
                    cur->dx[d] = sh_out.ndx[j];  cur->dy[d] = sh_out.ndy[j];  cur->dz[d] = sh_out.ndz[j];
                    cur->ix[d] = sh_out.nix[j];  cur->iy[d] = sh_out.niy[j];  cur->iz[d] = sh_out.niz[j];
                    cur->tpx[d] = sh_out.tpx[j]; cur->tpy[d] = sh_out.tpy[j]; cur->tpz[d] = sh_out.tpz[j];
                    cur->px_lane[d] = sh_in.src_slot[j];
                    const uint32_t oct =
                        ((cur->ix[d] < 0.0f) ? 1u : 0u) |
                        ((cur->iy[d] < 0.0f) ? 2u : 0u) |
                        ((cur->iz[d] < 0.0f) ? 4u : 0u);
                    oct_bins[oct][oct_cnt[oct]++] = static_cast<uint8_t>(d);
                }

                if (cur->count == 0u) {
                    continue;
                }

                // Bounces 1..max_bounces-1:
                //   - Bounce 1 uses Coherent Same-Octant 512-bit ZMM packets (>=4 tight rays) +
                //     cross-octant 2-way ping-pong 32-YMM EVEX fallback for scattered rays
                //   - Bounces 2..N-1 use 2-way ping-pong 32-YMM EVEX traversal (2x MLP in 1 thread)
                //   - Shading for >=3 active rays executes ALL hits in ONE 16-wide ZMM BSDF pass
                //   - Tail fast path (1 straggler) finishes in registers; final bounce skips non-emissive BSDF
                for (uint32_t bounce = 1u; bounce < max_bounces && cur->count > 0u; ++bounce) {
                    const uint32_t n_act = cur->count;

                    if (bounce > 1u && n_act == 1u) {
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
                            intersect_single_qbvh8_avx512(task.accel, pod_to_single_ray(ray), hit);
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
                            if (!avx512_shade_hit_common(task, ray, hit, false, 0.0f, 0.0f, 0.0f,
                                                         tp, rng, emission, next_ray)) {
                                tile_accum[lane] = pv_add(tile_accum[lane], emission);
                                break;
                            }
                            ray = next_ray;
                        }
                        break;
                    }

                    // Traversal stage
                    if (bounce == 1u) {
                        uint8_t fb_idx[16];
                        uint32_t fb_cnt = 0u;
                        for (uint32_t oct = 0u; oct < 8u; ++oct) {
                            const uint32_t cnt = oct_cnt[oct];
                            if (cnt == 0u) continue;
                            bool used_packet = false;
                            if (cnt >= 4u) {
                                const uint32_t i0 = oct_bins[oct][0];
                                float ox_lo = cur->ox[i0], ox_hi = cur->ox[i0];
                                float oy_lo = cur->oy[i0], oy_hi = cur->oy[i0];
                                float oz_lo = cur->oz[i0], oz_hi = cur->oz[i0];
                                float dx_lo = cur->dx[i0], dx_hi = cur->dx[i0];
                                float dy_lo = cur->dy[i0], dy_hi = cur->dy[i0];
                                float dz_lo = cur->dz[i0], dz_hi = cur->dz[i0];
                                float ix_lo = cur->ix[i0], ix_hi = cur->ix[i0];
                                float iy_lo = cur->iy[i0], iy_hi = cur->iy[i0];
                                float iz_lo = cur->iz[i0], iz_hi = cur->iz[i0];
                                for (uint32_t j = 1u; j < cnt; ++j) {
                                    const uint32_t ii = oct_bins[oct][j];
                                    if (cur->ox[ii] < ox_lo) ox_lo = cur->ox[ii];
                                    if (cur->ox[ii] > ox_hi) ox_hi = cur->ox[ii];
                                    if (cur->oy[ii] < oy_lo) oy_lo = cur->oy[ii];
                                    if (cur->oy[ii] > oy_hi) oy_hi = cur->oy[ii];
                                    if (cur->oz[ii] < oz_lo) oz_lo = cur->oz[ii];
                                    if (cur->oz[ii] > oz_hi) oz_hi = cur->oz[ii];
                                    if (cur->dx[ii] < dx_lo) dx_lo = cur->dx[ii];
                                    if (cur->dx[ii] > dx_hi) dx_hi = cur->dx[ii];
                                    if (cur->dy[ii] < dy_lo) dy_lo = cur->dy[ii];
                                    if (cur->dy[ii] > dy_hi) dy_hi = cur->dy[ii];
                                    if (cur->dz[ii] < dz_lo) dz_lo = cur->dz[ii];
                                    if (cur->dz[ii] > dz_hi) dz_hi = cur->dz[ii];
                                    if (cur->ix[ii] < ix_lo) ix_lo = cur->ix[ii];
                                    if (cur->ix[ii] > ix_hi) ix_hi = cur->ix[ii];
                                    if (cur->iy[ii] < iy_lo) iy_lo = cur->iy[ii];
                                    if (cur->iy[ii] > iy_hi) iy_hi = cur->iy[ii];
                                    if (cur->iz[ii] < iz_lo) iz_lo = cur->iz[ii];
                                    if (cur->iz[ii] > iz_hi) iz_hi = cur->iz[ii];
                                }
                                const float o_ext = pod_maxf(ox_hi - ox_lo, pod_maxf(oy_hi - oy_lo, oz_hi - oz_lo));
                                const float d_ext = pod_maxf(dx_hi - dx_lo, pod_maxf(dy_hi - dy_lo, dz_hi - dz_lo));
                                if (o_ext <= 1.25f && d_ext <= 0.85f) {
                                    spkt.count = cnt;
                                    for (uint32_t j = 0u; j < cnt; ++j) {
                                        const uint32_t ii = oct_bins[oct][j];
                                        spkt.ox[j] = cur->ox[ii]; spkt.oy[j] = cur->oy[ii]; spkt.oz[j] = cur->oz[ii];
                                        spkt.dx[j] = cur->dx[ii]; spkt.dy[j] = cur->dy[ii]; spkt.dz[j] = cur->dz[ii];
                                        spkt.ix[j] = cur->ix[ii]; spkt.iy[j] = cur->iy[ii]; spkt.iz[j] = cur->iz[ii];
                                    }
                                    intersect_packet_secondary_avx512(
                                        task.accel, spkt, oct,
                                        ox_lo, ox_hi, oy_lo, oy_hi, oz_lo, oz_hi,
                                        ix_lo, ix_hi, iy_lo, iy_hi, iz_lo, iz_hi, sh);
                                    for (uint32_t j = 0u; j < cnt; ++j) {
                                        hits[oct_bins[oct][j]] = sh[j];
                                    }
                                    used_packet = true;
                                }
                            }
                            if (!used_packet) {
                                for (uint32_t j = 0u; j < cnt; ++j) {
                                    fb_idx[fb_cnt++] = oct_bins[oct][j];
                                }
                            }
                        }
                        // Trace all non-packetized bounce-1 rays across octants via 2-way continuous-refill EVEX pool
                        intersect_pool2_qbvh8_avx512(
                            task.accel,
                            cur->ox, cur->oy, cur->oz,
                            cur->dx, cur->dy, cur->dz,
                            cur->ix, cur->iy, cur->iz,
                            fb_idx, fb_cnt, hits);
                    } else {
                        // Bounces 2..N-1: 2-way continuous-refill 32-YMM EVEX traversal
                        intersect_pool2_qbvh8_avx512(
                            task.accel,
                            cur->ox, cur->oy, cur->oz,
                            cur->dx, cur->dy, cur->dz,
                            cur->ix, cur->iy, cur->iz,
                            nullptr, n_act, hits);
                    }

                    // Bit-exact final-bounce short-circuit: only sky & emissives contribute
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

                    // Pack all surviving hits into ONE single 16-wide ZMM BSDF pass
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
                    }

                    nxt->count = 0u;
                    if (sh_in.count <= 2u) {
                        for (uint32_t c = 0u; c < sh_in.count; ++c) {
                            const uint32_t lane = sh_in.src_slot[c];
                            PodRay ray{
                                {sh_in.ox[c], sh_in.oy[c], sh_in.oz[c]},
                                {sh_in.dx[c], sh_in.dy[c], sh_in.dz[c]},
                                {0.0f, 0.0f, 0.0f}
                            };
                            CompactHit ch{sh_in.ht[c], sh_in.hu[c], sh_in.hv[c], sh_in.tri_id[c]};
                            PodVec3 tp{sh_in.tpx[c], sh_in.tpy[c], sh_in.tpz[c]};
                            PodVec3 emission{};
                            PodRay next_ray{};
                            if (!avx512_shade_hit_common(task, ray, ch, false, 0.0f, 0.0f, 0.0f,
                                                         tp, rngs[lane], emission, next_ray)) {
                                tile_accum[lane] = pv_add(tile_accum[lane], emission);
                            } else {
                                const uint32_t d = nxt->count++;
                                nxt->ox[d] = next_ray.origin.x;  nxt->oy[d] = next_ray.origin.y;  nxt->oz[d] = next_ray.origin.z;
                                nxt->dx[d] = next_ray.dir.x;     nxt->dy[d] = next_ray.dir.y;     nxt->dz[d] = next_ray.dir.z;
                                nxt->ix[d] = next_ray.inv_dir.x; nxt->iy[d] = next_ray.inv_dir.y; nxt->iz[d] = next_ray.inv_dir.z;
                                nxt->tpx[d] = tp.x;              nxt->tpy[d] = tp.y;              nxt->tpz[d] = tp.z;
                                nxt->px_lane[d] = static_cast<uint8_t>(lane);
                            }
                        }
                    } else {
                        avx512_shade_batch16(task, sh_in, rngs, tile_accum, sh_out);
                        uint32_t sm = sh_out.alive_mask;
                        while (sm != 0u) {
                            const uint32_t j = zapt_ctz32(sm);
                            sm &= sm - 1u;
                            const uint32_t d = nxt->count++;
                            nxt->ox[d] = sh_out.nox[j];  nxt->oy[d] = sh_out.noy[j];  nxt->oz[d] = sh_out.noz[j];
                            nxt->dx[d] = sh_out.ndx[j];  nxt->dy[d] = sh_out.ndy[j];  nxt->dz[d] = sh_out.ndz[j];
                            nxt->ix[d] = sh_out.nix[j];  nxt->iy[d] = sh_out.niy[j];  nxt->iz[d] = sh_out.niz[j];
                            nxt->tpx[d] = sh_out.tpx[j]; nxt->tpy[d] = sh_out.tpy[j]; nxt->tpz[d] = sh_out.tpz[j];
                            nxt->px_lane[d] = sh_in.src_slot[j];
                        }
                    }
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
