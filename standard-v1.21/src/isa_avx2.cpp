#define ZAPT_SIMD_KERNEL_ONLY
#include "accel_bvh4.h"
#include <cstring>
#ifdef _MSC_VER
#include <intrin.h>
#endif
#include <immintrin.h>

#if !defined(__AVX2__)
#error "isa_avx2.cpp must be compiled with /arch:AVX2"
#endif
#if defined(__AVX512F__)
#error "isa_avx2.cpp must NOT be compiled with /arch:AVX512"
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

inline float exp2_i8_avx2(int8_t e) {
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

inline __m256 load_u16x8_to_f32_avx2(const uint16_t* ptr8) {
    const __m128i v_u16 = _mm_loadu_si128(reinterpret_cast<const __m128i*>(ptr8));
    return _mm256_cvtepi32_ps(_mm256_cvtepu16_epi32(v_u16));
}

inline float hmax_avx2(__m256 v) {
    const __m128 lo = _mm256_castps256_ps128(v);
    const __m128 hi = _mm256_extractf128_ps(v, 1);
    __m128 m = _mm_max_ps(lo, hi);
    __m128 shuf = _mm_movehl_ps(m, m);
    m = _mm_max_ps(m, shuf);
    shuf = _mm_shuffle_ps(m, m, 0x55);
    return _mm_cvtss_f32(_mm_max_ss(m, shuf));
}

inline uint32_t intersect_aabb_pkt8_avx2(
    float bmin_x, float bmax_x,
    float bmin_y, float bmax_y,
    float bmin_z, float bmax_z,
    __m256 ox, __m256 oy, __m256 oz,
    __m256 ix, __m256 iy, __m256 iz,
    __m256 best_t,
    __m256& out_tmin) {
    const __m256 tnear = _mm256_set1_ps(0.0001f);
    const __m256 tx1 = _mm256_mul_ps(_mm256_sub_ps(_mm256_set1_ps(bmin_x), ox), ix);
    const __m256 tx2 = _mm256_mul_ps(_mm256_sub_ps(_mm256_set1_ps(bmax_x), ox), ix);
    __m256 tmin = _mm256_min_ps(tx1, tx2);
    __m256 tmax = _mm256_max_ps(tx1, tx2);
    const __m256 ty1 = _mm256_mul_ps(_mm256_sub_ps(_mm256_set1_ps(bmin_y), oy), iy);
    const __m256 ty2 = _mm256_mul_ps(_mm256_sub_ps(_mm256_set1_ps(bmax_y), oy), iy);
    tmin = _mm256_max_ps(tmin, _mm256_min_ps(ty1, ty2));
    tmax = _mm256_min_ps(tmax, _mm256_max_ps(ty1, ty2));
    const __m256 tz1 = _mm256_mul_ps(_mm256_sub_ps(_mm256_set1_ps(bmin_z), oz), iz);
    const __m256 tz2 = _mm256_mul_ps(_mm256_sub_ps(_mm256_set1_ps(bmax_z), oz), iz);
    tmin = _mm256_max_ps(tmin, _mm256_min_ps(tz1, tz2));
    tmax = _mm256_min_ps(tmax, _mm256_max_ps(tz1, tz2));
    out_tmin = tmin;
    const __m256 min_bound = _mm256_max_ps(tmin, tnear);
    const __m256 hit = _mm256_and_ps(
        _mm256_cmp_ps(tmax, min_bound, _CMP_GE_OQ),
        _mm256_cmp_ps(tmin, best_t, _CMP_LT_OQ));
    return static_cast<uint32_t>(_mm256_movemask_ps(hit));
}

// 8-wide SoA TriBlock8 deferred-division intersection for 1 ray (skips vdivps on ~85% of misses)
inline bool intersect_triblock8_single_avx2(
    const TriBlock8& blk,
    __m256 ox, __m256 oy, __m256 oz,
    __m256 dx, __m256 dy, __m256 dz,
    CompactHit& out_hit) {
    const __m256 abs_mask = _mm256_castsi256_ps(_mm256_set1_epi32(0x7FFFFFFF));
    const __m256 sign_mask = _mm256_castsi256_ps(_mm256_set1_epi32(static_cast<int>(0x80000000u)));
    const __m256 v_eps = _mm256_set1_ps(1e-8f);
    const __m256 v_zero = _mm256_setzero_ps();
    const __m256 v_one = _mm256_set1_ps(1.0f);
    const __m256 v_tmin_tri = _mm256_set1_ps(0.0002f);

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
    const __m256 det_ok = _mm256_cmp_ps(ad, v_eps, _CMP_GE_OQ);
    const __m256 sdet = _mm256_and_ps(det, sign_mask);

    const __m256 tx = _mm256_sub_ps(ox, v0x);
    const __m256 ty = _mm256_sub_ps(oy, v0y);
    const __m256 tz = _mm256_sub_ps(oz, v0z);
    const __m256 u_num = _mm256_add_ps(_mm256_add_ps(_mm256_mul_ps(tx, px), _mm256_mul_ps(ty, py)), _mm256_mul_ps(tz, pz));
    const __m256 su = _mm256_xor_ps(u_num, sdet);
    __m256 valid = _mm256_and_ps(det_ok, _mm256_and_ps(
        _mm256_cmp_ps(su, v_zero, _CMP_GE_OQ),
        _mm256_cmp_ps(su, ad, _CMP_LE_OQ)));
    if (_mm256_movemask_ps(valid) == 0) {
        return false;
    }

    const __m256 qx = _mm256_sub_ps(_mm256_mul_ps(ty, e1z), _mm256_mul_ps(tz, e1y));
    const __m256 qy = _mm256_sub_ps(_mm256_mul_ps(tz, e1x), _mm256_mul_ps(tx, e1z));
    const __m256 qz = _mm256_sub_ps(_mm256_mul_ps(tx, e1y), _mm256_mul_ps(ty, e1x));
    const __m256 v_num = _mm256_add_ps(_mm256_add_ps(_mm256_mul_ps(dx, qx), _mm256_mul_ps(dy, qy)), _mm256_mul_ps(dz, qz));
    const __m256 sv = _mm256_xor_ps(v_num, sdet);
    valid = _mm256_and_ps(valid, _mm256_and_ps(
        _mm256_cmp_ps(sv, v_zero, _CMP_GE_OQ),
        _mm256_cmp_ps(_mm256_add_ps(su, sv), ad, _CMP_LE_OQ)));
    if (_mm256_movemask_ps(valid) == 0) {
        return false;
    }

    const __m256 t_num = _mm256_add_ps(_mm256_add_ps(_mm256_mul_ps(e2x, qx), _mm256_mul_ps(e2y, qy)), _mm256_mul_ps(e2z, qz));
    const __m256 st = _mm256_xor_ps(t_num, sdet);
    valid = _mm256_and_ps(valid, _mm256_cmp_ps(st, v_zero, _CMP_GE_OQ));
    if (_mm256_movemask_ps(valid) == 0) {
        return false;
    }

    const __m256 safe_det = _mm256_blendv_ps(v_one, det, valid);
    const __m256 inv_det = _mm256_div_ps(v_one, safe_det);
    const __m256 t = _mm256_mul_ps(t_num, inv_det);
    const __m256 v_best = _mm256_set1_ps(out_hit.t);
    const __m256 t_ok = _mm256_and_ps(
        _mm256_cmp_ps(t, v_tmin_tri, _CMP_GE_OQ),
        _mm256_cmp_ps(t, v_best, _CMP_LE_OQ));
    uint32_t mask = static_cast<uint32_t>(_mm256_movemask_ps(_mm256_and_ps(valid, t_ok)));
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

struct PktStackItem8 {
    uint32_t ref;
    uint32_t active_mask;
    float sort_tmin;
    float min_tmin;
};

struct WideStackItem8 {
    uint32_t ref;
    float tmin;
};

} // namespace

const char* kernel_isa_tag_avx2() {
    return "AVX2 [256-bit 16b-CWBVH8 + Deferred-Div TriBlock8]";
}

void intersect_packet_avx2(const AccelView& accel, const PacketRay16& pkt, CompactHit* out_hits) {
    const uint32_t count = pkt.count;
    for (uint32_t i = 0; i < count; ++i) {
        out_hits[i].t = 1e30f;
        out_hits[i].u = 0.0f;
        out_hits[i].v = 0.0f;
        out_hits[i].tri_id = 0xFFFFFFFFu;
    }
    if (count == 0u || accel.qbvh8 == nullptr || accel.qbvh8_count == 0u) {
        return;
    }

    const __m256 abs_mask = _mm256_castsi256_ps(_mm256_set1_epi32(0x7FFFFFFF));
    const __m256 sign_mask = _mm256_castsi256_ps(_mm256_set1_epi32(static_cast<int>(0x80000000u)));
    const __m256 v_eps = _mm256_set1_ps(1e-8f);
    const __m256 v_zero = _mm256_setzero_ps();
    const __m256 v_one = _mm256_set1_ps(1.0f);
    const __m256 v_tnear = _mm256_set1_ps(0.0001f);
    const __m256 v_tmin_tri = _mm256_set1_ps(0.0002f);
    const __m256i lane_bits = _mm256_set_epi32(128, 64, 32, 16, 8, 4, 2, 1);

    for (uint32_t base = 0; base < count; base += 8u) {
        const uint32_t rem = count - base;
        const uint32_t batch = (rem >= 8u) ? 8u : rem;
        const uint32_t valid_lanes = (batch == 8u) ? 0xFFu : ((1u << batch) - 1u);

        alignas(32) float a_ox[8], a_oy[8], a_oz[8];
        alignas(32) float a_dx[8], a_dy[8], a_dz[8];
        alignas(32) float a_ix[8], a_iy[8], a_iz[8];
        float ix_lo = pkt.ix[base], ix_hi = pkt.ix[base];
        float iy_lo = pkt.iy[base], iy_hi = pkt.iy[base];
        float iz_lo = pkt.iz[base], iz_hi = pkt.iz[base];
        const float co_x = pkt.ox[base], co_y = pkt.oy[base], co_z = pkt.oz[base];
        bool shared_origin = true;

        for (uint32_t k = 0; k < 8u; ++k) {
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

        const __m256 ox = _mm256_load_ps(a_ox);
        const __m256 oy = _mm256_load_ps(a_oy);
        const __m256 oz = _mm256_load_ps(a_oz);
        const __m256 dx = _mm256_load_ps(a_dx);
        const __m256 dy = _mm256_load_ps(a_dy);
        const __m256 dz = _mm256_load_ps(a_dz);
        const __m256 ix = _mm256_load_ps(a_ix);
        const __m256 iy = _mm256_load_ps(a_iy);
        const __m256 iz = _mm256_load_ps(a_iz);

        __m256 best_t = _mm256_set1_ps(1e30f);
        __m256 best_u = _mm256_setzero_ps();
        __m256 best_v = _mm256_setzero_ps();
        __m256i best_tri = _mm256_set1_epi32(0x7FFFFFFF);
        float max_best_t = 1e30f;

        PktStackItem8 stack[256]{};
        uint32_t sp = 0u;
        stack[sp++] = {0u, valid_lanes, -1e30f, -1e30f};

        while (sp > 0u) {
            const PktStackItem8 cur = stack[--sp];
            if (cur.min_tmin >= max_best_t) {
                continue;
            }
            if ((cur.ref & kWideLeafBit) != 0u) {
                const TriBlock8& blk = accel.tri_blocks8[cur.ref & ~kWideLeafBit];
                // Divergent single-lane fast path: test all 8 triangles at once for 1 active ray
                if ((cur.active_mask & (cur.active_mask - 1u)) == 0u) {
                    const uint32_t lane = zapt_ctz32(cur.active_mask);
                    alignas(32) float bt[8], bu[8], bv[8];
                    alignas(32) uint32_t btri[8];
                    _mm256_store_ps(bt, best_t);
                    _mm256_store_ps(bu, best_u);
                    _mm256_store_ps(bv, best_v);
                    _mm256_store_si256(reinterpret_cast<__m256i*>(btri), best_tri);
                    CompactHit ch{bt[lane], bu[lane], bv[lane], (btri[lane] == 0x7FFFFFFFu) ? 0xFFFFFFFFu : btri[lane]};
                    if (intersect_triblock8_single_avx2(
                            blk,
                            _mm256_set1_ps(a_ox[lane]), _mm256_set1_ps(a_oy[lane]), _mm256_set1_ps(a_oz[lane]),
                            _mm256_set1_ps(a_dx[lane]), _mm256_set1_ps(a_dy[lane]), _mm256_set1_ps(a_dz[lane]),
                            ch)) {
                        bt[lane] = ch.t;
                        bu[lane] = ch.u;
                        bv[lane] = ch.v;
                        btri[lane] = ch.tri_id;
                        best_t = _mm256_load_ps(bt);
                        best_u = _mm256_load_ps(bu);
                        best_v = _mm256_load_ps(bv);
                        best_tri = _mm256_load_si256(reinterpret_cast<const __m256i*>(btri));
                        max_best_t = hmax_avx2(best_t);
                    }
                    continue;
                }

                const __m256 active_vec = _mm256_castsi256_ps(
                    _mm256_cmpeq_epi32(_mm256_and_si256(_mm256_set1_epi32(static_cast<int>(cur.active_mask)), lane_bits), lane_bits));

                for (uint32_t k = 0u; k < 8u; ++k) {
                    const uint32_t tid = blk.tri_id[k];
                    if (tid == 0xFFFFFFFFu) {
                        break;
                    }
                    const __m256 e1x = _mm256_set1_ps(blk.e1x[k]);
                    const __m256 e1y = _mm256_set1_ps(blk.e1y[k]);
                    const __m256 e1z = _mm256_set1_ps(blk.e1z[k]);
                    const __m256 e2x = _mm256_set1_ps(blk.e2x[k]);
                    const __m256 e2y = _mm256_set1_ps(blk.e2y[k]);
                    const __m256 e2z = _mm256_set1_ps(blk.e2z[k]);

                    const __m256 px = _mm256_sub_ps(_mm256_mul_ps(dy, e2z), _mm256_mul_ps(dz, e2y));
                    const __m256 py = _mm256_sub_ps(_mm256_mul_ps(dz, e2x), _mm256_mul_ps(dx, e2z));
                    const __m256 pz = _mm256_sub_ps(_mm256_mul_ps(dx, e2y), _mm256_mul_ps(dy, e2x));
                    const __m256 det = _mm256_add_ps(_mm256_add_ps(_mm256_mul_ps(e1x, px), _mm256_mul_ps(e1y, py)), _mm256_mul_ps(e1z, pz));
                    const __m256 ad = _mm256_and_ps(det, abs_mask);
                    const __m256 det_ok = _mm256_and_ps(active_vec, _mm256_cmp_ps(ad, v_eps, _CMP_GE_OQ));
                    if (_mm256_movemask_ps(det_ok) == 0) {
                        continue;
                    }
                    const __m256 sdet = _mm256_and_ps(det, sign_mask);
                    const __m256 tx = _mm256_sub_ps(ox, _mm256_set1_ps(blk.v0x[k]));
                    const __m256 ty = _mm256_sub_ps(oy, _mm256_set1_ps(blk.v0y[k]));
                    const __m256 tz = _mm256_sub_ps(oz, _mm256_set1_ps(blk.v0z[k]));
                    const __m256 u_num = _mm256_add_ps(_mm256_add_ps(_mm256_mul_ps(tx, px), _mm256_mul_ps(ty, py)), _mm256_mul_ps(tz, pz));
                    const __m256 su = _mm256_xor_ps(u_num, sdet);
                    __m256 valid = _mm256_and_ps(det_ok, _mm256_and_ps(
                        _mm256_cmp_ps(su, v_zero, _CMP_GE_OQ),
                        _mm256_cmp_ps(su, ad, _CMP_LE_OQ)));
                    if (_mm256_movemask_ps(valid) == 0) {
                        continue;
                    }
                    const __m256 qx = _mm256_sub_ps(_mm256_mul_ps(ty, e1z), _mm256_mul_ps(tz, e1y));
                    const __m256 qy = _mm256_sub_ps(_mm256_mul_ps(tz, e1x), _mm256_mul_ps(tx, e1z));
                    const __m256 qz = _mm256_sub_ps(_mm256_mul_ps(tx, e1y), _mm256_mul_ps(ty, e1x));
                    const __m256 v_num = _mm256_add_ps(_mm256_add_ps(_mm256_mul_ps(dx, qx), _mm256_mul_ps(dy, qy)), _mm256_mul_ps(dz, qz));
                    const __m256 sv = _mm256_xor_ps(v_num, sdet);
                    valid = _mm256_and_ps(valid, _mm256_and_ps(
                        _mm256_cmp_ps(sv, v_zero, _CMP_GE_OQ),
                        _mm256_cmp_ps(_mm256_add_ps(su, sv), ad, _CMP_LE_OQ)));
                    if (_mm256_movemask_ps(valid) == 0) {
                        continue;
                    }
                    const __m256 t_num = _mm256_add_ps(_mm256_add_ps(_mm256_mul_ps(e2x, qx), _mm256_mul_ps(e2y, qy)), _mm256_mul_ps(e2z, qz));
                    const __m256 st = _mm256_xor_ps(t_num, sdet);
                    valid = _mm256_and_ps(valid, _mm256_cmp_ps(st, v_zero, _CMP_GE_OQ));
                    if (_mm256_movemask_ps(valid) == 0) {
                        continue;
                    }
                    const __m256 safe_det = _mm256_blendv_ps(v_one, det, valid);
                    const __m256 inv_det = _mm256_div_ps(v_one, safe_det);
                    const __m256 t = _mm256_mul_ps(t_num, inv_det);
                    const __m256i v_tid = _mm256_set1_epi32(static_cast<int>(tid));
                    const __m256 closer = _mm256_or_ps(
                        _mm256_cmp_ps(t, best_t, _CMP_LT_OQ),
                        _mm256_and_ps(_mm256_cmp_ps(t, best_t, _CMP_EQ_OQ),
                                      _mm256_castsi256_ps(_mm256_cmpgt_epi32(best_tri, v_tid))));
                    const __m256 better = _mm256_and_ps(
                        valid,
                        _mm256_and_ps(_mm256_cmp_ps(t, v_tmin_tri, _CMP_GE_OQ), closer));
                    if (_mm256_movemask_ps(better) != 0) {
                        const __m256 u = _mm256_mul_ps(u_num, inv_det);
                        const __m256 v = _mm256_mul_ps(v_num, inv_det);
                        best_t = _mm256_blendv_ps(best_t, t, better);
                        best_u = _mm256_blendv_ps(best_u, u, better);
                        best_v = _mm256_blendv_ps(best_v, v, better);
                        best_tri = _mm256_blendv_epi8(best_tri, v_tid, _mm256_castps_si256(better));
                        max_best_t = hmax_avx2(best_t);
                    }
                }
                continue;
            }

            const QBvh8Node& node = accel.qbvh8[cur.ref];
            const float sx = exp2_i8_avx2(node.ex);
            const float sy = exp2_i8_avx2(node.ey);
            const float sz = exp2_i8_avx2(node.ez);
            uint32_t c_mask = node.valid_mask;
            alignas(32) float f_tmins[8] = {-1e30f,-1e30f,-1e30f,-1e30f,-1e30f,-1e30f,-1e30f,-1e30f};

            if (use_frustum) {
                const __m256 qxn = load_u16x8_to_f32_avx2(node.qx[fx_neg]);
                const __m256 qxp = load_u16x8_to_f32_avx2(node.qx[fx_pos]);
                const float rdx = node.ox - co_x;
                __m256 tmin = _mm256_min_ps(
                    _mm256_add_ps(_mm256_set1_ps(rdx * ix_lo), _mm256_mul_ps(_mm256_set1_ps(sx * ix_lo), qxn)),
                    _mm256_add_ps(_mm256_set1_ps(rdx * ix_hi), _mm256_mul_ps(_mm256_set1_ps(sx * ix_hi), qxn)));
                __m256 tmax = _mm256_max_ps(
                    _mm256_add_ps(_mm256_set1_ps(rdx * ix_lo), _mm256_mul_ps(_mm256_set1_ps(sx * ix_lo), qxp)),
                    _mm256_add_ps(_mm256_set1_ps(rdx * ix_hi), _mm256_mul_ps(_mm256_set1_ps(sx * ix_hi), qxp)));

                const __m256 qyn = load_u16x8_to_f32_avx2(node.qy[fy_neg]);
                const __m256 qyp = load_u16x8_to_f32_avx2(node.qy[fy_pos]);
                const float rdy = node.oy - co_y;
                tmin = _mm256_max_ps(tmin, _mm256_min_ps(
                    _mm256_add_ps(_mm256_set1_ps(rdy * iy_lo), _mm256_mul_ps(_mm256_set1_ps(sy * iy_lo), qyn)),
                    _mm256_add_ps(_mm256_set1_ps(rdy * iy_hi), _mm256_mul_ps(_mm256_set1_ps(sy * iy_hi), qyn))));
                tmax = _mm256_min_ps(tmax, _mm256_max_ps(
                    _mm256_add_ps(_mm256_set1_ps(rdy * iy_lo), _mm256_mul_ps(_mm256_set1_ps(sy * iy_lo), qyp)),
                    _mm256_add_ps(_mm256_set1_ps(rdy * iy_hi), _mm256_mul_ps(_mm256_set1_ps(sy * iy_hi), qyp))));

                const __m256 qzn = load_u16x8_to_f32_avx2(node.qz[fz_neg]);
                const __m256 qzp = load_u16x8_to_f32_avx2(node.qz[fz_pos]);
                const float rdz = node.oz - co_z;
                tmin = _mm256_max_ps(tmin, _mm256_min_ps(
                    _mm256_add_ps(_mm256_set1_ps(rdz * iz_lo), _mm256_mul_ps(_mm256_set1_ps(sz * iz_lo), qzn)),
                    _mm256_add_ps(_mm256_set1_ps(rdz * iz_hi), _mm256_mul_ps(_mm256_set1_ps(sz * iz_hi), qzn))));
                tmax = _mm256_min_ps(tmax, _mm256_max_ps(
                    _mm256_add_ps(_mm256_set1_ps(rdz * iz_lo), _mm256_mul_ps(_mm256_set1_ps(sz * iz_lo), qzp)),
                    _mm256_add_ps(_mm256_set1_ps(rdz * iz_hi), _mm256_mul_ps(_mm256_set1_ps(sz * iz_hi), qzp))));

                const __m256 tmin_c = _mm256_max_ps(tmin, v_tnear);
                const __m256 f_hit = _mm256_and_ps(
                    _mm256_cmp_ps(tmax, tmin_c, _CMP_GE_OQ),
                    _mm256_cmp_ps(tmin_c, _mm256_set1_ps(max_best_t), _CMP_LT_OQ));
                c_mask &= static_cast<uint32_t>(_mm256_movemask_ps(f_hit));
                if (c_mask == 0u) {
                    continue;
                }
                _mm256_store_ps(f_tmins, tmin_c);
            }

            PktStackItem8 hits[8]{};
            uint32_t n_hits = 0u;
            while (c_mask != 0u) {
                const uint32_t c = zapt_ctz32(c_mask);
                c_mask &= c_mask - 1u;
                const float bmin_x = node.ox + sx * static_cast<float>(node.qx[0][c]);
                const float bmax_x = node.ox + sx * static_cast<float>(node.qx[1][c]);
                const float bmin_y = node.oy + sy * static_cast<float>(node.qy[0][c]);
                const float bmax_y = node.oy + sy * static_cast<float>(node.qy[1][c]);
                const float bmin_z = node.oz + sz * static_cast<float>(node.qz[0][c]);
                const float bmax_z = node.oz + sz * static_cast<float>(node.qz[1][c]);
                __m256 tmin_v{};
                const uint32_t m =
                    intersect_aabb_pkt8_avx2(bmin_x, bmax_x, bmin_y, bmax_y, bmin_z, bmax_z,
                                             ox, oy, oz, ix, iy, iz, best_t, tmin_v) & cur.active_mask;
                if (m != 0u) {
                    alignas(32) float t_arr[8];
                    _mm256_store_ps(t_arr, tmin_v);
                    const uint32_t first_lane = zapt_ctz32(m);
                    const PktStackItem8 cand{decode_child8(node, c), m, t_arr[first_lane], f_tmins[c]};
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

        alignas(32) float out_t[8], out_u[8], out_v[8];
        alignas(32) uint32_t out_tri[8];
        _mm256_store_ps(out_t, best_t);
        _mm256_store_ps(out_u, best_u);
        _mm256_store_ps(out_v, best_v);
        _mm256_store_si256(reinterpret_cast<__m256i*>(out_tri), best_tri);
        for (uint32_t k = 0; k < batch; ++k) {
            if (out_tri[k] != 0x7FFFFFFFu) {
                out_hits[base + k].t = out_t[k];
                out_hits[base + k].u = out_u[k];
                out_hits[base + k].v = out_v[k];
                out_hits[base + k].tri_id = out_tri[k];
            }
        }
    }
}

void intersect_single_qbvh8_avx2(const AccelView& accel, const SingleRay& r, CompactHit& out_hit) {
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

    const __m256 ox = _mm256_set1_ps(r.ox);
    const __m256 oy = _mm256_set1_ps(r.oy);
    const __m256 oz = _mm256_set1_ps(r.oz);
    const __m256 dx = _mm256_set1_ps(r.dx);
    const __m256 dy = _mm256_set1_ps(r.dy);
    const __m256 dz = _mm256_set1_ps(r.dz);
    const __m256 v_tnear = _mm256_set1_ps(0.0001f);
    __m256 v_best_t = _mm256_set1_ps(out_hit.t);

    WideStackItem8 stack[128]{};
    uint32_t sp = 0u;
    uint32_t cur_ref = 0u;
    float cur_tmin = -1e30f;

    while (true) {
        if (cur_tmin < out_hit.t) {
            if ((cur_ref & kWideLeafBit) != 0u) {
                const TriBlock8& blk = accel.tri_blocks8[cur_ref & ~kWideLeafBit];
                if (intersect_triblock8_single_avx2(blk, ox, oy, oz, dx, dy, dz, out_hit)) {
                    v_best_t = _mm256_set1_ps(out_hit.t);
                }
            } else {
                const QBvh8Node& node = accel.qbvh8[cur_ref];
                const __m256 px_v = _mm256_set1_ps((node.ox - r.ox) * r.ix);
                const __m256 sx_v = _mm256_set1_ps(exp2_i8_avx2(node.ex) * r.ix);
                __m256 tmin = _mm256_max_ps(v_tnear, _mm256_add_ps(px_v, _mm256_mul_ps(sx_v, load_u16x8_to_f32_avx2(node.qx[sx_neg]))));
                __m256 tmax = _mm256_add_ps(px_v, _mm256_mul_ps(sx_v, load_u16x8_to_f32_avx2(node.qx[sx_pos])));

                const __m256 py_v = _mm256_set1_ps((node.oy - r.oy) * r.iy);
                const __m256 sy_v = _mm256_set1_ps(exp2_i8_avx2(node.ey) * r.iy);
                tmin = _mm256_max_ps(tmin, _mm256_add_ps(py_v, _mm256_mul_ps(sy_v, load_u16x8_to_f32_avx2(node.qy[sy_neg]))));
                tmax = _mm256_min_ps(tmax, _mm256_add_ps(py_v, _mm256_mul_ps(sy_v, load_u16x8_to_f32_avx2(node.qy[sy_pos]))));

                const __m256 pz_v = _mm256_set1_ps((node.oz - r.oz) * r.iz);
                const __m256 sz_v = _mm256_set1_ps(exp2_i8_avx2(node.ez) * r.iz);
                tmin = _mm256_max_ps(tmin, _mm256_add_ps(pz_v, _mm256_mul_ps(sz_v, load_u16x8_to_f32_avx2(node.qz[sz_neg]))));
                tmax = _mm256_min_ps(tmax, _mm256_add_ps(pz_v, _mm256_mul_ps(sz_v, load_u16x8_to_f32_avx2(node.qz[sz_pos]))));

                const __m256 hit_vec = _mm256_and_ps(
                    _mm256_cmp_ps(tmax, tmin, _CMP_GE_OQ),
                    _mm256_cmp_ps(tmin, v_best_t, _CMP_LT_OQ));
                uint32_t mask = static_cast<uint32_t>(_mm256_movemask_ps(hit_vec)) & node.valid_mask;
                if (mask != 0u) {
                    const uint32_t l0 = zapt_ctz32(mask);
                    mask &= mask - 1u;
                    if (mask == 0u) {
                        // 1-hit fast path: skip tmins store & sort, descend directly in registers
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
                    WideStackItem8 hits[8]{};
                    hits[0] = {decode_child8(node, l0), tmins[l0]};
                    WideStackItem8 c1{decode_child8(node, l1), tmins[l1]};
                    if (hits[0].tmin < c1.tmin) { hits[1] = hits[0]; hits[0] = c1; }
                    else { hits[1] = c1; }
                    uint32_t n_hits = 2u;
                    while (mask != 0u) {
                        const uint32_t lane = zapt_ctz32(mask);
                        mask &= mask - 1u;
                        const WideStackItem8 cand{decode_child8(node, lane), tmins[lane]};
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
        const WideStackItem8 next = stack[--sp];
        cur_ref = next.ref;
        cur_tmin = next.tmin;
    }
}

} // namespace zapt
