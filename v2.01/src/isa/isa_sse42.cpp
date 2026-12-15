#define ZAPT_SIMD_KERNEL_ONLY
#include "contracts/accel_types.h"
#include "contracts/bsdf_pod.h"
#include <cstring>
#ifdef _MSC_VER
#include <intrin.h>
#endif
#include <smmintrin.h>

#if defined(__AVX__) || defined(__AVX2__) || defined(__AVX512F__)
#error "isa_sse42.cpp must be compiled as pure SSE4.2 (no AVX/AVX2/AVX-512 flags)"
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

inline float exp2_i8_sse42(int8_t e) {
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

inline __m128 load_u16x4_to_f32_sse42(const uint16_t* ptr4) {
    const __m128i v_u16 = _mm_loadl_epi64(reinterpret_cast<const __m128i*>(ptr4));
    return _mm_cvtepi32_ps(_mm_cvtepu16_epi32(v_u16));
}

inline float hmax_sse42(__m128 v) {
    __m128 shuf = _mm_movehl_ps(v, v);
    __m128 m = _mm_max_ps(v, shuf);
    shuf = _mm_shuffle_ps(m, m, 0x55);
    return _mm_cvtss_f32(_mm_max_ss(m, shuf));
}

inline uint32_t intersect_aabb_pkt4_sse42(
    float bmin_x, float bmax_x,
    float bmin_y, float bmax_y,
    float bmin_z, float bmax_z,
    __m128 ox, __m128 oy, __m128 oz,
    __m128 ix, __m128 iy, __m128 iz,
    __m128 best_t,
    __m128& out_tmin) {
    const __m128 tnear = _mm_set1_ps(0.0001f);
    const __m128 tx1 = _mm_mul_ps(_mm_sub_ps(_mm_set1_ps(bmin_x), ox), ix);
    const __m128 tx2 = _mm_mul_ps(_mm_sub_ps(_mm_set1_ps(bmax_x), ox), ix);
    __m128 tmin = _mm_min_ps(tx1, tx2);
    __m128 tmax = _mm_max_ps(tx1, tx2);
    const __m128 ty1 = _mm_mul_ps(_mm_sub_ps(_mm_set1_ps(bmin_y), oy), iy);
    const __m128 ty2 = _mm_mul_ps(_mm_sub_ps(_mm_set1_ps(bmax_y), oy), iy);
    tmin = _mm_max_ps(tmin, _mm_min_ps(ty1, ty2));
    tmax = _mm_min_ps(tmax, _mm_max_ps(ty1, ty2));
    const __m128 tz1 = _mm_mul_ps(_mm_sub_ps(_mm_set1_ps(bmin_z), oz), iz);
    const __m128 tz2 = _mm_mul_ps(_mm_sub_ps(_mm_set1_ps(bmax_z), oz), iz);
    tmin = _mm_max_ps(tmin, _mm_min_ps(tz1, tz2));
    tmax = _mm_min_ps(tmax, _mm_max_ps(tz1, tz2));
    out_tmin = tmin;
    const __m128 min_bound = _mm_max_ps(tmin, tnear);
    const __m128 hit = _mm_and_ps(_mm_cmpge_ps(tmax, min_bound), _mm_cmplt_ps(tmin, best_t));
    return static_cast<uint32_t>(_mm_movemask_ps(hit));
}

// 4-wide SoA TriBlock4 deferred-division intersection for 1 ray (skips divps on ~85% of misses)
inline bool intersect_triblock4_single_sse42(
    const TriBlock4& blk,
    __m128 ox, __m128 oy, __m128 oz,
    __m128 dx, __m128 dy, __m128 dz,
    CompactHit& out_hit) {
    const __m128 abs_mask = _mm_castsi128_ps(_mm_set1_epi32(0x7FFFFFFF));
    const __m128 sign_mask = _mm_castsi128_ps(_mm_set1_epi32(static_cast<int>(0x80000000u)));
    const __m128 v_eps = _mm_set1_ps(1e-8f);
    const __m128 v_zero = _mm_setzero_ps();
    const __m128 v_one = _mm_set1_ps(1.0f);
    const __m128 v_tmin_tri = _mm_set1_ps(0.0002f);

    const __m128 v0x = _mm_load_ps(blk.v0x);
    const __m128 v0y = _mm_load_ps(blk.v0y);
    const __m128 v0z = _mm_load_ps(blk.v0z);
    const __m128 e1x = _mm_load_ps(blk.e1x);
    const __m128 e1y = _mm_load_ps(blk.e1y);
    const __m128 e1z = _mm_load_ps(blk.e1z);
    const __m128 e2x = _mm_load_ps(blk.e2x);
    const __m128 e2y = _mm_load_ps(blk.e2y);
    const __m128 e2z = _mm_load_ps(blk.e2z);

    const __m128 px = _mm_sub_ps(_mm_mul_ps(dy, e2z), _mm_mul_ps(dz, e2y));
    const __m128 py = _mm_sub_ps(_mm_mul_ps(dz, e2x), _mm_mul_ps(dx, e2z));
    const __m128 pz = _mm_sub_ps(_mm_mul_ps(dx, e2y), _mm_mul_ps(dy, e2x));
    const __m128 det = _mm_add_ps(_mm_add_ps(_mm_mul_ps(e1x, px), _mm_mul_ps(e1y, py)), _mm_mul_ps(e1z, pz));
    const __m128 ad = _mm_and_ps(det, abs_mask);
    const __m128 det_ok = _mm_cmpge_ps(ad, v_eps);
    const __m128 sdet = _mm_and_ps(det, sign_mask);

    const __m128 tx = _mm_sub_ps(ox, v0x);
    const __m128 ty = _mm_sub_ps(oy, v0y);
    const __m128 tz = _mm_sub_ps(oz, v0z);
    const __m128 u_num = _mm_add_ps(_mm_add_ps(_mm_mul_ps(tx, px), _mm_mul_ps(ty, py)), _mm_mul_ps(tz, pz));
    const __m128 su = _mm_xor_ps(u_num, sdet);
    const __m128 u_ok = _mm_and_ps(_mm_cmpge_ps(su, v_zero), _mm_cmple_ps(su, ad));
    __m128 valid = _mm_and_ps(det_ok, u_ok);
    if (_mm_movemask_ps(valid) == 0) {
        return false;
    }

    const __m128 qx = _mm_sub_ps(_mm_mul_ps(ty, e1z), _mm_mul_ps(tz, e1y));
    const __m128 qy = _mm_sub_ps(_mm_mul_ps(tz, e1x), _mm_mul_ps(tx, e1z));
    const __m128 qz = _mm_sub_ps(_mm_mul_ps(tx, e1y), _mm_mul_ps(ty, e1x));
    const __m128 v_num = _mm_add_ps(_mm_add_ps(_mm_mul_ps(dx, qx), _mm_mul_ps(dy, qy)), _mm_mul_ps(dz, qz));
    const __m128 sv = _mm_xor_ps(v_num, sdet);
    const __m128 v_ok = _mm_and_ps(_mm_cmpge_ps(sv, v_zero), _mm_cmple_ps(_mm_add_ps(su, sv), ad));
    valid = _mm_and_ps(valid, v_ok);
    if (_mm_movemask_ps(valid) == 0) {
        return false;
    }

    const __m128 t_num = _mm_add_ps(_mm_add_ps(_mm_mul_ps(e2x, qx), _mm_mul_ps(e2y, qy)), _mm_mul_ps(e2z, qz));
    const __m128 st = _mm_xor_ps(t_num, sdet);
    const __m128 max_st = _mm_mul_ps(ad, _mm_set1_ps(out_hit.t * 1.0001f));
    valid = _mm_and_ps(valid, _mm_and_ps(_mm_cmpge_ps(st, v_zero), _mm_cmple_ps(st, max_st)));
    if (_mm_movemask_ps(valid) == 0) {
        return false;
    }

    const __m128 safe_det = _mm_blendv_ps(v_one, det, valid);
    const __m128 inv_det = _mm_div_ps(v_one, safe_det);
    const __m128 t = _mm_mul_ps(t_num, inv_det);
    const __m128 v_best = _mm_set1_ps(out_hit.t);
    const __m128 t_ok = _mm_and_ps(_mm_cmpge_ps(t, v_tmin_tri), _mm_cmple_ps(t, v_best));
    uint32_t mask = static_cast<uint32_t>(_mm_movemask_ps(_mm_and_ps(valid, t_ok)));
    if (mask == 0u) {
        return false;
    }
    const __m128 u = _mm_mul_ps(u_num, inv_det);
    const __m128 v = _mm_mul_ps(v_num, inv_det);
    alignas(16) float arr_t[4], arr_u[4], arr_v[4];
    _mm_store_ps(arr_t, t);
    _mm_store_ps(arr_u, u);
    _mm_store_ps(arr_v, v);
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

const char* kernel_isa_tag_sse42() {
    return "SSE4.2 [Per-Bucket 128-bit XMM RayGen + 2-Way Continuous-Refill CWBVH4 + 4-Wide XMM BSDF]";
}

void intersect_packet_sse42(const AccelView& accel, const PacketRay16& pkt, CompactHit* out_hits) {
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

    const __m128 abs_mask = _mm_castsi128_ps(_mm_set1_epi32(0x7FFFFFFF));
    const __m128 sign_mask = _mm_castsi128_ps(_mm_set1_epi32(static_cast<int>(0x80000000u)));
    const __m128 v_eps = _mm_set1_ps(1e-8f);
    const __m128 v_zero = _mm_setzero_ps();
    const __m128 v_one = _mm_set1_ps(1.0f);
    const __m128 v_tnear = _mm_set1_ps(0.0001f);
    const __m128 v_tmin_tri = _mm_set1_ps(0.0002f);
    const __m128i lane_bits = _mm_set_epi32(8, 4, 2, 1);

    for (uint32_t base = 0; base < count; base += 4u) {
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

        for (uint32_t k = 0; k < 4u; ++k) {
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

        const __m128 ox = _mm_load_ps(a_ox);
        const __m128 oy = _mm_load_ps(a_oy);
        const __m128 oz = _mm_load_ps(a_oz);
        const __m128 dx = _mm_load_ps(a_dx);
        const __m128 dy = _mm_load_ps(a_dy);
        const __m128 dz = _mm_load_ps(a_dz);
        const __m128 ix = _mm_load_ps(a_ix);
        const __m128 iy = _mm_load_ps(a_iy);
        const __m128 iz = _mm_load_ps(a_iz);

        __m128 best_t = _mm_set1_ps(1e30f);
        __m128 best_u = _mm_setzero_ps();
        __m128 best_v = _mm_setzero_ps();
        __m128i best_tri = _mm_set1_epi32(0x7FFFFFFF);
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
                    _mm_store_ps(bt, best_t);
                    _mm_store_ps(bu, best_u);
                    _mm_store_ps(bv, best_v);
                    _mm_store_si128(reinterpret_cast<__m128i*>(btri), best_tri);
                    CompactHit ch{bt[lane], bu[lane], bv[lane], (btri[lane] == 0x7FFFFFFFu) ? 0xFFFFFFFFu : btri[lane]};
                    if (intersect_triblock4_single_sse42(
                            blk,
                            _mm_set1_ps(a_ox[lane]), _mm_set1_ps(a_oy[lane]), _mm_set1_ps(a_oz[lane]),
                            _mm_set1_ps(a_dx[lane]), _mm_set1_ps(a_dy[lane]), _mm_set1_ps(a_dz[lane]),
                            ch)) {
                        bt[lane] = ch.t;
                        bu[lane] = ch.u;
                        bv[lane] = ch.v;
                        btri[lane] = ch.tri_id;
                        best_t = _mm_load_ps(bt);
                        best_u = _mm_load_ps(bu);
                        best_v = _mm_load_ps(bv);
                        best_tri = _mm_load_si128(reinterpret_cast<const __m128i*>(btri));
                        max_best_t = hmax_sse42(best_t);
                    }
                    continue;
                }

                const __m128 active_vec = _mm_castsi128_ps(
                    _mm_cmpeq_epi32(_mm_and_si128(_mm_set1_epi32(static_cast<int>(cur.active_mask)), lane_bits), lane_bits));

                for (uint32_t k = 0u; k < 4u; ++k) {
                    const uint32_t tid = blk.tri_id[k];
                    if (tid == 0xFFFFFFFFu) {
                        break;
                    }
                    const __m128 e1x = _mm_set1_ps(blk.e1x[k]);
                    const __m128 e1y = _mm_set1_ps(blk.e1y[k]);
                    const __m128 e1z = _mm_set1_ps(blk.e1z[k]);
                    const __m128 e2x = _mm_set1_ps(blk.e2x[k]);
                    const __m128 e2y = _mm_set1_ps(blk.e2y[k]);
                    const __m128 e2z = _mm_set1_ps(blk.e2z[k]);

                    const __m128 px = _mm_sub_ps(_mm_mul_ps(dy, e2z), _mm_mul_ps(dz, e2y));
                    const __m128 py = _mm_sub_ps(_mm_mul_ps(dz, e2x), _mm_mul_ps(dx, e2z));
                    const __m128 pz = _mm_sub_ps(_mm_mul_ps(dx, e2y), _mm_mul_ps(dy, e2x));
                    const __m128 det = _mm_add_ps(_mm_add_ps(_mm_mul_ps(e1x, px), _mm_mul_ps(e1y, py)), _mm_mul_ps(e1z, pz));
                    const __m128 ad = _mm_and_ps(det, abs_mask);
                    const __m128 det_ok = _mm_and_ps(active_vec, _mm_cmpge_ps(ad, v_eps));
                    if (_mm_movemask_ps(det_ok) == 0) {
                        continue;
                    }
                    const __m128 sdet = _mm_and_ps(det, sign_mask);
                    const __m128 tx = _mm_sub_ps(ox, _mm_set1_ps(blk.v0x[k]));
                    const __m128 ty = _mm_sub_ps(oy, _mm_set1_ps(blk.v0y[k]));
                    const __m128 tz = _mm_sub_ps(oz, _mm_set1_ps(blk.v0z[k]));
                    const __m128 u_num = _mm_add_ps(_mm_add_ps(_mm_mul_ps(tx, px), _mm_mul_ps(ty, py)), _mm_mul_ps(tz, pz));
                    const __m128 su = _mm_xor_ps(u_num, sdet);
                    __m128 valid = _mm_and_ps(det_ok, _mm_and_ps(_mm_cmpge_ps(su, v_zero), _mm_cmple_ps(su, ad)));
                    if (_mm_movemask_ps(valid) == 0) {
                        continue;
                    }
                    const __m128 qx = _mm_sub_ps(_mm_mul_ps(ty, e1z), _mm_mul_ps(tz, e1y));
                    const __m128 qy = _mm_sub_ps(_mm_mul_ps(tz, e1x), _mm_mul_ps(tx, e1z));
                    const __m128 qz = _mm_sub_ps(_mm_mul_ps(tx, e1y), _mm_mul_ps(ty, e1x));
                    const __m128 v_num = _mm_add_ps(_mm_add_ps(_mm_mul_ps(dx, qx), _mm_mul_ps(dy, qy)), _mm_mul_ps(dz, qz));
                    const __m128 sv = _mm_xor_ps(v_num, sdet);
                    valid = _mm_and_ps(valid, _mm_and_ps(_mm_cmpge_ps(sv, v_zero), _mm_cmple_ps(_mm_add_ps(su, sv), ad)));
                    if (_mm_movemask_ps(valid) == 0) {
                        continue;
                    }
                    const __m128 t_num = _mm_add_ps(_mm_add_ps(_mm_mul_ps(e2x, qx), _mm_mul_ps(e2y, qy)), _mm_mul_ps(e2z, qz));
                    const __m128 st = _mm_xor_ps(t_num, sdet);
                    valid = _mm_and_ps(valid, _mm_cmpge_ps(st, v_zero));
                    if (_mm_movemask_ps(valid) == 0) {
                        continue;
                    }
                    const __m128 safe_det = _mm_blendv_ps(v_one, det, valid);
                    const __m128 inv_det = _mm_div_ps(v_one, safe_det);
                    const __m128 t = _mm_mul_ps(t_num, inv_det);
                    const __m128i v_tid = _mm_set1_epi32(static_cast<int>(tid));
                    const __m128 closer = _mm_or_ps(
                        _mm_cmplt_ps(t, best_t),
                        _mm_and_ps(_mm_cmpeq_ps(t, best_t), _mm_castsi128_ps(_mm_cmpgt_epi32(best_tri, v_tid))));
                    const __m128 better = _mm_and_ps(valid, _mm_and_ps(_mm_cmpge_ps(t, v_tmin_tri), closer));
                    if (_mm_movemask_ps(better) != 0) {
                        const __m128 u = _mm_mul_ps(u_num, inv_det);
                        const __m128 v = _mm_mul_ps(v_num, inv_det);
                        best_t = _mm_blendv_ps(best_t, t, better);
                        best_u = _mm_blendv_ps(best_u, u, better);
                        best_v = _mm_blendv_ps(best_v, v, better);
                        best_tri = _mm_blendv_epi8(best_tri, v_tid, _mm_castps_si128(better));
                        max_best_t = hmax_sse42(best_t);
                    }
                }
                continue;
            }

            const QBvh4Node& node = accel.qbvh4[cur.ref];
            const float sx = exp2_i8_sse42(node.ex);
            const float sy = exp2_i8_sse42(node.ey);
            const float sz = exp2_i8_sse42(node.ez);
            uint32_t cand_mask = node.valid_mask;
            alignas(16) float f_tmins[4] = {-1e30f, -1e30f, -1e30f, -1e30f};

            if (use_frustum) {
                const __m128 qxn = load_u16x4_to_f32_sse42(node.qx[fx_neg]);
                const __m128 qxp = load_u16x4_to_f32_sse42(node.qx[fx_pos]);
                const float rdx = node.ox - co_x;
                __m128 tmin = _mm_min_ps(
                    _mm_add_ps(_mm_set1_ps(rdx * ix_lo), _mm_mul_ps(_mm_set1_ps(sx * ix_lo), qxn)),
                    _mm_add_ps(_mm_set1_ps(rdx * ix_hi), _mm_mul_ps(_mm_set1_ps(sx * ix_hi), qxn)));
                __m128 tmax = _mm_max_ps(
                    _mm_add_ps(_mm_set1_ps(rdx * ix_lo), _mm_mul_ps(_mm_set1_ps(sx * ix_lo), qxp)),
                    _mm_add_ps(_mm_set1_ps(rdx * ix_hi), _mm_mul_ps(_mm_set1_ps(sx * ix_hi), qxp)));

                const __m128 qyn = load_u16x4_to_f32_sse42(node.qy[fy_neg]);
                const __m128 qyp = load_u16x4_to_f32_sse42(node.qy[fy_pos]);
                const float rdy = node.oy - co_y;
                tmin = _mm_max_ps(tmin, _mm_min_ps(
                    _mm_add_ps(_mm_set1_ps(rdy * iy_lo), _mm_mul_ps(_mm_set1_ps(sy * iy_lo), qyn)),
                    _mm_add_ps(_mm_set1_ps(rdy * iy_hi), _mm_mul_ps(_mm_set1_ps(sy * iy_hi), qyn))));
                tmax = _mm_min_ps(tmax, _mm_max_ps(
                    _mm_add_ps(_mm_set1_ps(rdy * iy_lo), _mm_mul_ps(_mm_set1_ps(sy * iy_lo), qyp)),
                    _mm_add_ps(_mm_set1_ps(rdy * iy_hi), _mm_mul_ps(_mm_set1_ps(sy * iy_hi), qyp))));

                const __m128 qzn = load_u16x4_to_f32_sse42(node.qz[fz_neg]);
                const __m128 qzp = load_u16x4_to_f32_sse42(node.qz[fz_pos]);
                const float rdz = node.oz - co_z;
                tmin = _mm_max_ps(tmin, _mm_min_ps(
                    _mm_add_ps(_mm_set1_ps(rdz * iz_lo), _mm_mul_ps(_mm_set1_ps(sz * iz_lo), qzn)),
                    _mm_add_ps(_mm_set1_ps(rdz * iz_hi), _mm_mul_ps(_mm_set1_ps(sz * iz_hi), qzn))));
                tmax = _mm_min_ps(tmax, _mm_max_ps(
                    _mm_add_ps(_mm_set1_ps(rdz * iz_lo), _mm_mul_ps(_mm_set1_ps(sz * iz_lo), qzp)),
                    _mm_add_ps(_mm_set1_ps(rdz * iz_hi), _mm_mul_ps(_mm_set1_ps(sz * iz_hi), qzp))));

                const __m128 tmin_c = _mm_max_ps(tmin, v_tnear);
                const __m128 f_hit = _mm_and_ps(_mm_cmpge_ps(tmax, tmin_c), _mm_cmplt_ps(tmin_c, _mm_set1_ps(max_best_t)));
                cand_mask &= static_cast<uint32_t>(_mm_movemask_ps(f_hit));
                if (cand_mask == 0u) {
                    continue;
                }
                _mm_store_ps(f_tmins, tmin_c);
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
                __m128 tmin_v{};
                const uint32_t m =
                    intersect_aabb_pkt4_sse42(bmin_x, bmax_x, bmin_y, bmax_y, bmin_z, bmax_z,
                                              ox, oy, oz, ix, iy, iz, best_t, tmin_v) & cur.active_mask;
                if (m != 0u) {
                    alignas(16) float t_arr[4];
                    _mm_store_ps(t_arr, tmin_v);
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
        _mm_store_ps(out_t, best_t);
        _mm_store_ps(out_u, best_u);
        _mm_store_ps(out_v, best_v);
        _mm_store_si128(reinterpret_cast<__m128i*>(out_tri), best_tri);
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

void intersect_single_qbvh4_sse42(const AccelView& accel, const SingleRay& r, CompactHit& out_hit) {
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

    const __m128 ox = _mm_set1_ps(r.ox);
    const __m128 oy = _mm_set1_ps(r.oy);
    const __m128 oz = _mm_set1_ps(r.oz);
    const __m128 dx = _mm_set1_ps(r.dx);
    const __m128 dy = _mm_set1_ps(r.dy);
    const __m128 dz = _mm_set1_ps(r.dz);
    const __m128 v_tnear = _mm_set1_ps(0.0001f);
    __m128 v_best_t = _mm_set1_ps(out_hit.t);

    WideStackItem4 stack[128];
    uint32_t sp = 0u;
    uint32_t cur_ref = 0u;
    float cur_tmin = -1e30f;

    while (true) {
        if (cur_tmin < out_hit.t) {
            if ((cur_ref & kWideLeafBit) != 0u) {
                const TriBlock4& blk = accel.tri_blocks4[cur_ref & ~kWideLeafBit];
                if (intersect_triblock4_single_sse42(blk, ox, oy, oz, dx, dy, dz, out_hit)) {
                    v_best_t = _mm_set1_ps(out_hit.t);
                }
            } else {
                const QBvh4Node& node = accel.qbvh4[cur_ref];
                const __m128 px_v = _mm_set1_ps((node.ox - r.ox) * r.ix);
                const __m128 sx_v = _mm_set1_ps(exp2_i8_sse42(node.ex) * r.ix);
                __m128 tmin = _mm_max_ps(v_tnear, _mm_add_ps(px_v, _mm_mul_ps(sx_v, load_u16x4_to_f32_sse42(node.qx[sx_neg]))));
                __m128 tmax = _mm_add_ps(px_v, _mm_mul_ps(sx_v, load_u16x4_to_f32_sse42(node.qx[sx_pos])));

                const __m128 py_v = _mm_set1_ps((node.oy - r.oy) * r.iy);
                const __m128 sy_v = _mm_set1_ps(exp2_i8_sse42(node.ey) * r.iy);
                tmin = _mm_max_ps(tmin, _mm_add_ps(py_v, _mm_mul_ps(sy_v, load_u16x4_to_f32_sse42(node.qy[sy_neg]))));
                tmax = _mm_min_ps(tmax, _mm_add_ps(py_v, _mm_mul_ps(sy_v, load_u16x4_to_f32_sse42(node.qy[sy_pos]))));

                const __m128 pz_v = _mm_set1_ps((node.oz - r.oz) * r.iz);
                const __m128 sz_v = _mm_set1_ps(exp2_i8_sse42(node.ez) * r.iz);
                tmin = _mm_max_ps(tmin, _mm_add_ps(pz_v, _mm_mul_ps(sz_v, load_u16x4_to_f32_sse42(node.qz[sz_neg]))));
                tmax = _mm_min_ps(tmax, _mm_add_ps(pz_v, _mm_mul_ps(sz_v, load_u16x4_to_f32_sse42(node.qz[sz_pos]))));

                const __m128 hit_vec = _mm_and_ps(_mm_cmpge_ps(tmax, tmin), _mm_cmplt_ps(tmin, v_best_t));
                uint32_t mask = static_cast<uint32_t>(_mm_movemask_ps(hit_vec)) & node.valid_mask;
                if (mask != 0u) {
                    const uint32_t l0 = zapt_ctz32(mask);
                    mask &= mask - 1u;
                    if (mask == 0u) {
                        // 1-hit fast path: immediate register descent, zero stack traffic
                        cur_ref = decode_child4(node, l0);
                        cur_tmin = -1e30f;
                        continue;
                    }
                    alignas(16) float tmins[4];
                    _mm_store_ps(tmins, tmin);
                    const uint32_t l1 = zapt_ctz32(mask);
                    mask &= mask - 1u;
                    if (mask == 0u) {
                        // 2-hit fast path: single compare-swap + immediate descent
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
                    // 3..4 hits: compact descending insertion sort, immediate descent on nearest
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
// V2.0 Pass 3: Cross-Architecture 2-Way Continuous-Refill CWBVH4 Pool
// - Strict-LCD DDR5/LPDDR5 tuned (128-bit SSE4.2 & portable 128-bit SIMD
//   blueprint for symmetric, hybrid P/E/LP-E & non-SMT wide cores): 1.66 KB
//   (~5% of 32 KB L1D), LFB-safe branchless 1L node / 1L leaf prefetch (fixes
//   D4 over-prefetch congestion & GCC DCE), single-site force-inlined step
//   loop (compact L1I, zero per-step call overhead), and continuous slot refill
//   eliminating static-pair tail collapse.
// ============================================================================
ZAPT_FORCE_INLINE void prefetch_ref4_sse42(const AccelView& accel, uint32_t ref) {
    const char* p = ((ref & kWideLeafBit) != 0u)
        ? reinterpret_cast<const char*>(&accel.tri_blocks4[ref & ~kWideLeafBit])
        : reinterpret_cast<const char*>(&accel.qbvh4[ref]);
    _mm_prefetch(p, _MM_HINT_T0);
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

ZAPT_FORCE_INLINE bool step_ray_qbvh4_sse42(
    const AccelView& accel,
    PoolRayState4& st,
    __m128 v_tnear) {
    // Drain culled stack entries until a live candidate is found or the stack empties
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
        (void)intersect_triblock4_single_sse42(
            blk,
            _mm_set1_ps(r.ox), _mm_set1_ps(r.oy), _mm_set1_ps(r.oz),
            _mm_set1_ps(r.dx), _mm_set1_ps(r.dy), _mm_set1_ps(r.dz),
            st.hit);
        // Pop next live candidate and prefetch it before switching to the sibling ray
        while (st.sp > 0u) {
            const WideStackItem4 next = st.stack[--st.sp];
            if (next.tmin < st.hit.t) {
                st.cur_ref = next.ref;
                st.cur_tmin = next.tmin;
                prefetch_ref4_sse42(accel, st.cur_ref);
                return true;
            }
        }
        return false;
    }

    const QBvh4Node& node = accel.qbvh4[st.cur_ref];
    const uint32_t sx_neg = st.sx_neg, sy_neg = st.sy_neg, sz_neg = st.sz_neg;
    const uint32_t sx_pos = sx_neg ^ 1u, sy_pos = sy_neg ^ 1u, sz_pos = sz_neg ^ 1u;
    const __m128 v_best_t = _mm_set1_ps(st.hit.t);

    const __m128 px_v = _mm_set1_ps((node.ox - r.ox) * r.ix);
    const __m128 sx_v = _mm_set1_ps(exp2_i8_sse42(node.ex) * r.ix);
    __m128 tmin = _mm_max_ps(v_tnear, _mm_add_ps(px_v, _mm_mul_ps(sx_v, load_u16x4_to_f32_sse42(node.qx[sx_neg]))));
    __m128 tmax = _mm_add_ps(px_v, _mm_mul_ps(sx_v, load_u16x4_to_f32_sse42(node.qx[sx_pos])));

    const __m128 py_v = _mm_set1_ps((node.oy - r.oy) * r.iy);
    const __m128 sy_v = _mm_set1_ps(exp2_i8_sse42(node.ey) * r.iy);
    tmin = _mm_max_ps(tmin, _mm_add_ps(py_v, _mm_mul_ps(sy_v, load_u16x4_to_f32_sse42(node.qy[sy_neg]))));
    tmax = _mm_min_ps(tmax, _mm_add_ps(py_v, _mm_mul_ps(sy_v, load_u16x4_to_f32_sse42(node.qy[sy_pos]))));

    const __m128 pz_v = _mm_set1_ps((node.oz - r.oz) * r.iz);
    const __m128 sz_v = _mm_set1_ps(exp2_i8_sse42(node.ez) * r.iz);
    tmin = _mm_max_ps(tmin, _mm_add_ps(pz_v, _mm_mul_ps(sz_v, load_u16x4_to_f32_sse42(node.qz[sz_neg]))));
    tmax = _mm_min_ps(tmax, _mm_add_ps(pz_v, _mm_mul_ps(sz_v, load_u16x4_to_f32_sse42(node.qz[sz_pos]))));

    const __m128 hit_vec = _mm_and_ps(_mm_cmpge_ps(tmax, tmin), _mm_cmplt_ps(tmin, v_best_t));
    uint32_t mask = static_cast<uint32_t>(_mm_movemask_ps(hit_vec)) & node.valid_mask;
    if (mask != 0u) {
        const uint32_t l0 = zapt_ctz32(mask);
        mask &= mask - 1u;
        if (mask == 0u) {
            st.cur_ref = decode_child4(node, l0);
            st.cur_tmin = -1e30f;
            prefetch_ref4_sse42(accel, st.cur_ref);
            return true;
        }
        alignas(16) float tmins[4];
        _mm_store_ps(tmins, tmin);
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
            prefetch_ref4_sse42(accel, st.cur_ref);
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
        prefetch_ref4_sse42(accel, st.cur_ref);
        return true;
    }

    while (st.sp > 0u) {
        const WideStackItem4 next = st.stack[--st.sp];
        if (next.tmin < st.hit.t) {
            st.cur_ref = next.ref;
            st.cur_tmin = next.tmin;
            prefetch_ref4_sse42(accel, st.cur_ref);
            return true;
        }
    }
    return false;
}

ZAPT_NOINLINE void intersect_pool2_qbvh4_sse42(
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
        intersect_single_qbvh4_sse42(accel, sr, out_hits[0]);
        return;
    }

    const __m128 v_tnear = _mm_set1_ps(0.0001f);
    PoolRayState4 s0; // stack[] intentionally uninitialized (only popped when sp > 0)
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

    // Single-site pointer-swap 2-way continuous refill:
    // - 1 inlined copy of step_ray_qbvh4_sse42 (compact L1I, zero per-step call overhead)
    // - Eliminates static-pair tail collapse while staying inside 1.66 KB L1D
    PoolRayState4* cur_st = &s0;
    PoolRayState4* alt_st = &s1;
    while (true) {
        if (!step_ray_qbvh4_sse42(accel, *cur_st, v_tnear)) {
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

inline float sse41_floorf(float x) {
    return _mm_cvtss_f32(_mm_floor_ss(_mm_setzero_ps(), _mm_set_ss(x)));
}

inline void sse41_det_sincos(float x, float& out_s, float& out_c) {
    constexpr float kInvHalfPi = 0.63661977236758134308f;
    constexpr float kHalfPiHi  = 1.5703125f;
    constexpr float kHalfPiMid = 4.837512969970703e-4f;
    constexpr float kHalfPiLo  = 7.549789948768648e-8f;
    const float kf = sse41_floorf(x * kInvHalfPi + 0.5f);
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

inline PodVec3 sse41_sample_tex(const TexturePodView& tex, float u, float v) {
    if (tex.width == 0u || tex.height == 0u || tex.rgb == nullptr) return {1.0f, 1.0f, 1.0f};
    const float fu = u - sse41_floorf(u);
    const float fv = v - sse41_floorf(v);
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

inline bool sse41_shade_hit_cold(const BucketTaskPod& task,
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
        base_color = pv_mul(base_color, sse41_sample_tex(task.textures[static_cast<uint32_t>(mat.texture_id)], tu, tv));
    }

    PodVec3 next_dir{0.0f, 1.0f, 0.0f};
    PodVec3 next_origin = pv_add(hit_pos, pv_scale(ff_n, 0.0005f));

    if (mat.type == 0u) {
        const float r1 = pod_pcg_next_float(rng);
        const float r2 = pod_pcg_next_float(rng);
        float sp = 0.0f, cp = 0.0f;
        sse41_det_sincos(kPodTwoPi * r1, sp, cp);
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
        sse41_det_sincos(kPodTwoPi * r1, sp, cp);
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

inline __m128 sse42_safe_inv4(__m128 c) {
    const __m128 abs_mask = _mm_castsi128_ps(_mm_set1_epi32(0x7FFFFFFF));
    const __m128 sign_mask = _mm_castsi128_ps(_mm_set1_epi32(static_cast<int>(0x80000000u)));
    const __m128 tiny = _mm_cmplt_ps(_mm_and_ps(c, abs_mask), _mm_set1_ps(1e-8f));
    const __m128 fallback = _mm_or_ps(_mm_and_ps(c, sign_mask), _mm_set1_ps(1e8f));
    const __m128 safe_c = _mm_blendv_ps(c, _mm_set1_ps(1.0f), tiny);
    return _mm_blendv_ps(_mm_div_ps(_mm_set1_ps(1.0f), safe_c), fallback, tiny);
}

inline void generate_primary_packet_sse42(
    const CameraPod& cam,
    const float* px_f, const float* py_f,
    const float* jx_f, const float* jy_f,
    uint32_t n_lanes,
    PacketRay16& pkt) {
    const __m128 v_ox = _mm_set1_ps(cam.pos_x);
    const __m128 v_oy = _mm_set1_ps(cam.pos_y);
    const __m128 v_oz = _mm_set1_ps(cam.pos_z);
    const __m128 v_fx = _mm_set1_ps(cam.fwd_x);
    const __m128 v_fy = _mm_set1_ps(cam.fwd_y);
    const __m128 v_fz = _mm_set1_ps(cam.fwd_z);
    const __m128 v_rx = _mm_set1_ps(cam.right_x);
    const __m128 v_ry = _mm_set1_ps(cam.right_y);
    const __m128 v_rz = _mm_set1_ps(cam.right_z);
    const __m128 v_ux = _mm_set1_ps(cam.up_x);
    const __m128 v_uy = _mm_set1_ps(cam.up_y);
    const __m128 v_uz = _mm_set1_ps(cam.up_z);
    const __m128 v_inv_w = _mm_set1_ps(cam.inv_w);
    const __m128 v_inv_h = _mm_set1_ps(cam.inv_h);
    const __m128 v_hw = _mm_set1_ps(cam.half_w);
    const __m128 v_hh = _mm_set1_ps(cam.half_h);
    const __m128 v_one = _mm_set1_ps(1.0f);
    const __m128 v_two = _mm_set1_ps(2.0f);
    const __m128 v_zero = _mm_setzero_ps();
    const __m128 v_eps2 = _mm_set1_ps(1e-20f);

    for (uint32_t base = 0u; base < n_lanes; base += 4u) {
        const __m128 u = _mm_mul_ps(_mm_add_ps(_mm_load_ps(px_f + base), _mm_load_ps(jx_f + base)), v_inv_w);
        const __m128 v = _mm_mul_ps(_mm_add_ps(_mm_load_ps(py_f + base), _mm_load_ps(jy_f + base)), v_inv_h);
        const __m128 sx = _mm_mul_ps(_mm_sub_ps(_mm_mul_ps(v_two, u), v_one), v_hw);
        const __m128 sy = _mm_mul_ps(_mm_sub_ps(v_one, _mm_mul_ps(v_two, v)), v_hh);

        const __m128 dx = _mm_add_ps(_mm_add_ps(v_fx, _mm_mul_ps(v_rx, sx)), _mm_mul_ps(v_ux, sy));
        const __m128 dy = _mm_add_ps(_mm_add_ps(v_fy, _mm_mul_ps(v_ry, sx)), _mm_mul_ps(v_uy, sy));
        const __m128 dz = _mm_add_ps(_mm_add_ps(v_fz, _mm_mul_ps(v_rz, sx)), _mm_mul_ps(v_uz, sy));

        const __m128 lsq = _mm_add_ps(_mm_add_ps(_mm_mul_ps(dx, dx), _mm_mul_ps(dy, dy)), _mm_mul_ps(dz, dz));
        const __m128 ok = _mm_cmpgt_ps(lsq, v_eps2);
        const __m128 safe_lsq = _mm_blendv_ps(v_one, lsq, ok);
        const __m128 inv_len = _mm_div_ps(v_one, _mm_sqrt_ps(safe_lsq));

        const __m128 ndx = _mm_blendv_ps(v_zero, _mm_mul_ps(dx, inv_len), ok);
        const __m128 ndy = _mm_blendv_ps(v_one,  _mm_mul_ps(dy, inv_len), ok);
        const __m128 ndz = _mm_blendv_ps(v_zero, _mm_mul_ps(dz, inv_len), ok);

        _mm_store_ps(pkt.ox + base, v_ox);
        _mm_store_ps(pkt.oy + base, v_oy);
        _mm_store_ps(pkt.oz + base, v_oz);
        _mm_store_ps(pkt.dx + base, ndx);
        _mm_store_ps(pkt.dy + base, ndy);
        _mm_store_ps(pkt.dz + base, ndz);
        _mm_store_ps(pkt.ix + base, sse42_safe_inv4(ndx));
        _mm_store_ps(pkt.iy + base, sse42_safe_inv4(ndy));
        _mm_store_ps(pkt.iz + base, sse42_safe_inv4(ndz));
    }
}


// ============================================================================
// V1.27X Round 2: 4-Wide XMM Bit-Exact (0-ULP) BSDF Math Primitives
// All ops match bsdf_pod.h IEEE-754 evaluation order under fp_contract(off).
// ============================================================================
inline void sse42_det_sincos4(__m128 vx, __m128& out_s, __m128& out_c) {
    const __m128 kf = _mm_floor_ps(_mm_add_ps(
        _mm_mul_ps(vx, _mm_set1_ps(0.63661977236758134308f)), _mm_set1_ps(0.5f)));
    const __m128i q = _mm_cvttps_epi32(kf);
    const __m128 r = _mm_sub_ps(
        _mm_sub_ps(
            _mm_sub_ps(vx, _mm_mul_ps(kf, _mm_set1_ps(1.5703125f))),
            _mm_mul_ps(kf, _mm_set1_ps(4.837512969970703e-4f))),
        _mm_mul_ps(kf, _mm_set1_ps(7.549789948768648e-8f)));
    const __m128 r2 = _mm_mul_ps(r, r);

    const __m128 sp = _mm_add_ps(r, _mm_mul_ps(_mm_mul_ps(r, r2),
        _mm_add_ps(_mm_set1_ps(-1.66666667e-1f),
            _mm_mul_ps(r2, _mm_add_ps(_mm_set1_ps(8.33333333e-3f),
                _mm_mul_ps(r2, _mm_add_ps(_mm_set1_ps(-1.98412698e-4f),
                    _mm_mul_ps(r2, _mm_set1_ps(2.75573192e-6f)))))))));
    const __m128 cp = _mm_add_ps(_mm_set1_ps(1.0f), _mm_mul_ps(r2,
        _mm_add_ps(_mm_set1_ps(-0.5f),
            _mm_mul_ps(r2, _mm_add_ps(_mm_set1_ps(4.16666667e-2f),
                _mm_mul_ps(r2, _mm_add_ps(_mm_set1_ps(-1.38888889e-3f),
                    _mm_mul_ps(r2, _mm_set1_ps(2.48015873e-5f)))))))));

    const __m128i v_i1 = _mm_set1_epi32(1);
    const __m128i v_i2 = _mm_set1_epi32(2);
    const __m128 swap_m = _mm_castsi128_ps(_mm_cmpeq_epi32(_mm_and_si128(q, v_i1), v_i1));
    const __m128 sin_mag = _mm_blendv_ps(sp, cp, swap_m);
    const __m128 cos_mag = _mm_blendv_ps(cp, sp, swap_m);

    const __m128 sin_sign = _mm_castsi128_ps(_mm_slli_epi32(_mm_and_si128(q, v_i2), 30));
    const __m128 cos_sign = _mm_castsi128_ps(_mm_slli_epi32(_mm_and_si128(_mm_add_epi32(q, v_i1), v_i2), 30));

    out_s = _mm_xor_ps(sin_mag, sin_sign);
    out_c = _mm_xor_ps(cos_mag, cos_sign);
}

inline __m128 sse42_dot4(__m128 ax, __m128 ay, __m128 az, __m128 bx, __m128 by, __m128 bz) {
    return _mm_add_ps(_mm_add_ps(_mm_mul_ps(ax, bx), _mm_mul_ps(ay, by)), _mm_mul_ps(az, bz));
}

inline void sse42_cross4(__m128 ax, __m128 ay, __m128 az,
                         __m128 bx, __m128 by, __m128 bz,
                         __m128& cx, __m128& cy, __m128& cz) {
    cx = _mm_sub_ps(_mm_mul_ps(ay, bz), _mm_mul_ps(az, by));
    cy = _mm_sub_ps(_mm_mul_ps(az, bx), _mm_mul_ps(ax, bz));
    cz = _mm_sub_ps(_mm_mul_ps(ax, by), _mm_mul_ps(ay, bx));
}

inline void sse42_normalize4(__m128 vx, __m128 vy, __m128 vz,
                             __m128& ox, __m128& oy, __m128& oz) {
    const __m128 v_one = _mm_set1_ps(1.0f);
    const __m128 v_zero = _mm_setzero_ps();
    const __m128 lsq = sse42_dot4(vx, vy, vz, vx, vy, vz);
    const __m128 ok = _mm_cmpgt_ps(lsq, _mm_set1_ps(1e-20f));
    const __m128 safe_lsq = _mm_blendv_ps(v_one, lsq, ok);
    const __m128 inv_len = _mm_div_ps(v_one, _mm_sqrt_ps(safe_lsq));
    ox = _mm_blendv_ps(v_zero, _mm_mul_ps(vx, inv_len), ok);
    oy = _mm_blendv_ps(v_one,  _mm_mul_ps(vy, inv_len), ok);
    oz = _mm_blendv_ps(v_zero, _mm_mul_ps(vz, inv_len), ok);
}

inline void sse42_build_onb4(__m128 nx, __m128 ny, __m128 nz,
                             __m128& tx, __m128& ty, __m128& tz,
                             __m128& bx, __m128& by, __m128& bz) {
    const __m128 abs_mask = _mm_castsi128_ps(_mm_set1_epi32(0x7FFFFFFF));
    const __m128 v_zero = _mm_setzero_ps();
    const __m128 v_one = _mm_set1_ps(1.0f);
    const __m128 high_x = _mm_cmpgt_ps(_mm_and_ps(nx, abs_mask), _mm_set1_ps(0.9f));
    const __m128 ax = _mm_blendv_ps(v_one, v_zero, high_x);
    const __m128 ay = _mm_blendv_ps(v_zero, v_one, high_x);
    __m128 rtx{}, rty{}, rtz{};
    sse42_cross4(ax, ay, v_zero, nx, ny, nz, rtx, rty, rtz);
    sse42_normalize4(rtx, rty, rtz, tx, ty, tz);
    sse42_cross4(nx, ny, nz, tx, ty, tz, bx, by, bz);
}

inline void sse42_reflect4(__m128 vx, __m128 vy, __m128 vz,
                           __m128 nx, __m128 ny, __m128 nz,
                           __m128& rx, __m128& ry, __m128& rz) {
    const __m128 s = _mm_mul_ps(_mm_set1_ps(2.0f), sse42_dot4(vx, vy, vz, nx, ny, nz));
    rx = _mm_sub_ps(vx, _mm_mul_ps(nx, s));
    ry = _mm_sub_ps(vy, _mm_mul_ps(ny, s));
    rz = _mm_sub_ps(vz, _mm_mul_ps(nz, s));
}

inline __m128 sse42_schlick_fresnel4(__m128 cos_theta, __m128 ior) {
    const __m128 v_one = _mm_set1_ps(1.0f);
    const __m128 v_zero = _mm_setzero_ps();
    __m128 r0 = _mm_div_ps(_mm_sub_ps(v_one, ior), _mm_add_ps(v_one, ior));
    r0 = _mm_mul_ps(r0, r0);
    const __m128 m = _mm_min_ps(v_one, _mm_max_ps(v_zero, _mm_sub_ps(v_one, cos_theta)));
    const __m128 m2 = _mm_mul_ps(m, m);
    const __m128 m5 = _mm_mul_ps(_mm_mul_ps(m2, m2), m);
    return _mm_add_ps(r0, _mm_mul_ps(_mm_sub_ps(v_one, r0), m5));
}

inline void sse42_refract4(__m128 uvx, __m128 uvy, __m128 uvz,
                           __m128 nx, __m128 ny, __m128 nz,
                           __m128 ratio,
                           __m128& rx, __m128& ry, __m128& rz) {
    const __m128 sign_mask = _mm_castsi128_ps(_mm_set1_epi32(static_cast<int>(0x80000000u)));
    const __m128 v_one = _mm_set1_ps(1.0f);
    const __m128 v_zero = _mm_setzero_ps();
    const __m128 nuvx = _mm_xor_ps(uvx, sign_mask);
    const __m128 nuvy = _mm_xor_ps(uvy, sign_mask);
    const __m128 nuvz = _mm_xor_ps(uvz, sign_mask);
    const __m128 cos_theta = _mm_min_ps(sse42_dot4(nuvx, nuvy, nuvz, nx, ny, nz), v_one);
    const __m128 px = _mm_mul_ps(_mm_add_ps(uvx, _mm_mul_ps(nx, cos_theta)), ratio);
    const __m128 py = _mm_mul_ps(_mm_add_ps(uvy, _mm_mul_ps(ny, cos_theta)), ratio);
    const __m128 pz = _mm_mul_ps(_mm_add_ps(uvz, _mm_mul_ps(nz, cos_theta)), ratio);
    const __m128 k = _mm_max_ps(v_zero, _mm_sub_ps(v_one, sse42_dot4(px, py, pz, px, py, pz)));
    const __m128 neg_sqrt_k = _mm_xor_ps(_mm_sqrt_ps(k), sign_mask);
    const __m128 sx = _mm_add_ps(px, _mm_mul_ps(nx, neg_sqrt_k));
    const __m128 sy = _mm_add_ps(py, _mm_mul_ps(ny, neg_sqrt_k));
    const __m128 sz = _mm_add_ps(pz, _mm_mul_ps(nz, neg_sqrt_k));
    sse42_normalize4(sx, sy, sz, rx, ry, rz);
}

// ============================================================================
// V1.27X Round 2: 4-Wide XMM Vectorized BSDF Batch Shader (0-ULP Bit-Exact)
// Processes 1..4 hit lanes simultaneously in 128-bit XMM registers across
// bounces 0..N-1 to maximize 128-bit ALU/SIMD execution density.
// ============================================================================
struct Sse42ShadeIn4 {
    alignas(16) float ox[4], oy[4], oz[4];
    alignas(16) float dx[4], dy[4], dz[4];
    alignas(16) float tpx[4], tpy[4], tpz[4];
    alignas(16) float ht[4], hu[4], hv[4];
    uint32_t tri_id[4];
    uint8_t src_slot[4];
    uint32_t count;
};

struct Sse42ShadeOut4 {
    alignas(16) float nox[4], noy[4], noz[4];
    alignas(16) float ndx[4], ndy[4], ndz[4];
    alignas(16) float nix[4], niy[4], niz[4];
    alignas(16) float tpx[4], tpy[4], tpz[4];
    uint32_t alive_mask; // bit k == 1 -> lane k survived (non-emissive)
};

inline void sse42_shade_batch4(
    const BucketTaskPod& task,
    const Sse42ShadeIn4& in,
    PodPcg32* rngs_by_slot,
    PodVec3* tile_accum,
    Sse42ShadeOut4& out) {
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

    const uint32_t alive_mask = ((1u << n) - 1u) & ~m_emit;
    out.alive_mask = alive_mask;
    if (alive_mask == 0u) return;

    // Pad unused lanes with safe non-zero values so XMM sqrt/div never hits NaN/denormals
    for (uint32_t k = n; k < 4u; ++k) {
        n0y[k] = 1.0f; ior_a[k] = 1.5f; rough[k] = 0.2f;
    }

    const __m128 v_one = _mm_set1_ps(1.0f);
    const __m128 v_zero = _mm_setzero_ps();
    const __m128 sign_mask = _mm_castsi128_ps(_mm_set1_epi32(static_cast<int>(0x80000000u)));
    const __m128 v_eps_off = _mm_set1_ps(0.0005f);

    const __m128 hu = _mm_load_ps(in.hu);
    const __m128 hv = _mm_load_ps(in.hv);
    const __m128 hw = _mm_sub_ps(_mm_sub_ps(v_one, hu), hv);

    // 4-wide interpolated normal & front-face normal
    const __m128 inx = _mm_add_ps(_mm_add_ps(_mm_mul_ps(_mm_load_ps(n0x), hw), _mm_mul_ps(_mm_load_ps(n1x), hu)), _mm_mul_ps(_mm_load_ps(n2x), hv));
    const __m128 iny = _mm_add_ps(_mm_add_ps(_mm_mul_ps(_mm_load_ps(n0y), hw), _mm_mul_ps(_mm_load_ps(n1y), hu)), _mm_mul_ps(_mm_load_ps(n2y), hv));
    const __m128 inz = _mm_add_ps(_mm_add_ps(_mm_mul_ps(_mm_load_ps(n0z), hw), _mm_mul_ps(_mm_load_ps(n1z), hu)), _mm_mul_ps(_mm_load_ps(n2z), hv));
    __m128 nx{}, ny{}, nz{};
    sse42_normalize4(inx, iny, inz, nx, ny, nz);

    const __m128 rdx = _mm_load_ps(in.dx);
    const __m128 rdy = _mm_load_ps(in.dy);
    const __m128 rdz = _mm_load_ps(in.dz);
    const __m128 front_face = _mm_cmplt_ps(sse42_dot4(rdx, rdy, rdz, nx, ny, nz), v_zero);
    const __m128 ffnx = _mm_blendv_ps(_mm_xor_ps(nx, sign_mask), nx, front_face);
    const __m128 ffny = _mm_blendv_ps(_mm_xor_ps(ny, sign_mask), ny, front_face);
    const __m128 ffnz = _mm_blendv_ps(_mm_xor_ps(nz, sign_mask), nz, front_face);

    const __m128 ht = _mm_load_ps(in.ht);
    const __m128 hpx = _mm_add_ps(_mm_load_ps(in.ox), _mm_mul_ps(rdx, ht));
    const __m128 hpy = _mm_add_ps(_mm_load_ps(in.oy), _mm_mul_ps(rdy, ht));
    const __m128 hpz = _mm_add_ps(_mm_load_ps(in.oz), _mm_mul_ps(rdz, ht));

    // Lazy texture UV gather & sampling (zero UV stack work on untextured batches & D1)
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
        const __m128 tu = _mm_add_ps(_mm_add_ps(_mm_mul_ps(_mm_load_ps(u0a), hw), _mm_mul_ps(_mm_load_ps(u1a), hu)), _mm_mul_ps(_mm_load_ps(u2a), hv));
        const __m128 tv = _mm_add_ps(_mm_add_ps(_mm_mul_ps(_mm_load_ps(v0a), hw), _mm_mul_ps(_mm_load_ps(v1a), hu)), _mm_mul_ps(_mm_load_ps(v2a), hv));
        const __m128 fu = _mm_sub_ps(tu, _mm_floor_ps(tu));
        const __m128 fv = _mm_sub_ps(tv, _mm_floor_ps(tv));
        alignas(16) float fu_a[4], fv_a[4];
        _mm_store_ps(fu_a, fu);
        _mm_store_ps(fv_a, fv);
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

    const __m128 v_bcx = _mm_load_ps(bcx);
    const __m128 v_bcy = _mm_load_ps(bcy);
    const __m128 v_bcz = _mm_load_ps(bcz);
    const __m128 tpx_in = _mm_load_ps(in.tpx);
    const __m128 tpy_in = _mm_load_ps(in.tpy);
    const __m128 tpz_in = _mm_load_ps(in.tpz);

    __m128 out_ox = _mm_add_ps(hpx, _mm_mul_ps(ffnx, v_eps_off));
    __m128 out_oy = _mm_add_ps(hpy, _mm_mul_ps(ffny, v_eps_off));
    __m128 out_oz = _mm_add_ps(hpz, _mm_mul_ps(ffnz, v_eps_off));
    __m128 out_dx = v_zero;
    __m128 out_dy = v_one;
    __m128 out_dz = v_zero;
    __m128 out_tpx = _mm_mul_ps(tpx_in, v_bcx);
    __m128 out_tpy = _mm_mul_ps(tpy_in, v_bcy);
    __m128 out_tpz = _mm_mul_ps(tpz_in, v_bcz);

    const __m128i lane_bits = _mm_set_epi32(8, 4, 2, 1);

    // Shared 4-wide XMM ONB + det_sincos4 for all Matte and/or MetalGGX lanes
    if ((m_matte | m_metal) != 0u) {
        __m128 tx{}, ty{}, tz{}, bx{}, by{}, bz{};
        sse42_build_onb4(ffnx, ffny, ffnz, tx, ty, tz, bx, by, bz);
        __m128 sp{}, cp{};
        sse42_det_sincos4(_mm_mul_ps(_mm_set1_ps(kPodTwoPi), _mm_load_ps(r1_a)), sp, cp);
        const __m128 r2 = _mm_load_ps(r2_a);

        if (m_matte != 0u) {
            const __m128 r = _mm_sqrt_ps(r2);
            const __m128 z = _mm_sqrt_ps(_mm_max_ps(v_zero, _mm_sub_ps(v_one, r2)));
            const __m128 rcp = _mm_mul_ps(r, cp);
            const __m128 rsp = _mm_mul_ps(r, sp);
            const __m128 mdx = _mm_add_ps(_mm_add_ps(_mm_mul_ps(tx, rcp), _mm_mul_ps(bx, rsp)), _mm_mul_ps(ffnx, z));
            const __m128 mdy = _mm_add_ps(_mm_add_ps(_mm_mul_ps(ty, rcp), _mm_mul_ps(by, rsp)), _mm_mul_ps(ffny, z));
            const __m128 mdz = _mm_add_ps(_mm_add_ps(_mm_mul_ps(tz, rcp), _mm_mul_ps(bz, rsp)), _mm_mul_ps(ffnz, z));
            sse42_normalize4(mdx, mdy, mdz, out_dx, out_dy, out_dz);
        }

        if (m_metal != 0u) {
            const __m128 vr = _mm_load_ps(rough);
            const __m128 alpha = _mm_max_ps(_mm_set1_ps(0.02f), _mm_mul_ps(vr, vr));
            const __m128 a2m1 = _mm_sub_ps(_mm_mul_ps(alpha, alpha), v_one);
            const __m128 denom = _mm_add_ps(v_one, _mm_mul_ps(a2m1, r2));
            const __m128 cos_t = _mm_sqrt_ps(_mm_div_ps(_mm_sub_ps(v_one, r2), denom));
            const __m128 sin_t = _mm_sqrt_ps(_mm_max_ps(v_zero, _mm_sub_ps(v_one, _mm_mul_ps(cos_t, cos_t))));
            const __m128 scp = _mm_mul_ps(sin_t, cp);
            const __m128 ssp = _mm_mul_ps(sin_t, sp);
            const __m128 rhx = _mm_add_ps(_mm_add_ps(_mm_mul_ps(tx, scp), _mm_mul_ps(bx, ssp)), _mm_mul_ps(ffnx, cos_t));
            const __m128 rhy = _mm_add_ps(_mm_add_ps(_mm_mul_ps(ty, scp), _mm_mul_ps(by, ssp)), _mm_mul_ps(ffny, cos_t));
            const __m128 rhz = _mm_add_ps(_mm_add_ps(_mm_mul_ps(tz, scp), _mm_mul_ps(bz, ssp)), _mm_mul_ps(ffnz, cos_t));
            __m128 hx{}, hy{}, hz{};
            sse42_normalize4(rhx, rhy, rhz, hx, hy, hz);
            __m128 rx{}, ry{}, rz{}, ndx{}, ndy{}, ndz{};
            sse42_reflect4(rdx, rdy, rdz, hx, hy, hz, rx, ry, rz);
            sse42_normalize4(rx, ry, rz, ndx, ndy, ndz);
            const __m128 below = _mm_cmple_ps(sse42_dot4(ndx, ndy, ndz, ffnx, ffny, ffnz), v_zero);
            if ((static_cast<uint32_t>(_mm_movemask_ps(below)) & m_metal) != 0u) {
                __m128 fx{}, fy{}, fz{}, fdx{}, fdy{}, fdz{};
                sse42_reflect4(rdx, rdy, rdz, ffnx, ffny, ffnz, fx, fy, fz);
                sse42_normalize4(fx, fy, fz, fdx, fdy, fdz);
                ndx = _mm_blendv_ps(ndx, fdx, below);
                ndy = _mm_blendv_ps(ndy, fdy, below);
                ndz = _mm_blendv_ps(ndz, fdz, below);
            }
            if (m_matte == 0u) {
                out_dx = ndx; out_dy = ndy; out_dz = ndz;
            } else {
                const __m128 metal_v = _mm_castsi128_ps(
                    _mm_cmpeq_epi32(_mm_and_si128(_mm_set1_epi32(static_cast<int>(m_metal)), lane_bits), lane_bits));
                out_dx = _mm_blendv_ps(out_dx, ndx, metal_v);
                out_dy = _mm_blendv_ps(out_dy, ndy, metal_v);
                out_dz = _mm_blendv_ps(out_dz, ndz, metal_v);
            }
        }
    }

    // 4-wide Glass (Dielectric Fresnel + TIR with exact short-circuit RNG)
    if (m_glass != 0u) {
        const __m128 v_ior = _mm_load_ps(ior_a);
        const __m128 ratio = _mm_blendv_ps(v_ior, _mm_div_ps(v_one, v_ior), front_face);
        const __m128 nrdx = _mm_xor_ps(rdx, sign_mask);
        const __m128 nrdy = _mm_xor_ps(rdy, sign_mask);
        const __m128 nrdz = _mm_xor_ps(rdz, sign_mask);
        const __m128 cos_t = _mm_min_ps(sse42_dot4(nrdx, nrdy, nrdz, ffnx, ffny, ffnz), v_one);
        const __m128 sin_t = _mm_sqrt_ps(_mm_max_ps(v_zero, _mm_sub_ps(v_one, _mm_mul_ps(cos_t, cos_t))));
        const __m128 tir = _mm_cmpgt_ps(_mm_mul_ps(ratio, sin_t), v_one);
        const __m128 fres = sse42_schlick_fresnel4(cos_t, v_ior);

        const uint32_t tir_bits = static_cast<uint32_t>(_mm_movemask_ps(tir));
        alignas(16) float fres_a[4];
        _mm_store_ps(fres_a, fres);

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
            __m128 rx{}, ry{}, rz{}, gdx{}, gdy{}, gdz{};
            sse42_reflect4(rdx, rdy, rdz, ffnx, ffny, ffnz, rx, ry, rz);
            sse42_normalize4(rx, ry, rz, gdx, gdy, gdz);
            const __m128 refl_v = _mm_castsi128_ps(
                _mm_cmpeq_epi32(_mm_and_si128(_mm_set1_epi32(static_cast<int>(g_refl_mask)), lane_bits), lane_bits));
            out_dx  = _mm_blendv_ps(out_dx,  gdx,    refl_v);
            out_dy  = _mm_blendv_ps(out_dy,  gdy,    refl_v);
            out_dz  = _mm_blendv_ps(out_dz,  gdz,    refl_v);
            // Glass reflection preserves throughput unmodified (no base_color multiply)
            out_tpx = _mm_blendv_ps(out_tpx, tpx_in, refl_v);
            out_tpy = _mm_blendv_ps(out_tpy, tpy_in, refl_v);
            out_tpz = _mm_blendv_ps(out_tpz, tpz_in, refl_v);
        }
        if (g_refr_mask != 0u) {
            __m128 gdx{}, gdy{}, gdz{};
            sse42_refract4(rdx, rdy, rdz, ffnx, ffny, ffnz, ratio, gdx, gdy, gdz);
            const __m128 refr_v = _mm_castsi128_ps(
                _mm_cmpeq_epi32(_mm_and_si128(_mm_set1_epi32(static_cast<int>(g_refr_mask)), lane_bits), lane_bits));
            out_dx = _mm_blendv_ps(out_dx, gdx, refr_v);
            out_dy = _mm_blendv_ps(out_dy, gdy, refr_v);
            out_dz = _mm_blendv_ps(out_dz, gdz, refr_v);
            out_ox = _mm_blendv_ps(out_ox, _mm_sub_ps(hpx, _mm_mul_ps(ffnx, v_eps_off)), refr_v);
            out_oy = _mm_blendv_ps(out_oy, _mm_sub_ps(hpy, _mm_mul_ps(ffny, v_eps_off)), refr_v);
            out_oz = _mm_blendv_ps(out_oz, _mm_sub_ps(hpz, _mm_mul_ps(ffnz, v_eps_off)), refr_v);
        }
    }

    // Exact pod_make_ray normalization + safe_inv4 in 1 XMM pass (0-ULP bit-exact)
    __m128 fdx{}, fdy{}, fdz{};
    sse42_normalize4(out_dx, out_dy, out_dz, fdx, fdy, fdz);
    _mm_store_ps(out.nox, out_ox);
    _mm_store_ps(out.noy, out_oy);
    _mm_store_ps(out.noz, out_oz);
    _mm_store_ps(out.ndx, fdx);
    _mm_store_ps(out.ndy, fdy);
    _mm_store_ps(out.ndz, fdz);
    _mm_store_ps(out.nix, sse42_safe_inv4(fdx));
    _mm_store_ps(out.niy, sse42_safe_inv4(fdy));
    _mm_store_ps(out.niz, sse42_safe_inv4(fdz));
    _mm_store_ps(out.tpx, out_tpx);
    _mm_store_ps(out.tpy, out_tpy);
    _mm_store_ps(out.tpz, out_tpz);
}

} // namespace

bool render_bucket_sse42(const BucketTaskPod& task) {
    const uint32_t w = task.img_w;
    const uint32_t bw = task.x1 - task.x0;
    const uint32_t spp = task.spp;
    const uint32_t max_bounces = task.max_bounces;

    // Compact L1D-resident active-ray SoA working set across bounces (<= 16 lanes)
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

            // Hoist per-tile scratch buffers out of the spp loop (zero per-sample rep stosq storms)
            PacketRay16 pkt{};
            PodPcg32 rngs[16];
            alignas(16) float jx_f[16]{};
            alignas(16) float jy_f[16]{};
            CompactHit hits[16];
            ActiveRays16 buf_a;
            ActiveRays16 buf_b;
            Sse42ShadeIn4 sh_in{};
            Sse42ShadeOut4 sh_out;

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

                generate_primary_packet_sse42(task.cam, lane_px_f, lane_py_f, jx_f, jy_f, n_lanes, pkt);

                intersect_packet_sse42(task.accel, pkt, hits);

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
                    sse42_shade_batch4(task, sh_in, rngs, tile_accum, sh_out);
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

                // Bounce 0: Shade primary hits in 4-wide XMM batches & compact survivors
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

                // Bounces 1..max_bounces-1: 4-wide XMM BSDF batching for >=2 active rays,
                // register-resident fast path for single straggler, and exact last-bounce short-circuit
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
                            intersect_single_qbvh4_sse42(task.accel, pod_to_single_ray(ray), hit);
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
                            if (!sse41_shade_hit_cold(task, ray, hit, tp, rng, emission, next_ray)) {
                                tile_accum[lane] = pv_add(tile_accum[lane], emission);
                                break;
                            }
                            ray = next_ray;
                        }
                        break;
                    }

                    // Trace all active secondary rays via 2-way continuous-refill CWBVH4 pool
                    intersect_pool2_qbvh4_sse42(
                        task.accel,
                        cur->ox, cur->oy, cur->oz,
                        cur->dx, cur->dy, cur->dz,
                        cur->ix, cur->iy, cur->iz,
                        n_act, hits);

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

                    // Shade all hit rays in 4-wide XMM batches & compact survivors into nxt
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
                        sh_in.ht[c] = hits[i].t;   sh_in.hu[c] = hits[i].u;   sh_in.hv[c] = hits[i].v;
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
