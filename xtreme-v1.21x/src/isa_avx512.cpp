#define ZAPT_SIMD_KERNEL_ONLY
#include "accel_bvh4.h"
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
inline bool intersect_triblock8_evex_hoisted(
    const TriBlock8& blk,
    __m256 ox, __m256 oy, __m256 oz,
    __m256 dx, __m256 dy, __m256 dz,
    __m256 abs_mask, __m256 sign_mask,
    __m256 v_eps, __m256 v_zero, __m256 v_one, __m256 v_tmin_tri,
    __m256 v_best_t,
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
    // Conservative pre-division best_t cull (skips vdivps on occluded hits without affecting exact boundary)
    valid = _mm256_mask_cmp_ps_mask(valid, st, _mm256_mul_ps(ad, _mm256_set1_ps(out_hit.t * 1.0001f)), _CMP_LE_OQ);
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
    return "AVX-512 [512-bit ZMM Packet + Lean 32-YMM EVEX 16b-CWBVH8]";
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

    PktStackItem16 stack[256]{};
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
                            _mm256_set1_ps(ch.t), ch)) {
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

    WideStackItem8Avx512 stack[128]{};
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
                        v_best_t, out_hit)) {
                    v_best_t = _mm256_set1_ps(out_hit.t);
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
                        // 1-hit fast path: immediate register descent, zero stack traffic
                        cur_ref = decode_child8(node, l0);
                        cur_tmin = -1e30f;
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
                    WideStackItem8Avx512 hits[8]{};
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

} // namespace zapt
