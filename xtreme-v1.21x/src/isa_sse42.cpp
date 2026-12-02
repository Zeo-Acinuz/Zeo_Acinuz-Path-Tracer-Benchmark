#define ZAPT_SIMD_KERNEL_ONLY
#include "accel_bvh4.h"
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
    valid = _mm_and_ps(valid, _mm_cmpge_ps(st, v_zero));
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
    return "SSE4.2 [128-bit 16b-CWBVH4 + Deferred-Div TriBlock4]";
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

        PktStackItem4 stack[256]{};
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

    WideStackItem4 stack[128]{};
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
                    WideStackItem4 hits[4]{};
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

} // namespace zapt
