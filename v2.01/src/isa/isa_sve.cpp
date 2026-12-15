#define ZAPT_SIMD_KERNEL_ONLY
#include "contracts/accel_types.h"
#include "contracts/bsdf_pod.h"
#include <cstring>
#include <arm_sve.h>

#if !defined(__aarch64__) && !defined(_M_ARM64)
#error "isa_sve.cpp must be compiled for 64-bit ARM64 with +sve"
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

inline float exp2_i8_sve(int8_t e) {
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

inline uint32_t decode_child8(const QBvh8Node& node, uint32_t lane) {
    const uint8_t m = node.child_meta[lane];
    return ((m & 0x80u) != 0u)
        ? (kWideLeafBit | (node.tri_base + static_cast<uint32_t>(m & 0x07u)))
        : (node.child_base + static_cast<uint32_t>(m & 0x07u));
}

// ============================================================================
// Base +sve VLA Primitives (strict IEEE-754 x86 parity, zero FMA, zero SVE2)
// ============================================================================
ZAPT_FORCE_INLINE svuint32_t sve_lane_bits(svbool_t pg) {
    return svlsl_u32_x(pg, svdup_u32(1u), svindex_u32(0u, 1u));
}

ZAPT_FORCE_INLINE uint32_t sve_movemask(svbool_t pg, svbool_t pred, svuint32_t lane_bits) {
    const svuint32_t masked = svsel_u32(pred, lane_bits, svdup_u32(0u));
    return static_cast<uint32_t>(svaddv_u32(pg, masked));
}

ZAPT_FORCE_INLINE svbool_t sve_mask_to_pred(svbool_t pg, uint32_t mask, svuint32_t lane_bits) {
    return svcmpne_n_u32(pg, svand_u32_x(pg, svdup_u32(mask), lane_bits), 0u);
}

// Exact IEEE-754 x86 _mm_min_ps(a, b) semantics: returns a if a < b else b
ZAPT_FORCE_INLINE svfloat32_t sve_min_f32(svbool_t pg, svfloat32_t a, svfloat32_t b) {
    return svsel_f32(svcmplt_f32(pg, a, b), a, b);
}

// Exact IEEE-754 x86 _mm_max_ps(a, b) semantics: returns a if a > b else b
ZAPT_FORCE_INLINE svfloat32_t sve_max_f32(svbool_t pg, svfloat32_t a, svfloat32_t b) {
    return svsel_f32(svcmpgt_f32(pg, a, b), a, b);
}

ZAPT_FORCE_INLINE svfloat32_t sve_and_f32(svbool_t pg, svfloat32_t a, svuint32_t mask_bits) {
    return svreinterpret_f32_u32(svand_u32_x(pg, svreinterpret_u32_f32(a), mask_bits));
}

ZAPT_FORCE_INLINE svfloat32_t sve_xor_f32(svbool_t pg, svfloat32_t a, svuint32_t mask_bits) {
    return svreinterpret_f32_u32(sveor_u32_x(pg, svreinterpret_u32_f32(a), mask_bits));
}

ZAPT_FORCE_INLINE svfloat32_t sve_load_u16_to_f32(svbool_t pg, const uint16_t* ptr) {
    return svcvt_f32_u32_x(pg, svld1uh_u32(pg, ptr));
}

ZAPT_FORCE_INLINE void sve_prefetch_l1(const void* ptr) {
#if defined(__GNUC__) || defined(__clang__)
    __builtin_prefetch(ptr, 0, 3);
#else
    (void)ptr;
#endif
}

// ============================================================================
// Shared VLA Packet AABB Slab Test (4-wide on VL=128b, 8-wide on VL>=256b)
// ============================================================================
inline uint32_t intersect_aabb_pkt_sve(
    svbool_t pg,
    svuint32_t lane_bits,
    float bmin_x, float bmax_x,
    float bmin_y, float bmax_y,
    float bmin_z, float bmax_z,
    svfloat32_t ox, svfloat32_t oy, svfloat32_t oz,
    svfloat32_t ix, svfloat32_t iy, svfloat32_t iz,
    svfloat32_t best_t,
    svfloat32_t& out_tmin) {
    const svfloat32_t tnear = svdup_f32(0.0001f);

    const svfloat32_t tx1 = svmul_f32_x(pg, svsub_f32_x(pg, svdup_f32(bmin_x), ox), ix);
    const svfloat32_t tx2 = svmul_f32_x(pg, svsub_f32_x(pg, svdup_f32(bmax_x), ox), ix);
    svfloat32_t tmin = sve_min_f32(pg, tx1, tx2);
    svfloat32_t tmax = sve_max_f32(pg, tx1, tx2);

    const svfloat32_t ty1 = svmul_f32_x(pg, svsub_f32_x(pg, svdup_f32(bmin_y), oy), iy);
    const svfloat32_t ty2 = svmul_f32_x(pg, svsub_f32_x(pg, svdup_f32(bmax_y), oy), iy);
    tmin = sve_max_f32(pg, tmin, sve_min_f32(pg, ty1, ty2));
    tmax = sve_min_f32(pg, tmax, sve_max_f32(pg, ty1, ty2));

    const svfloat32_t tz1 = svmul_f32_x(pg, svsub_f32_x(pg, svdup_f32(bmin_z), oz), iz);
    const svfloat32_t tz2 = svmul_f32_x(pg, svsub_f32_x(pg, svdup_f32(bmax_z), oz), iz);
    tmin = sve_max_f32(pg, tmin, sve_min_f32(pg, tz1, tz2));
    tmax = sve_min_f32(pg, tmax, sve_max_f32(pg, tz1, tz2));

    out_tmin = tmin;
    const svfloat32_t min_bound = sve_max_f32(pg, tmin, tnear);
    const svbool_t hit = svand_b_z(pg, svcmpge_f32(pg, tmax, min_bound), svcmplt_f32(pg, tmin, best_t));
    return sve_movemask(pg, hit, lane_bits);
}

// ============================================================================
// Shared VLA Single-Ray Deferred-Div Moller-Trumbore (4-wide or 8-wide SoA)
// ============================================================================
inline bool intersect_triblock_single_sve(
    svbool_t pg,
    svuint32_t lane_bits,
    const float* p_v0x, const float* p_v0y, const float* p_v0z,
    const float* p_e1x, const float* p_e1y, const float* p_e1z,
    const float* p_e2x, const float* p_e2y, const float* p_e2z,
    const uint32_t* p_tri_id,
    svfloat32_t ox, svfloat32_t oy, svfloat32_t oz,
    svfloat32_t dx, svfloat32_t dy, svfloat32_t dz,
    CompactHit& out_hit) {
    const svuint32_t abs_mask  = svdup_u32(0x7FFFFFFFu);
    const svuint32_t sign_mask = svdup_u32(0x80000000u);
    const svfloat32_t v_eps      = svdup_f32(1e-8f);
    const svfloat32_t v_zero     = svdup_f32(0.0f);
    const svfloat32_t v_one      = svdup_f32(1.0f);
    const svfloat32_t v_tmin_tri = svdup_f32(0.0002f);

    const svfloat32_t v0x = svld1_f32(pg, p_v0x);
    const svfloat32_t v0y = svld1_f32(pg, p_v0y);
    const svfloat32_t v0z = svld1_f32(pg, p_v0z);
    const svfloat32_t e1x = svld1_f32(pg, p_e1x);
    const svfloat32_t e1y = svld1_f32(pg, p_e1y);
    const svfloat32_t e1z = svld1_f32(pg, p_e1z);
    const svfloat32_t e2x = svld1_f32(pg, p_e2x);
    const svfloat32_t e2y = svld1_f32(pg, p_e2y);
    const svfloat32_t e2z = svld1_f32(pg, p_e2z);

    const svfloat32_t px = svsub_f32_x(pg, svmul_f32_x(pg, dy, e2z), svmul_f32_x(pg, dz, e2y));
    const svfloat32_t py = svsub_f32_x(pg, svmul_f32_x(pg, dz, e2x), svmul_f32_x(pg, dx, e2z));
    const svfloat32_t pz = svsub_f32_x(pg, svmul_f32_x(pg, dx, e2y), svmul_f32_x(pg, dy, e2x));
    const svfloat32_t det = svadd_f32_x(pg,
        svadd_f32_x(pg, svmul_f32_x(pg, e1x, px), svmul_f32_x(pg, e1y, py)),
        svmul_f32_x(pg, e1z, pz));
    const svfloat32_t ad = sve_and_f32(pg, det, abs_mask);
    const svbool_t det_ok = svcmpge_f32(pg, ad, v_eps);
    const svuint32_t sdet = svand_u32_x(pg, svreinterpret_u32_f32(det), sign_mask);

    const svfloat32_t tx = svsub_f32_x(pg, ox, v0x);
    const svfloat32_t ty = svsub_f32_x(pg, oy, v0y);
    const svfloat32_t tz = svsub_f32_x(pg, oz, v0z);
    const svfloat32_t u_num = svadd_f32_x(pg,
        svadd_f32_x(pg, svmul_f32_x(pg, tx, px), svmul_f32_x(pg, ty, py)),
        svmul_f32_x(pg, tz, pz));
    const svfloat32_t su = sve_xor_f32(pg, u_num, sdet);
    svbool_t valid = svand_b_z(det_ok, svcmpge_f32(pg, su, v_zero), svcmple_f32(pg, su, ad));
    if (!svptest_any(pg, valid)) {
        return false;
    }

    const svfloat32_t qx = svsub_f32_x(pg, svmul_f32_x(pg, ty, e1z), svmul_f32_x(pg, tz, e1y));
    const svfloat32_t qy = svsub_f32_x(pg, svmul_f32_x(pg, tz, e1x), svmul_f32_x(pg, tx, e1z));
    const svfloat32_t qz = svsub_f32_x(pg, svmul_f32_x(pg, tx, e1y), svmul_f32_x(pg, ty, e1x));
    const svfloat32_t v_num = svadd_f32_x(pg,
        svadd_f32_x(pg, svmul_f32_x(pg, dx, qx), svmul_f32_x(pg, dy, qy)),
        svmul_f32_x(pg, dz, qz));
    const svfloat32_t sv = sve_xor_f32(pg, v_num, sdet);
    valid = svand_b_z(valid, svcmpge_f32(pg, sv, v_zero), svcmple_f32(pg, svadd_f32_x(pg, su, sv), ad));
    if (!svptest_any(pg, valid)) {
        return false;
    }

    const svfloat32_t t_num = svadd_f32_x(pg,
        svadd_f32_x(pg, svmul_f32_x(pg, e2x, qx), svmul_f32_x(pg, e2y, qy)),
        svmul_f32_x(pg, e2z, qz));
    const svfloat32_t st = sve_xor_f32(pg, t_num, sdet);
    const svfloat32_t max_st = svmul_f32_x(pg, ad, svdup_f32(out_hit.t * 1.0001f));
    valid = svand_b_z(valid, svcmpge_f32(pg, st, v_zero), svcmple_f32(pg, st, max_st));
    if (!svptest_any(pg, valid)) {
        return false;
    }

    const svfloat32_t safe_det = svsel_f32(valid, det, v_one);
    const svfloat32_t inv_det = svdiv_f32_x(pg, v_one, safe_det);
    const svfloat32_t t = svmul_f32_x(pg, t_num, inv_det);
    const svfloat32_t v_best = svdup_f32(out_hit.t);
    const svbool_t t_ok = svand_b_z(valid, svcmpge_f32(pg, t, v_tmin_tri), svcmple_f32(pg, t, v_best));
    uint32_t mask = sve_movemask(pg, t_ok, lane_bits);
    if (mask == 0u) {
        return false;
    }

    const svfloat32_t u = svmul_f32_x(pg, u_num, inv_det);
    const svfloat32_t v = svmul_f32_x(pg, v_num, inv_det);
    alignas(64) float arr_t[8], arr_u[8], arr_v[8];
    svst1_f32(pg, arr_t, t);
    svst1_f32(pg, arr_u, u);
    svst1_f32(pg, arr_v, v);

    bool updated = false;
    while (mask != 0u) {
        const uint32_t lane = zapt_ctz32(mask);
        mask &= mask - 1u;
        const uint32_t tid = p_tri_id[lane];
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

inline bool intersect_triblock4_single_sve(
    const TriBlock4& blk,
    svbool_t pg4, svuint32_t bits4,
    svfloat32_t ox, svfloat32_t oy, svfloat32_t oz,
    svfloat32_t dx, svfloat32_t dy, svfloat32_t dz,
    CompactHit& out_hit) {
    return intersect_triblock_single_sve(
        pg4, bits4,
        blk.v0x, blk.v0y, blk.v0z,
        blk.e1x, blk.e1y, blk.e1z,
        blk.e2x, blk.e2y, blk.e2z,
        blk.tri_id,
        ox, oy, oz, dx, dy, dz, out_hit);
}

inline bool intersect_triblock8_single_sve(
    const TriBlock8& blk,
    svbool_t pg8, svuint32_t bits8,
    svfloat32_t ox, svfloat32_t oy, svfloat32_t oz,
    svfloat32_t dx, svfloat32_t dy, svfloat32_t dz,
    CompactHit& out_hit) {
    return intersect_triblock_single_sve(
        pg8, bits8,
        blk.v0x, blk.v0y, blk.v0z,
        blk.e1x, blk.e1y, blk.e1z,
        blk.e2x, blk.e2y, blk.e2z,
        blk.tri_id,
        ox, oy, oz, dx, dy, dz, out_hit);
}

struct SvePktStackItem {
    uint32_t ref;
    uint32_t active_mask;
    float sort_tmin;
    float min_tmin;
};

struct SveWideStackItem {
    uint32_t ref;
    float tmin;
};

// ============================================================================
// 4-Wide CWBVH4 Packet Traversal (for 128-bit SVE/SVE2 CPUs: svcntw() == 4)
// ============================================================================
void intersect_packet_qbvh4_sve(const AccelView& accel, const PacketRay16& pkt, CompactHit* out_hits) {
    const uint32_t count = pkt.count;
    const svbool_t pg4 = svwhilelt_b32(0u, 4u);
    const svuint32_t bits4 = sve_lane_bits(pg4);
    const svuint32_t abs_mask  = svdup_u32(0x7FFFFFFFu);
    const svuint32_t sign_mask = svdup_u32(0x80000000u);
    const svfloat32_t v_eps      = svdup_f32(1e-8f);
    const svfloat32_t v_zero     = svdup_f32(0.0f);
    const svfloat32_t v_one      = svdup_f32(1.0f);
    const svfloat32_t v_tnear    = svdup_f32(0.0001f);
    const svfloat32_t v_tmin_tri = svdup_f32(0.0002f);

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

        const svfloat32_t ox = svld1_f32(pg4, a_ox);
        const svfloat32_t oy = svld1_f32(pg4, a_oy);
        const svfloat32_t oz = svld1_f32(pg4, a_oz);
        const svfloat32_t dx = svld1_f32(pg4, a_dx);
        const svfloat32_t dy = svld1_f32(pg4, a_dy);
        const svfloat32_t dz = svld1_f32(pg4, a_dz);
        const svfloat32_t ix = svld1_f32(pg4, a_ix);
        const svfloat32_t iy = svld1_f32(pg4, a_iy);
        const svfloat32_t iz = svld1_f32(pg4, a_iz);

        svfloat32_t best_t = svdup_f32(1e30f);
        svfloat32_t best_u = svdup_f32(0.0f);
        svfloat32_t best_v = svdup_f32(0.0f);
        svuint32_t best_tri = svdup_u32(0xFFFFFFFFu);
        float max_best_t = 1e30f;

        SvePktStackItem stack[256];
        uint32_t sp = 0u;
        stack[sp++] = {0u, valid_lanes, -1e30f, -1e30f};

        while (sp > 0u) {
            const SvePktStackItem cur = stack[--sp];
            if (cur.min_tmin >= max_best_t) {
                continue;
            }
            if ((cur.ref & kWideLeafBit) != 0u) {
                const TriBlock4& blk = accel.tri_blocks4[cur.ref & ~kWideLeafBit];
                if ((cur.active_mask & (cur.active_mask - 1u)) == 0u) {
                    const uint32_t lane = zapt_ctz32(cur.active_mask);
                    alignas(16) float bt[4], bu[4], bv[4];
                    alignas(16) uint32_t btri[4];
                    svst1_f32(pg4, bt, best_t);
                    svst1_f32(pg4, bu, best_u);
                    svst1_f32(pg4, bv, best_v);
                    svst1_u32(pg4, btri, best_tri);
                    CompactHit ch{bt[lane], bu[lane], bv[lane], btri[lane]};
                    if (intersect_triblock4_single_sve(
                            blk, pg4, bits4,
                            svdup_f32(a_ox[lane]), svdup_f32(a_oy[lane]), svdup_f32(a_oz[lane]),
                            svdup_f32(a_dx[lane]), svdup_f32(a_dy[lane]), svdup_f32(a_dz[lane]),
                            ch)) {
                        bt[lane] = ch.t; bu[lane] = ch.u; bv[lane] = ch.v; btri[lane] = ch.tri_id;
                        best_t = svld1_f32(pg4, bt);
                        best_u = svld1_f32(pg4, bu);
                        best_v = svld1_f32(pg4, bv);
                        best_tri = svld1_u32(pg4, btri);
                        max_best_t = svmaxv_f32(pg4, best_t);
                    }
                    continue;
                }

                const svbool_t active_p = sve_mask_to_pred(pg4, cur.active_mask, bits4);
                for (uint32_t k = 0u; k < 4u; ++k) {
                    const uint32_t tid = blk.tri_id[k];
                    if (tid == 0xFFFFFFFFu) break;
                    const svfloat32_t e1x = svdup_f32(blk.e1x[k]);
                    const svfloat32_t e1y = svdup_f32(blk.e1y[k]);
                    const svfloat32_t e1z = svdup_f32(blk.e1z[k]);
                    const svfloat32_t e2x = svdup_f32(blk.e2x[k]);
                    const svfloat32_t e2y = svdup_f32(blk.e2y[k]);
                    const svfloat32_t e2z = svdup_f32(blk.e2z[k]);

                    const svfloat32_t px = svsub_f32_x(pg4, svmul_f32_x(pg4, dy, e2z), svmul_f32_x(pg4, dz, e2y));
                    const svfloat32_t py = svsub_f32_x(pg4, svmul_f32_x(pg4, dz, e2x), svmul_f32_x(pg4, dx, e2z));
                    const svfloat32_t pz = svsub_f32_x(pg4, svmul_f32_x(pg4, dx, e2y), svmul_f32_x(pg4, dy, e2x));
                    const svfloat32_t det = svadd_f32_x(pg4,
                        svadd_f32_x(pg4, svmul_f32_x(pg4, e1x, px), svmul_f32_x(pg4, e1y, py)),
                        svmul_f32_x(pg4, e1z, pz));
                    const svfloat32_t ad = sve_and_f32(pg4, det, abs_mask);
                    const svbool_t det_ok = svcmpge_f32(active_p, ad, v_eps);
                    if (!svptest_any(pg4, det_ok)) continue;

                    const svuint32_t sdet = svand_u32_x(pg4, svreinterpret_u32_f32(det), sign_mask);
                    const svfloat32_t tx = svsub_f32_x(pg4, ox, svdup_f32(blk.v0x[k]));
                    const svfloat32_t ty = svsub_f32_x(pg4, oy, svdup_f32(blk.v0y[k]));
                    const svfloat32_t tz = svsub_f32_x(pg4, oz, svdup_f32(blk.v0z[k]));
                    const svfloat32_t u_num = svadd_f32_x(pg4,
                        svadd_f32_x(pg4, svmul_f32_x(pg4, tx, px), svmul_f32_x(pg4, ty, py)),
                        svmul_f32_x(pg4, tz, pz));
                    const svfloat32_t su = sve_xor_f32(pg4, u_num, sdet);
                    svbool_t valid = svand_b_z(det_ok, svcmpge_f32(pg4, su, v_zero), svcmple_f32(pg4, su, ad));
                    if (!svptest_any(pg4, valid)) continue;

                    const svfloat32_t qx = svsub_f32_x(pg4, svmul_f32_x(pg4, ty, e1z), svmul_f32_x(pg4, tz, e1y));
                    const svfloat32_t qy = svsub_f32_x(pg4, svmul_f32_x(pg4, tz, e1x), svmul_f32_x(pg4, tx, e1z));
                    const svfloat32_t qz = svsub_f32_x(pg4, svmul_f32_x(pg4, tx, e1y), svmul_f32_x(pg4, ty, e1x));
                    const svfloat32_t v_num = svadd_f32_x(pg4,
                        svadd_f32_x(pg4, svmul_f32_x(pg4, dx, qx), svmul_f32_x(pg4, dy, qy)),
                        svmul_f32_x(pg4, dz, qz));
                    const svfloat32_t sv = sve_xor_f32(pg4, v_num, sdet);
                    valid = svand_b_z(valid, svcmpge_f32(pg4, sv, v_zero), svcmple_f32(pg4, svadd_f32_x(pg4, su, sv), ad));
                    if (!svptest_any(pg4, valid)) continue;

                    const svfloat32_t t_num = svadd_f32_x(pg4,
                        svadd_f32_x(pg4, svmul_f32_x(pg4, e2x, qx), svmul_f32_x(pg4, e2y, qy)),
                        svmul_f32_x(pg4, e2z, qz));
                    const svfloat32_t st = sve_xor_f32(pg4, t_num, sdet);
                    valid = svcmpge_f32(valid, st, v_zero);
                    if (!svptest_any(pg4, valid)) continue;

                    const svfloat32_t safe_det = svsel_f32(valid, det, v_one);
                    const svfloat32_t inv_det = svdiv_f32_x(pg4, v_one, safe_det);
                    const svfloat32_t t = svmul_f32_x(pg4, t_num, inv_det);
                    const svuint32_t v_tid = svdup_u32(tid);
                    const svbool_t closer = svorr_b_z(pg4,
                        svcmplt_f32(pg4, t, best_t),
                        svand_b_z(pg4, svcmpeq_f32(pg4, t, best_t), svcmpgt_u32(pg4, best_tri, v_tid)));
                    const svbool_t better = svand_b_z(valid, svcmpge_f32(pg4, t, v_tmin_tri), closer);
                    if (svptest_any(pg4, better)) {
                        const svfloat32_t u = svmul_f32_x(pg4, u_num, inv_det);
                        const svfloat32_t v = svmul_f32_x(pg4, v_num, inv_det);
                        best_t   = svsel_f32(better, t, best_t);
                        best_u   = svsel_f32(better, u, best_u);
                        best_v   = svsel_f32(better, v, best_v);
                        best_tri = svsel_u32(better, v_tid, best_tri);
                        max_best_t = svmaxv_f32(pg4, best_t);
                    }
                }
                continue;
            }

            const QBvh4Node& node = accel.qbvh4[cur.ref];
            const float sx = exp2_i8_sve(node.ex);
            const float sy = exp2_i8_sve(node.ey);
            const float sz = exp2_i8_sve(node.ez);
            uint32_t cand_mask = node.valid_mask;
            alignas(16) float f_tmins[4] = {-1e30f, -1e30f, -1e30f, -1e30f};

            if (use_frustum) {
                const svfloat32_t qxn = sve_load_u16_to_f32(pg4, node.qx[fx_neg]);
                const svfloat32_t qxp = sve_load_u16_to_f32(pg4, node.qx[fx_pos]);
                const float rdx = node.ox - co_x;
                svfloat32_t tmin = sve_min_f32(pg4,
                    svadd_f32_x(pg4, svdup_f32(rdx * ix_lo), svmul_f32_x(pg4, svdup_f32(sx * ix_lo), qxn)),
                    svadd_f32_x(pg4, svdup_f32(rdx * ix_hi), svmul_f32_x(pg4, svdup_f32(sx * ix_hi), qxn)));
                svfloat32_t tmax = sve_max_f32(pg4,
                    svadd_f32_x(pg4, svdup_f32(rdx * ix_lo), svmul_f32_x(pg4, svdup_f32(sx * ix_lo), qxp)),
                    svadd_f32_x(pg4, svdup_f32(rdx * ix_hi), svmul_f32_x(pg4, svdup_f32(sx * ix_hi), qxp)));

                const svfloat32_t qyn = sve_load_u16_to_f32(pg4, node.qy[fy_neg]);
                const svfloat32_t qyp = sve_load_u16_to_f32(pg4, node.qy[fy_pos]);
                const float rdy = node.oy - co_y;
                tmin = sve_max_f32(pg4, tmin, sve_min_f32(pg4,
                    svadd_f32_x(pg4, svdup_f32(rdy * iy_lo), svmul_f32_x(pg4, svdup_f32(sy * iy_lo), qyn)),
                    svadd_f32_x(pg4, svdup_f32(rdy * iy_hi), svmul_f32_x(pg4, svdup_f32(sy * iy_hi), qyn))));
                tmax = sve_min_f32(pg4, tmax, sve_max_f32(pg4,
                    svadd_f32_x(pg4, svdup_f32(rdy * iy_lo), svmul_f32_x(pg4, svdup_f32(sy * iy_lo), qyp)),
                    svadd_f32_x(pg4, svdup_f32(rdy * iy_hi), svmul_f32_x(pg4, svdup_f32(sy * iy_hi), qyp))));

                const svfloat32_t qzn = sve_load_u16_to_f32(pg4, node.qz[fz_neg]);
                const svfloat32_t qzp = sve_load_u16_to_f32(pg4, node.qz[fz_pos]);
                const float rdz = node.oz - co_z;
                tmin = sve_max_f32(pg4, tmin, sve_min_f32(pg4,
                    svadd_f32_x(pg4, svdup_f32(rdz * iz_lo), svmul_f32_x(pg4, svdup_f32(sz * iz_lo), qzn)),
                    svadd_f32_x(pg4, svdup_f32(rdz * iz_hi), svmul_f32_x(pg4, svdup_f32(sz * iz_hi), qzn))));
                tmax = sve_min_f32(pg4, tmax, sve_max_f32(pg4,
                    svadd_f32_x(pg4, svdup_f32(rdz * iz_lo), svmul_f32_x(pg4, svdup_f32(sz * iz_lo), qzp)),
                    svadd_f32_x(pg4, svdup_f32(rdz * iz_hi), svmul_f32_x(pg4, svdup_f32(sz * iz_hi), qzp))));

                const svfloat32_t tmin_c = sve_max_f32(pg4, tmin, v_tnear);
                const svbool_t f_hit = svand_b_z(pg4,
                    svcmpge_f32(pg4, tmax, tmin_c),
                    svcmplt_f32(pg4, tmin_c, svdup_f32(max_best_t)));
                cand_mask &= sve_movemask(pg4, f_hit, bits4);
                if (cand_mask == 0u) continue;
                svst1_f32(pg4, f_tmins, tmin_c);
            }

            SvePktStackItem hits[4]{};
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
                svfloat32_t tmin_v = svdup_f32(0.0f);
                const uint32_t m =
                    intersect_aabb_pkt_sve(pg4, bits4, bmin_x, bmax_x, bmin_y, bmax_y, bmin_z, bmax_z,
                                           ox, oy, oz, ix, iy, iz, best_t, tmin_v) & cur.active_mask;
                if (m != 0u) {
                    alignas(16) float t_arr[4];
                    svst1_f32(pg4, t_arr, tmin_v);
                    const uint32_t first_lane = zapt_ctz32(m);
                    const SvePktStackItem cand{decode_child4(node, c), m, t_arr[first_lane], f_tmins[c]};
                    uint32_t pos = n_hits++;
                    while (pos > 0u && hits[pos - 1u].sort_tmin < cand.sort_tmin) {
                        hits[pos] = hits[pos - 1u];
                        --pos;
                    }
                    hits[pos] = cand;
                }
            }
            for (uint32_t i = 0u; i < n_hits; ++i) {
                if (sp < 256u) stack[sp++] = hits[i];
            }
        }

        alignas(16) float out_t[4], out_u[4], out_v[4];
        alignas(16) uint32_t out_tri[4];
        svst1_f32(pg4, out_t, best_t);
        svst1_f32(pg4, out_u, best_u);
        svst1_f32(pg4, out_v, best_v);
        svst1_u32(pg4, out_tri, best_tri);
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

// ============================================================================
// 8-Wide CWBVH8 Packet Traversal (for >=256-bit SVE CPUs: svcntw() >= 8)
// ============================================================================
void intersect_packet_qbvh8_sve(const AccelView& accel, const PacketRay16& pkt, CompactHit* out_hits) {
    const uint32_t count = pkt.count;
    const svbool_t pg8 = svwhilelt_b32(0u, 8u);
    const svuint32_t bits8 = sve_lane_bits(pg8);
    const svuint32_t abs_mask  = svdup_u32(0x7FFFFFFFu);
    const svuint32_t sign_mask = svdup_u32(0x80000000u);
    const svfloat32_t v_eps      = svdup_f32(1e-8f);
    const svfloat32_t v_zero     = svdup_f32(0.0f);
    const svfloat32_t v_one      = svdup_f32(1.0f);
    const svfloat32_t v_tnear    = svdup_f32(0.0001f);
    const svfloat32_t v_tmin_tri = svdup_f32(0.0002f);

    for (uint32_t base = 0u; base < count; base += 8u) {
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

        for (uint32_t k = 0u; k < 8u; ++k) {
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

        const svfloat32_t ox = svld1_f32(pg8, a_ox);
        const svfloat32_t oy = svld1_f32(pg8, a_oy);
        const svfloat32_t oz = svld1_f32(pg8, a_oz);
        const svfloat32_t dx = svld1_f32(pg8, a_dx);
        const svfloat32_t dy = svld1_f32(pg8, a_dy);
        const svfloat32_t dz = svld1_f32(pg8, a_dz);
        const svfloat32_t ix = svld1_f32(pg8, a_ix);
        const svfloat32_t iy = svld1_f32(pg8, a_iy);
        const svfloat32_t iz = svld1_f32(pg8, a_iz);

        svfloat32_t best_t = svdup_f32(1e30f);
        svfloat32_t best_u = svdup_f32(0.0f);
        svfloat32_t best_v = svdup_f32(0.0f);
        svuint32_t best_tri = svdup_u32(0xFFFFFFFFu);
        float max_best_t = 1e30f;

        SvePktStackItem stack[256];
        uint32_t sp = 0u;
        stack[sp++] = {0u, valid_lanes, -1e30f, -1e30f};

        while (sp > 0u) {
            const SvePktStackItem cur = stack[--sp];
            if (cur.min_tmin >= max_best_t) {
                continue;
            }
            if ((cur.ref & kWideLeafBit) != 0u) {
                const TriBlock8& blk = accel.tri_blocks8[cur.ref & ~kWideLeafBit];
                if ((cur.active_mask & (cur.active_mask - 1u)) == 0u) {
                    const uint32_t lane = zapt_ctz32(cur.active_mask);
                    alignas(32) float bt[8], bu[8], bv[8];
                    alignas(32) uint32_t btri[8];
                    svst1_f32(pg8, bt, best_t);
                    svst1_f32(pg8, bu, best_u);
                    svst1_f32(pg8, bv, best_v);
                    svst1_u32(pg8, btri, best_tri);
                    CompactHit ch{bt[lane], bu[lane], bv[lane], btri[lane]};
                    if (intersect_triblock8_single_sve(
                            blk, pg8, bits8,
                            svdup_f32(a_ox[lane]), svdup_f32(a_oy[lane]), svdup_f32(a_oz[lane]),
                            svdup_f32(a_dx[lane]), svdup_f32(a_dy[lane]), svdup_f32(a_dz[lane]),
                            ch)) {
                        bt[lane] = ch.t; bu[lane] = ch.u; bv[lane] = ch.v; btri[lane] = ch.tri_id;
                        best_t = svld1_f32(pg8, bt);
                        best_u = svld1_f32(pg8, bu);
                        best_v = svld1_f32(pg8, bv);
                        best_tri = svld1_u32(pg8, btri);
                        max_best_t = svmaxv_f32(pg8, best_t);
                    }
                    continue;
                }

                const svbool_t active_p = sve_mask_to_pred(pg8, cur.active_mask, bits8);
                for (uint32_t k = 0u; k < 8u; ++k) {
                    const uint32_t tid = blk.tri_id[k];
                    if (tid == 0xFFFFFFFFu) break;
                    const svfloat32_t e1x = svdup_f32(blk.e1x[k]);
                    const svfloat32_t e1y = svdup_f32(blk.e1y[k]);
                    const svfloat32_t e1z = svdup_f32(blk.e1z[k]);
                    const svfloat32_t e2x = svdup_f32(blk.e2x[k]);
                    const svfloat32_t e2y = svdup_f32(blk.e2y[k]);
                    const svfloat32_t e2z = svdup_f32(blk.e2z[k]);

                    const svfloat32_t px = svsub_f32_x(pg8, svmul_f32_x(pg8, dy, e2z), svmul_f32_x(pg8, dz, e2y));
                    const svfloat32_t py = svsub_f32_x(pg8, svmul_f32_x(pg8, dz, e2x), svmul_f32_x(pg8, dx, e2z));
                    const svfloat32_t pz = svsub_f32_x(pg8, svmul_f32_x(pg8, dx, e2y), svmul_f32_x(pg8, dy, e2x));
                    const svfloat32_t det = svadd_f32_x(pg8,
                        svadd_f32_x(pg8, svmul_f32_x(pg8, e1x, px), svmul_f32_x(pg8, e1y, py)),
                        svmul_f32_x(pg8, e1z, pz));
                    const svfloat32_t ad = sve_and_f32(pg8, det, abs_mask);
                    const svbool_t det_ok = svcmpge_f32(active_p, ad, v_eps);
                    if (!svptest_any(pg8, det_ok)) continue;

                    const svuint32_t sdet = svand_u32_x(pg8, svreinterpret_u32_f32(det), sign_mask);
                    const svfloat32_t tx = svsub_f32_x(pg8, ox, svdup_f32(blk.v0x[k]));
                    const svfloat32_t ty = svsub_f32_x(pg8, oy, svdup_f32(blk.v0y[k]));
                    const svfloat32_t tz = svsub_f32_x(pg8, oz, svdup_f32(blk.v0z[k]));
                    const svfloat32_t u_num = svadd_f32_x(pg8,
                        svadd_f32_x(pg8, svmul_f32_x(pg8, tx, px), svmul_f32_x(pg8, ty, py)),
                        svmul_f32_x(pg8, tz, pz));
                    const svfloat32_t su = sve_xor_f32(pg8, u_num, sdet);
                    svbool_t valid = svand_b_z(det_ok, svcmpge_f32(pg8, su, v_zero), svcmple_f32(pg8, su, ad));
                    if (!svptest_any(pg8, valid)) continue;

                    const svfloat32_t qx = svsub_f32_x(pg8, svmul_f32_x(pg8, ty, e1z), svmul_f32_x(pg8, tz, e1y));
                    const svfloat32_t qy = svsub_f32_x(pg8, svmul_f32_x(pg8, tz, e1x), svmul_f32_x(pg8, tx, e1z));
                    const svfloat32_t qz = svsub_f32_x(pg8, svmul_f32_x(pg8, tx, e1y), svmul_f32_x(pg8, ty, e1x));
                    const svfloat32_t v_num = svadd_f32_x(pg8,
                        svadd_f32_x(pg8, svmul_f32_x(pg8, dx, qx), svmul_f32_x(pg8, dy, qy)),
                        svmul_f32_x(pg8, dz, qz));
                    const svfloat32_t sv = sve_xor_f32(pg8, v_num, sdet);
                    valid = svand_b_z(valid, svcmpge_f32(pg8, sv, v_zero), svcmple_f32(pg8, svadd_f32_x(pg8, su, sv), ad));
                    if (!svptest_any(pg8, valid)) continue;

                    const svfloat32_t t_num = svadd_f32_x(pg8,
                        svadd_f32_x(pg8, svmul_f32_x(pg8, e2x, qx), svmul_f32_x(pg8, e2y, qy)),
                        svmul_f32_x(pg8, e2z, qz));
                    const svfloat32_t st = sve_xor_f32(pg8, t_num, sdet);
                    valid = svcmpge_f32(valid, st, v_zero);
                    if (!svptest_any(pg8, valid)) continue;

                    const svfloat32_t safe_det = svsel_f32(valid, det, v_one);
                    const svfloat32_t inv_det = svdiv_f32_x(pg8, v_one, safe_det);
                    const svfloat32_t t = svmul_f32_x(pg8, t_num, inv_det);
                    const svuint32_t v_tid = svdup_u32(tid);
                    const svbool_t closer = svorr_b_z(pg8,
                        svcmplt_f32(pg8, t, best_t),
                        svand_b_z(pg8, svcmpeq_f32(pg8, t, best_t), svcmpgt_u32(pg8, best_tri, v_tid)));
                    const svbool_t better = svand_b_z(valid, svcmpge_f32(pg8, t, v_tmin_tri), closer);
                    if (svptest_any(pg8, better)) {
                        const svfloat32_t u = svmul_f32_x(pg8, u_num, inv_det);
                        const svfloat32_t v = svmul_f32_x(pg8, v_num, inv_det);
                        best_t   = svsel_f32(better, t, best_t);
                        best_u   = svsel_f32(better, u, best_u);
                        best_v   = svsel_f32(better, v, best_v);
                        best_tri = svsel_u32(better, v_tid, best_tri);
                        max_best_t = svmaxv_f32(pg8, best_t);
                    }
                }
                continue;
            }

            const QBvh8Node& node = accel.qbvh8[cur.ref];
            const float sx = exp2_i8_sve(node.ex);
            const float sy = exp2_i8_sve(node.ey);
            const float sz = exp2_i8_sve(node.ez);
            uint32_t cand_mask = node.valid_mask;
            alignas(32) float f_tmins[8] = {-1e30f, -1e30f, -1e30f, -1e30f, -1e30f, -1e30f, -1e30f, -1e30f};

            if (use_frustum) {
                const svfloat32_t qxn = sve_load_u16_to_f32(pg8, node.qx[fx_neg]);
                const svfloat32_t qxp = sve_load_u16_to_f32(pg8, node.qx[fx_pos]);
                const float rdx = node.ox - co_x;
                svfloat32_t tmin = sve_min_f32(pg8,
                    svadd_f32_x(pg8, svdup_f32(rdx * ix_lo), svmul_f32_x(pg8, svdup_f32(sx * ix_lo), qxn)),
                    svadd_f32_x(pg8, svdup_f32(rdx * ix_hi), svmul_f32_x(pg8, svdup_f32(sx * ix_hi), qxn)));
                svfloat32_t tmax = sve_max_f32(pg8,
                    svadd_f32_x(pg8, svdup_f32(rdx * ix_lo), svmul_f32_x(pg8, svdup_f32(sx * ix_lo), qxp)),
                    svadd_f32_x(pg8, svdup_f32(rdx * ix_hi), svmul_f32_x(pg8, svdup_f32(sx * ix_hi), qxp)));

                const svfloat32_t qyn = sve_load_u16_to_f32(pg8, node.qy[fy_neg]);
                const svfloat32_t qyp = sve_load_u16_to_f32(pg8, node.qy[fy_pos]);
                const float rdy = node.oy - co_y;
                tmin = sve_max_f32(pg8, tmin, sve_min_f32(pg8,
                    svadd_f32_x(pg8, svdup_f32(rdy * iy_lo), svmul_f32_x(pg8, svdup_f32(sy * iy_lo), qyn)),
                    svadd_f32_x(pg8, svdup_f32(rdy * iy_hi), svmul_f32_x(pg8, svdup_f32(sy * iy_hi), qyn))));
                tmax = sve_min_f32(pg8, tmax, sve_max_f32(pg8,
                    svadd_f32_x(pg8, svdup_f32(rdy * iy_lo), svmul_f32_x(pg8, svdup_f32(sy * iy_lo), qyp)),
                    svadd_f32_x(pg8, svdup_f32(rdy * iy_hi), svmul_f32_x(pg8, svdup_f32(sy * iy_hi), qyp))));

                const svfloat32_t qzn = sve_load_u16_to_f32(pg8, node.qz[fz_neg]);
                const svfloat32_t qzp = sve_load_u16_to_f32(pg8, node.qz[fz_pos]);
                const float rdz = node.oz - co_z;
                tmin = sve_max_f32(pg8, tmin, sve_min_f32(pg8,
                    svadd_f32_x(pg8, svdup_f32(rdz * iz_lo), svmul_f32_x(pg8, svdup_f32(sz * iz_lo), qzn)),
                    svadd_f32_x(pg8, svdup_f32(rdz * iz_hi), svmul_f32_x(pg8, svdup_f32(sz * iz_hi), qzn))));
                tmax = sve_min_f32(pg8, tmax, sve_max_f32(pg8,
                    svadd_f32_x(pg8, svdup_f32(rdz * iz_lo), svmul_f32_x(pg8, svdup_f32(sz * iz_lo), qzp)),
                    svadd_f32_x(pg8, svdup_f32(rdz * iz_hi), svmul_f32_x(pg8, svdup_f32(sz * iz_hi), qzp))));

                const svfloat32_t tmin_c = sve_max_f32(pg8, tmin, v_tnear);
                const svbool_t f_hit = svand_b_z(pg8,
                    svcmpge_f32(pg8, tmax, tmin_c),
                    svcmplt_f32(pg8, tmin_c, svdup_f32(max_best_t)));
                cand_mask &= sve_movemask(pg8, f_hit, bits8);
                if (cand_mask == 0u) continue;
                svst1_f32(pg8, f_tmins, tmin_c);
            }

            SvePktStackItem hits[8]{};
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
                svfloat32_t tmin_v = svdup_f32(0.0f);
                const uint32_t m =
                    intersect_aabb_pkt_sve(pg8, bits8, bmin_x, bmax_x, bmin_y, bmax_y, bmin_z, bmax_z,
                                           ox, oy, oz, ix, iy, iz, best_t, tmin_v) & cur.active_mask;
                if (m != 0u) {
                    alignas(32) float t_arr[8];
                    svst1_f32(pg8, t_arr, tmin_v);
                    const uint32_t first_lane = zapt_ctz32(m);
                    const SvePktStackItem cand{decode_child8(node, c), m, t_arr[first_lane], f_tmins[c]};
                    uint32_t pos = n_hits++;
                    while (pos > 0u && hits[pos - 1u].sort_tmin < cand.sort_tmin) {
                        hits[pos] = hits[pos - 1u];
                        --pos;
                    }
                    hits[pos] = cand;
                }
            }
            for (uint32_t i = 0u; i < n_hits; ++i) {
                if (sp < 256u) stack[sp++] = hits[i];
            }
        }

        alignas(32) float out_t[8], out_u[8], out_v[8];
        alignas(32) uint32_t out_tri[8];
        svst1_f32(pg8, out_t, best_t);
        svst1_f32(pg8, out_u, best_u);
        svst1_f32(pg8, out_v, best_v);
        svst1_u32(pg8, out_tri, best_tri);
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

// ============================================================================
// Single-Ray CWBVH4 & CWBVH8 Traversal (VL-dispatched inside intersect_single_sve)
// ============================================================================
void intersect_single_qbvh4_sve(const AccelView& accel, const SingleRay& r, CompactHit& out_hit) {
    const svbool_t pg4 = svwhilelt_b32(0u, 4u);
    const svuint32_t bits4 = sve_lane_bits(pg4);
    const uint32_t sx_neg = (r.ix < 0.0f) ? 1u : 0u;
    const uint32_t sy_neg = (r.iy < 0.0f) ? 1u : 0u;
    const uint32_t sz_neg = (r.iz < 0.0f) ? 1u : 0u;
    const uint32_t sx_pos = sx_neg ^ 1u;
    const uint32_t sy_pos = sy_neg ^ 1u;
    const uint32_t sz_pos = sz_neg ^ 1u;

    const svfloat32_t ox = svdup_f32(r.ox);
    const svfloat32_t oy = svdup_f32(r.oy);
    const svfloat32_t oz = svdup_f32(r.oz);
    const svfloat32_t dx = svdup_f32(r.dx);
    const svfloat32_t dy = svdup_f32(r.dy);
    const svfloat32_t dz = svdup_f32(r.dz);
    const svfloat32_t v_tnear = svdup_f32(0.0001f);
    svfloat32_t v_best_t = svdup_f32(out_hit.t);

    SveWideStackItem stack[128];
    uint32_t sp = 0u;
    uint32_t cur_ref = 0u;
    float cur_tmin = -1e30f;

    while (true) {
        if (cur_tmin < out_hit.t) {
            if ((cur_ref & kWideLeafBit) != 0u) {
                const TriBlock4& blk = accel.tri_blocks4[cur_ref & ~kWideLeafBit];
                if (intersect_triblock4_single_sve(blk, pg4, bits4, ox, oy, oz, dx, dy, dz, out_hit)) {
                    v_best_t = svdup_f32(out_hit.t);
                }
            } else {
                const QBvh4Node& node = accel.qbvh4[cur_ref];
                const svfloat32_t px_v = svdup_f32((node.ox - r.ox) * r.ix);
                const svfloat32_t sx_v = svdup_f32(exp2_i8_sve(node.ex) * r.ix);
                svfloat32_t tmin = sve_max_f32(pg4, v_tnear,
                    svadd_f32_x(pg4, px_v, svmul_f32_x(pg4, sx_v, sve_load_u16_to_f32(pg4, node.qx[sx_neg]))));
                svfloat32_t tmax =
                    svadd_f32_x(pg4, px_v, svmul_f32_x(pg4, sx_v, sve_load_u16_to_f32(pg4, node.qx[sx_pos])));

                const svfloat32_t py_v = svdup_f32((node.oy - r.oy) * r.iy);
                const svfloat32_t sy_v = svdup_f32(exp2_i8_sve(node.ey) * r.iy);
                tmin = sve_max_f32(pg4, tmin,
                    svadd_f32_x(pg4, py_v, svmul_f32_x(pg4, sy_v, sve_load_u16_to_f32(pg4, node.qy[sy_neg]))));
                tmax = sve_min_f32(pg4, tmax,
                    svadd_f32_x(pg4, py_v, svmul_f32_x(pg4, sy_v, sve_load_u16_to_f32(pg4, node.qy[sy_pos]))));

                const svfloat32_t pz_v = svdup_f32((node.oz - r.oz) * r.iz);
                const svfloat32_t sz_v = svdup_f32(exp2_i8_sve(node.ez) * r.iz);
                tmin = sve_max_f32(pg4, tmin,
                    svadd_f32_x(pg4, pz_v, svmul_f32_x(pg4, sz_v, sve_load_u16_to_f32(pg4, node.qz[sz_neg]))));
                tmax = sve_min_f32(pg4, tmax,
                    svadd_f32_x(pg4, pz_v, svmul_f32_x(pg4, sz_v, sve_load_u16_to_f32(pg4, node.qz[sz_pos]))));

                const svbool_t hit_p = svand_b_z(pg4, svcmpge_f32(pg4, tmax, tmin), svcmplt_f32(pg4, tmin, v_best_t));
                uint32_t mask = sve_movemask(pg4, hit_p, bits4) & node.valid_mask;
                if (mask != 0u) {
                    const uint32_t l0 = zapt_ctz32(mask);
                    mask &= mask - 1u;
                    if (mask == 0u) {
                        cur_ref = decode_child4(node, l0);
                        cur_tmin = -1e30f;
                        continue;
                    }
                    alignas(16) float tmins[4];
                    svst1_f32(pg4, tmins, tmin);
                    const uint32_t l1 = zapt_ctz32(mask);
                    mask &= mask - 1u;
                    if (mask == 0u) {
                        const uint32_t r0 = decode_child4(node, l0);
                        const uint32_t r1 = decode_child4(node, l1);
                        const float t0 = tmins[l0];
                        const float t1 = tmins[l1];
                        if (t0 <= t1) {
                            if (sp < 128u) stack[sp++] = {r1, t1};
                            cur_ref = r0; cur_tmin = t0;
                        } else {
                            if (sp < 128u) stack[sp++] = {r0, t0};
                            cur_ref = r1; cur_tmin = t1;
                        }
                        continue;
                    }
                    SveWideStackItem hits[4];
                    hits[0] = {decode_child4(node, l0), tmins[l0]};
                    SveWideStackItem c1{decode_child4(node, l1), tmins[l1]};
                    if (hits[0].tmin < c1.tmin) { hits[1] = hits[0]; hits[0] = c1; }
                    else { hits[1] = c1; }
                    uint32_t n_hits = 2u;
                    while (mask != 0u) {
                        const uint32_t lane = zapt_ctz32(mask);
                        mask &= mask - 1u;
                        const SveWideStackItem cand{decode_child4(node, lane), tmins[lane]};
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
        if (sp == 0u) break;
        const SveWideStackItem next = stack[--sp];
        cur_ref = next.ref;
        cur_tmin = next.tmin;
    }
}

void intersect_single_qbvh8_sve(const AccelView& accel, const SingleRay& r, CompactHit& out_hit) {
    const svbool_t pg8 = svwhilelt_b32(0u, 8u);
    const svuint32_t bits8 = sve_lane_bits(pg8);
    const uint32_t sx_neg = (r.ix < 0.0f) ? 1u : 0u;
    const uint32_t sy_neg = (r.iy < 0.0f) ? 1u : 0u;
    const uint32_t sz_neg = (r.iz < 0.0f) ? 1u : 0u;
    const uint32_t sx_pos = sx_neg ^ 1u;
    const uint32_t sy_pos = sy_neg ^ 1u;
    const uint32_t sz_pos = sz_neg ^ 1u;

    const svfloat32_t ox = svdup_f32(r.ox);
    const svfloat32_t oy = svdup_f32(r.oy);
    const svfloat32_t oz = svdup_f32(r.oz);
    const svfloat32_t dx = svdup_f32(r.dx);
    const svfloat32_t dy = svdup_f32(r.dy);
    const svfloat32_t dz = svdup_f32(r.dz);
    const svfloat32_t v_tnear = svdup_f32(0.0001f);
    svfloat32_t v_best_t = svdup_f32(out_hit.t);

    SveWideStackItem stack[128];
    uint32_t sp = 0u;
    uint32_t cur_ref = 0u;
    float cur_tmin = -1e30f;

    while (true) {
        if (cur_tmin < out_hit.t) {
            if ((cur_ref & kWideLeafBit) != 0u) {
                const TriBlock8& blk = accel.tri_blocks8[cur_ref & ~kWideLeafBit];
                if (intersect_triblock8_single_sve(blk, pg8, bits8, ox, oy, oz, dx, dy, dz, out_hit)) {
                    v_best_t = svdup_f32(out_hit.t);
                }
            } else {
                const QBvh8Node& node = accel.qbvh8[cur_ref];
                const svfloat32_t px_v = svdup_f32((node.ox - r.ox) * r.ix);
                const svfloat32_t sx_v = svdup_f32(exp2_i8_sve(node.ex) * r.ix);
                svfloat32_t tmin = sve_max_f32(pg8, v_tnear,
                    svadd_f32_x(pg8, px_v, svmul_f32_x(pg8, sx_v, sve_load_u16_to_f32(pg8, node.qx[sx_neg]))));
                svfloat32_t tmax =
                    svadd_f32_x(pg8, px_v, svmul_f32_x(pg8, sx_v, sve_load_u16_to_f32(pg8, node.qx[sx_pos])));

                const svfloat32_t py_v = svdup_f32((node.oy - r.oy) * r.iy);
                const svfloat32_t sy_v = svdup_f32(exp2_i8_sve(node.ey) * r.iy);
                tmin = sve_max_f32(pg8, tmin,
                    svadd_f32_x(pg8, py_v, svmul_f32_x(pg8, sy_v, sve_load_u16_to_f32(pg8, node.qy[sy_neg]))));
                tmax = sve_min_f32(pg8, tmax,
                    svadd_f32_x(pg8, py_v, svmul_f32_x(pg8, sy_v, sve_load_u16_to_f32(pg8, node.qy[sy_pos]))));

                const svfloat32_t pz_v = svdup_f32((node.oz - r.oz) * r.iz);
                const svfloat32_t sz_v = svdup_f32(exp2_i8_sve(node.ez) * r.iz);
                tmin = sve_max_f32(pg8, tmin,
                    svadd_f32_x(pg8, pz_v, svmul_f32_x(pg8, sz_v, sve_load_u16_to_f32(pg8, node.qz[sz_neg]))));
                tmax = sve_min_f32(pg8, tmax,
                    svadd_f32_x(pg8, pz_v, svmul_f32_x(pg8, sz_v, sve_load_u16_to_f32(pg8, node.qz[sz_pos]))));

                const svbool_t hit_p = svand_b_z(pg8, svcmpge_f32(pg8, tmax, tmin), svcmplt_f32(pg8, tmin, v_best_t));
                uint32_t mask = sve_movemask(pg8, hit_p, bits8) & node.valid_mask;
                if (mask != 0u) {
                    const uint32_t l0 = zapt_ctz32(mask);
                    mask &= mask - 1u;
                    if (mask == 0u) {
                        cur_ref = decode_child8(node, l0);
                        cur_tmin = -1e30f;
                        continue;
                    }
                    alignas(32) float tmins[8];
                    svst1_f32(pg8, tmins, tmin);
                    const uint32_t l1 = zapt_ctz32(mask);
                    mask &= mask - 1u;
                    if (mask == 0u) {
                        const uint32_t r0 = decode_child8(node, l0);
                        const uint32_t r1 = decode_child8(node, l1);
                        const float t0 = tmins[l0];
                        const float t1 = tmins[l1];
                        if (t0 <= t1) {
                            if (sp < 128u) stack[sp++] = {r1, t1};
                            cur_ref = r0; cur_tmin = t0;
                        } else {
                            if (sp < 128u) stack[sp++] = {r0, t0};
                            cur_ref = r1; cur_tmin = t1;
                        }
                        continue;
                    }
                    SveWideStackItem hits[8];
                    hits[0] = {decode_child8(node, l0), tmins[l0]};
                    SveWideStackItem c1{decode_child8(node, l1), tmins[l1]};
                    if (hits[0].tmin < c1.tmin) { hits[1] = hits[0]; hits[0] = c1; }
                    else { hits[1] = c1; }
                    uint32_t n_hits = 2u;
                    while (mask != 0u) {
                        const uint32_t lane = zapt_ctz32(mask);
                        mask &= mask - 1u;
                        const SveWideStackItem cand{decode_child8(node, lane), tmins[lane]};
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
        if (sp == 0u) break;
        const SveWideStackItem next = stack[--sp];
        cur_ref = next.ref;
        cur_tmin = next.tmin;
    }
}

} // namespace

uint32_t query_sve_vl_bytes_sve() {
    return static_cast<uint32_t>(svcntb());
}

const char* kernel_isa_tag_sve() {
    if (svcntw() >= 8u) {
        return "ARM SVE-256+ [Per-Bucket VLA Predicated RayGen + 2-Way Continuous-Refill CWBVH8 + 8-Wide SVE BSDF]";
    }
    return "ARM SVE-128 [Per-Bucket VLA Predicated RayGen + 2-Way Continuous-Refill CWBVH4 + 4-Wide SVE BSDF]";
}

void intersect_packet_sve(const AccelView& accel, const PacketRay16& pkt, CompactHit* out_hits) {
    const uint32_t count = pkt.count;
    for (uint32_t i = 0u; i < count; ++i) {
        out_hits[i].t = 1e30f;
        out_hits[i].u = 0.0f;
        out_hits[i].v = 0.0f;
        out_hits[i].tri_id = 0xFFFFFFFFu;
    }
    if (count == 0u) return;

    if (svcntw() >= 8u && accel.qbvh8 != nullptr && accel.qbvh8_count > 0u) {
        intersect_packet_qbvh8_sve(accel, pkt, out_hits);
    } else if (accel.qbvh4 != nullptr && accel.qbvh4_count > 0u) {
        intersect_packet_qbvh4_sve(accel, pkt, out_hits);
    } else {
        for (uint32_t i = 0u; i < count; ++i) {
            const SingleRay sr{pkt.ox[i], pkt.oy[i], pkt.oz[i], pkt.dx[i], pkt.dy[i], pkt.dz[i], pkt.ix[i], pkt.iy[i], pkt.iz[i]};
            intersect_single_hot_scalar(accel, sr, out_hits[i]);
        }
    }
}

void intersect_single_sve(const AccelView& accel, const SingleRay& r, CompactHit& out_hit) {
    out_hit.t = 1e30f;
    out_hit.u = 0.0f;
    out_hit.v = 0.0f;
    out_hit.tri_id = 0xFFFFFFFFu;

    if (svcntw() >= 8u && accel.qbvh8 != nullptr && accel.qbvh8_count > 0u) {
        intersect_single_qbvh8_sve(accel, r, out_hit);
    } else if (accel.qbvh4 != nullptr && accel.qbvh4_count > 0u) {
        intersect_single_qbvh4_sve(accel, r, out_hit);
    } else {
        intersect_single_hot_scalar(accel, r, out_hit);
    }
}

namespace {

// ============================================================================
// V2.0 ARM64 SVE: 2-Way Continuous-Refill Pools (CWBVH4 for 128b, CWBVH8 for >=256b)
// ============================================================================
ZAPT_FORCE_INLINE void prefetch_ref4_sve(const AccelView& accel, uint32_t ref) {
    const char* p = ((ref & kWideLeafBit) != 0u)
        ? reinterpret_cast<const char*>(&accel.tri_blocks4[ref & ~kWideLeafBit])
        : reinterpret_cast<const char*>(&accel.qbvh4[ref]);
    sve_prefetch_l1(p);
}

ZAPT_FORCE_INLINE void prefetch_ref8_sve(const AccelView& accel, uint32_t ref) {
    const char* p = ((ref & kWideLeafBit) != 0u)
        ? reinterpret_cast<const char*>(&accel.tri_blocks8[ref & ~kWideLeafBit])
        : reinterpret_cast<const char*>(&accel.qbvh8[ref]);
    sve_prefetch_l1(p);
}

struct alignas(64) SvePoolRayState {
    // Cache Line 0 (exact 64 bytes): hot ray + closest hit + active cursor
    SingleRay r;         // 36 B
    CompactHit hit;      // 16 B
    uint32_t sp;         // 4 B
    uint32_t cur_ref;    // 4 B
    float cur_tmin;      // 4 B
    // Cache Line 1+: sign flags + compact traversal stack
    uint8_t sx_neg;
    uint8_t sy_neg;
    uint8_t sz_neg;
    uint8_t ray_idx;
    uint32_t pad;
    SveWideStackItem stack[96];
};

ZAPT_FORCE_INLINE bool step_ray_qbvh4_sve(
    const AccelView& accel,
    SvePoolRayState& st,
    svbool_t pg4,
    svuint32_t bits4,
    svfloat32_t v_tnear) {
    while (st.cur_tmin >= st.hit.t) {
        if (st.sp == 0u) return false;
        const SveWideStackItem next = st.stack[--st.sp];
        st.cur_ref = next.ref;
        st.cur_tmin = next.tmin;
    }

    const SingleRay& r = st.r;
    if ((st.cur_ref & kWideLeafBit) != 0u) {
        const TriBlock4& blk = accel.tri_blocks4[st.cur_ref & ~kWideLeafBit];
        (void)intersect_triblock4_single_sve(
            blk, pg4, bits4,
            svdup_f32(r.ox), svdup_f32(r.oy), svdup_f32(r.oz),
            svdup_f32(r.dx), svdup_f32(r.dy), svdup_f32(r.dz),
            st.hit);
        while (st.sp > 0u) {
            const SveWideStackItem next = st.stack[--st.sp];
            if (next.tmin < st.hit.t) {
                st.cur_ref = next.ref;
                st.cur_tmin = next.tmin;
                prefetch_ref4_sve(accel, st.cur_ref);
                return true;
            }
        }
        return false;
    }

    const QBvh4Node& node = accel.qbvh4[st.cur_ref];
    const uint32_t sx_neg = st.sx_neg, sy_neg = st.sy_neg, sz_neg = st.sz_neg;
    const uint32_t sx_pos = sx_neg ^ 1u, sy_pos = sy_neg ^ 1u, sz_pos = sz_neg ^ 1u;
    const svfloat32_t v_best_t = svdup_f32(st.hit.t);

    const svfloat32_t px_v = svdup_f32((node.ox - r.ox) * r.ix);
    const svfloat32_t sx_v = svdup_f32(exp2_i8_sve(node.ex) * r.ix);
    svfloat32_t tmin = sve_max_f32(pg4, v_tnear,
        svadd_f32_x(pg4, px_v, svmul_f32_x(pg4, sx_v, sve_load_u16_to_f32(pg4, node.qx[sx_neg]))));
    svfloat32_t tmax =
        svadd_f32_x(pg4, px_v, svmul_f32_x(pg4, sx_v, sve_load_u16_to_f32(pg4, node.qx[sx_pos])));

    const svfloat32_t py_v = svdup_f32((node.oy - r.oy) * r.iy);
    const svfloat32_t sy_v = svdup_f32(exp2_i8_sve(node.ey) * r.iy);
    tmin = sve_max_f32(pg4, tmin,
        svadd_f32_x(pg4, py_v, svmul_f32_x(pg4, sy_v, sve_load_u16_to_f32(pg4, node.qy[sy_neg]))));
    tmax = sve_min_f32(pg4, tmax,
        svadd_f32_x(pg4, py_v, svmul_f32_x(pg4, sy_v, sve_load_u16_to_f32(pg4, node.qy[sy_pos]))));

    const svfloat32_t pz_v = svdup_f32((node.oz - r.oz) * r.iz);
    const svfloat32_t sz_v = svdup_f32(exp2_i8_sve(node.ez) * r.iz);
    tmin = sve_max_f32(pg4, tmin,
        svadd_f32_x(pg4, pz_v, svmul_f32_x(pg4, sz_v, sve_load_u16_to_f32(pg4, node.qz[sz_neg]))));
    tmax = sve_min_f32(pg4, tmax,
        svadd_f32_x(pg4, pz_v, svmul_f32_x(pg4, sz_v, sve_load_u16_to_f32(pg4, node.qz[sz_pos]))));

    const svbool_t hit_p = svand_b_z(pg4, svcmpge_f32(pg4, tmax, tmin), svcmplt_f32(pg4, tmin, v_best_t));
    uint32_t mask = sve_movemask(pg4, hit_p, bits4) & node.valid_mask;
    if (mask != 0u) {
        const uint32_t l0 = zapt_ctz32(mask);
        mask &= mask - 1u;
        if (mask == 0u) {
            st.cur_ref = decode_child4(node, l0);
            st.cur_tmin = -1e30f;
            prefetch_ref4_sve(accel, st.cur_ref);
            return true;
        }
        alignas(16) float tmins[4];
        svst1_f32(pg4, tmins, tmin);
        const uint32_t l1 = zapt_ctz32(mask);
        mask &= mask - 1u;
        if (mask == 0u) {
            const uint32_t r0 = decode_child4(node, l0);
            const uint32_t r1 = decode_child4(node, l1);
            const float t0 = tmins[l0], t1 = tmins[l1];
            if (t0 <= t1) {
                if (st.sp < 96u) st.stack[st.sp++] = {r1, t1};
                st.cur_ref = r0; st.cur_tmin = t0;
            } else {
                if (st.sp < 96u) st.stack[st.sp++] = {r0, t0};
                st.cur_ref = r1; st.cur_tmin = t1;
            }
            prefetch_ref4_sve(accel, st.cur_ref);
            return true;
        }
        SveWideStackItem hits[4];
        hits[0] = {decode_child4(node, l0), tmins[l0]};
        const SveWideStackItem c1{decode_child4(node, l1), tmins[l1]};
        if (hits[0].tmin < c1.tmin) { hits[1] = hits[0]; hits[0] = c1; }
        else { hits[1] = c1; }
        uint32_t n_hits = 2u;
        while (mask != 0u) {
            const uint32_t lane = zapt_ctz32(mask);
            mask &= mask - 1u;
            const SveWideStackItem cand{decode_child4(node, lane), tmins[lane]};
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
        prefetch_ref4_sve(accel, st.cur_ref);
        return true;
    }

    while (st.sp > 0u) {
        const SveWideStackItem next = st.stack[--st.sp];
        if (next.tmin < st.hit.t) {
            st.cur_ref = next.ref;
            st.cur_tmin = next.tmin;
            prefetch_ref4_sve(accel, st.cur_ref);
            return true;
        }
    }
    return false;
}

ZAPT_FORCE_INLINE bool step_ray_qbvh8_sve(
    const AccelView& accel,
    SvePoolRayState& st,
    svbool_t pg8,
    svuint32_t bits8,
    svfloat32_t v_tnear) {
    while (st.cur_tmin >= st.hit.t) {
        if (st.sp == 0u) return false;
        const SveWideStackItem next = st.stack[--st.sp];
        st.cur_ref = next.ref;
        st.cur_tmin = next.tmin;
    }

    const SingleRay& r = st.r;
    if ((st.cur_ref & kWideLeafBit) != 0u) {
        const TriBlock8& blk = accel.tri_blocks8[st.cur_ref & ~kWideLeafBit];
        (void)intersect_triblock8_single_sve(
            blk, pg8, bits8,
            svdup_f32(r.ox), svdup_f32(r.oy), svdup_f32(r.oz),
            svdup_f32(r.dx), svdup_f32(r.dy), svdup_f32(r.dz),
            st.hit);
        while (st.sp > 0u) {
            const SveWideStackItem next = st.stack[--st.sp];
            if (next.tmin < st.hit.t) {
                st.cur_ref = next.ref;
                st.cur_tmin = next.tmin;
                prefetch_ref8_sve(accel, st.cur_ref);
                return true;
            }
        }
        return false;
    }

    const QBvh8Node& node = accel.qbvh8[st.cur_ref];
    const uint32_t sx_neg = st.sx_neg, sy_neg = st.sy_neg, sz_neg = st.sz_neg;
    const uint32_t sx_pos = sx_neg ^ 1u, sy_pos = sy_neg ^ 1u, sz_pos = sz_neg ^ 1u;
    const svfloat32_t v_best_t = svdup_f32(st.hit.t);

    const svfloat32_t px_v = svdup_f32((node.ox - r.ox) * r.ix);
    const svfloat32_t sx_v = svdup_f32(exp2_i8_sve(node.ex) * r.ix);
    svfloat32_t tmin = sve_max_f32(pg8, v_tnear,
        svadd_f32_x(pg8, px_v, svmul_f32_x(pg8, sx_v, sve_load_u16_to_f32(pg8, node.qx[sx_neg]))));
    svfloat32_t tmax =
        svadd_f32_x(pg8, px_v, svmul_f32_x(pg8, sx_v, sve_load_u16_to_f32(pg8, node.qx[sx_pos])));

    const svfloat32_t py_v = svdup_f32((node.oy - r.oy) * r.iy);
    const svfloat32_t sy_v = svdup_f32(exp2_i8_sve(node.ey) * r.iy);
    tmin = sve_max_f32(pg8, tmin,
        svadd_f32_x(pg8, py_v, svmul_f32_x(pg8, sy_v, sve_load_u16_to_f32(pg8, node.qy[sy_neg]))));
    tmax = sve_min_f32(pg8, tmax,
        svadd_f32_x(pg8, py_v, svmul_f32_x(pg8, sy_v, sve_load_u16_to_f32(pg8, node.qy[sy_pos]))));

    const svfloat32_t pz_v = svdup_f32((node.oz - r.oz) * r.iz);
    const svfloat32_t sz_v = svdup_f32(exp2_i8_sve(node.ez) * r.iz);
    tmin = sve_max_f32(pg8, tmin,
        svadd_f32_x(pg8, pz_v, svmul_f32_x(pg8, sz_v, sve_load_u16_to_f32(pg8, node.qz[sz_neg]))));
    tmax = sve_min_f32(pg8, tmax,
        svadd_f32_x(pg8, pz_v, svmul_f32_x(pg8, sz_v, sve_load_u16_to_f32(pg8, node.qz[sz_pos]))));

    const svbool_t hit_p = svand_b_z(pg8, svcmpge_f32(pg8, tmax, tmin), svcmplt_f32(pg8, tmin, v_best_t));
    uint32_t mask = sve_movemask(pg8, hit_p, bits8) & node.valid_mask;
    if (mask != 0u) {
        const uint32_t l0 = zapt_ctz32(mask);
        mask &= mask - 1u;
        if (mask == 0u) {
            st.cur_ref = decode_child8(node, l0);
            st.cur_tmin = -1e30f;
            prefetch_ref8_sve(accel, st.cur_ref);
            return true;
        }
        alignas(32) float tmins[8];
        svst1_f32(pg8, tmins, tmin);
        const uint32_t l1 = zapt_ctz32(mask);
        mask &= mask - 1u;
        if (mask == 0u) {
            const uint32_t r0 = decode_child8(node, l0);
            const uint32_t r1 = decode_child8(node, l1);
            const float t0 = tmins[l0], t1 = tmins[l1];
            if (t0 <= t1) {
                if (st.sp < 96u) st.stack[st.sp++] = {r1, t1};
                st.cur_ref = r0; st.cur_tmin = t0;
            } else {
                if (st.sp < 96u) st.stack[st.sp++] = {r0, t0};
                st.cur_ref = r1; st.cur_tmin = t1;
            }
            prefetch_ref8_sve(accel, st.cur_ref);
            return true;
        }
        SveWideStackItem hits[8];
        hits[0] = {decode_child8(node, l0), tmins[l0]};
        const SveWideStackItem c1{decode_child8(node, l1), tmins[l1]};
        if (hits[0].tmin < c1.tmin) { hits[1] = hits[0]; hits[0] = c1; }
        else { hits[1] = c1; }
        uint32_t n_hits = 2u;
        while (mask != 0u) {
            const uint32_t lane = zapt_ctz32(mask);
            mask &= mask - 1u;
            const SveWideStackItem cand{decode_child8(node, lane), tmins[lane]};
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
        prefetch_ref8_sve(accel, st.cur_ref);
        return true;
    }

    while (st.sp > 0u) {
        const SveWideStackItem next = st.stack[--st.sp];
        if (next.tmin < st.hit.t) {
            st.cur_ref = next.ref;
            st.cur_tmin = next.tmin;
            prefetch_ref8_sve(accel, st.cur_ref);
            return true;
        }
    }
    return false;
}

ZAPT_NOINLINE void intersect_pool2_sve(
    const AccelView& accel,
    bool use_wide8,
    const float* ox, const float* oy, const float* oz,
    const float* dx, const float* dy, const float* dz,
    const float* ix, const float* iy, const float* iz,
    uint32_t n_act,
    CompactHit* out_hits) {
    if (n_act == 0u) return;
    if (n_act == 1u) {
        const SingleRay sr{ox[0], oy[0], oz[0], dx[0], dy[0], dz[0], ix[0], iy[0], iz[0]};
        intersect_single_sve(accel, sr, out_hits[0]);
        return;
    }

    const svfloat32_t v_tnear = svdup_f32(0.0001f);
    SvePoolRayState s0;
    SvePoolRayState s1;

    auto init_slot = [&](SvePoolRayState& st, uint32_t ri) {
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

    SvePoolRayState* cur_st = &s0;
    SvePoolRayState* alt_st = &s1;

    if (use_wide8) {
        const svbool_t pg8 = svwhilelt_b32(0u, 8u);
        const svuint32_t bits8 = sve_lane_bits(pg8);
        while (true) {
            if (!step_ray_qbvh8_sve(accel, *cur_st, pg8, bits8, v_tnear)) {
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
                SvePoolRayState* tmp = cur_st;
                cur_st = alt_st;
                alt_st = tmp;
            }
        }
    } else {
        const svbool_t pg4 = svwhilelt_b32(0u, 4u);
        const svuint32_t bits4 = sve_lane_bits(pg4);
        while (true) {
            if (!step_ray_qbvh4_sve(accel, *cur_st, pg4, bits4, v_tnear)) {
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
                SvePoolRayState* tmp = cur_st;
                cur_st = alt_st;
                alt_st = tmp;
            }
        }
    }
}

// ============================================================================
// VLA Bit-Exact (0-ULP) SVE Math Primitives (serves 4-wide, 8-wide, 16-wide)
// ============================================================================
inline svfloat32_t sve_safe_inv(svbool_t pg, svfloat32_t c) {
    const svuint32_t abs_mask  = svdup_u32(0x7FFFFFFFu);
    const svuint32_t sign_mask = svdup_u32(0x80000000u);
    const svbool_t tiny = svcmplt_f32(pg, sve_and_f32(pg, c, abs_mask), svdup_f32(1e-8f));
    const svfloat32_t fallback = svreinterpret_f32_u32(
        svorr_u32_x(pg,
            svand_u32_x(pg, svreinterpret_u32_f32(c), sign_mask),
            svreinterpret_u32_f32(svdup_f32(1e8f))));
    const svfloat32_t v_one = svdup_f32(1.0f);
    const svfloat32_t safe_c = svsel_f32(tiny, v_one, c);
    return svsel_f32(tiny, fallback, svdiv_f32_x(pg, v_one, safe_c));
}

inline svfloat32_t sve_dot(svbool_t pg,
                           svfloat32_t ax, svfloat32_t ay, svfloat32_t az,
                           svfloat32_t bx, svfloat32_t by, svfloat32_t bz) {
    return svadd_f32_x(pg,
        svadd_f32_x(pg, svmul_f32_x(pg, ax, bx), svmul_f32_x(pg, ay, by)),
        svmul_f32_x(pg, az, bz));
}

inline void sve_cross(svbool_t pg,
                      svfloat32_t ax, svfloat32_t ay, svfloat32_t az,
                      svfloat32_t bx, svfloat32_t by, svfloat32_t bz,
                      svfloat32_t& cx, svfloat32_t& cy, svfloat32_t& cz) {
    cx = svsub_f32_x(pg, svmul_f32_x(pg, ay, bz), svmul_f32_x(pg, az, by));
    cy = svsub_f32_x(pg, svmul_f32_x(pg, az, bx), svmul_f32_x(pg, ax, bz));
    cz = svsub_f32_x(pg, svmul_f32_x(pg, ax, by), svmul_f32_x(pg, ay, bx));
}

inline void sve_normalize(svbool_t pg,
                          svfloat32_t vx, svfloat32_t vy, svfloat32_t vz,
                          svfloat32_t& ox, svfloat32_t& oy, svfloat32_t& oz) {
    const svfloat32_t v_one = svdup_f32(1.0f);
    const svfloat32_t v_zero = svdup_f32(0.0f);
    const svfloat32_t lsq = sve_dot(pg, vx, vy, vz, vx, vy, vz);
    const svbool_t ok = svcmpgt_f32(pg, lsq, svdup_f32(1e-20f));
    const svfloat32_t safe_lsq = svsel_f32(ok, lsq, v_one);
    const svfloat32_t inv_len = svdiv_f32_x(pg, v_one, svsqrt_f32_x(pg, safe_lsq));
    ox = svsel_f32(ok, svmul_f32_x(pg, vx, inv_len), v_zero);
    oy = svsel_f32(ok, svmul_f32_x(pg, vy, inv_len), v_one);
    oz = svsel_f32(ok, svmul_f32_x(pg, vz, inv_len), v_zero);
}

inline void sve_build_onb(svbool_t pg,
                          svfloat32_t nx, svfloat32_t ny, svfloat32_t nz,
                          svfloat32_t& tx, svfloat32_t& ty, svfloat32_t& tz,
                          svfloat32_t& bx, svfloat32_t& by, svfloat32_t& bz) {
    const svuint32_t abs_mask = svdup_u32(0x7FFFFFFFu);
    const svfloat32_t v_zero = svdup_f32(0.0f);
    const svfloat32_t v_one = svdup_f32(1.0f);
    const svbool_t high_x = svcmpgt_f32(pg, sve_and_f32(pg, nx, abs_mask), svdup_f32(0.9f));
    const svfloat32_t ax = svsel_f32(high_x, v_zero, v_one);
    const svfloat32_t ay = svsel_f32(high_x, v_one, v_zero);
    svfloat32_t rtx{}, rty{}, rtz{};
    sve_cross(pg, ax, ay, v_zero, nx, ny, nz, rtx, rty, rtz);
    sve_normalize(pg, rtx, rty, rtz, tx, ty, tz);
    sve_cross(pg, nx, ny, nz, tx, ty, tz, bx, by, bz);
}

inline void sve_reflect(svbool_t pg,
                        svfloat32_t vx, svfloat32_t vy, svfloat32_t vz,
                        svfloat32_t nx, svfloat32_t ny, svfloat32_t nz,
                        svfloat32_t& rx, svfloat32_t& ry, svfloat32_t& rz) {
    const svfloat32_t s = svmul_f32_x(pg, svdup_f32(2.0f), sve_dot(pg, vx, vy, vz, nx, ny, nz));
    rx = svsub_f32_x(pg, vx, svmul_f32_x(pg, nx, s));
    ry = svsub_f32_x(pg, vy, svmul_f32_x(pg, ny, s));
    rz = svsub_f32_x(pg, vz, svmul_f32_x(pg, nz, s));
}

inline svfloat32_t sve_schlick_fresnel(svbool_t pg, svfloat32_t cos_theta, svfloat32_t ior) {
    const svfloat32_t v_one = svdup_f32(1.0f);
    const svfloat32_t v_zero = svdup_f32(0.0f);
    svfloat32_t r0 = svdiv_f32_x(pg, svsub_f32_x(pg, v_one, ior), svadd_f32_x(pg, v_one, ior));
    r0 = svmul_f32_x(pg, r0, r0);
    const svfloat32_t m = sve_min_f32(pg, v_one, sve_max_f32(pg, v_zero, svsub_f32_x(pg, v_one, cos_theta)));
    const svfloat32_t m2 = svmul_f32_x(pg, m, m);
    const svfloat32_t m5 = svmul_f32_x(pg, svmul_f32_x(pg, m2, m2), m);
    return svadd_f32_x(pg, r0, svmul_f32_x(pg, svsub_f32_x(pg, v_one, r0), m5));
}

inline void sve_refract(svbool_t pg,
                        svfloat32_t uvx, svfloat32_t uvy, svfloat32_t uvz,
                        svfloat32_t nx, svfloat32_t ny, svfloat32_t nz,
                        svfloat32_t ratio,
                        svfloat32_t& rx, svfloat32_t& ry, svfloat32_t& rz) {
    const svuint32_t sign_mask = svdup_u32(0x80000000u);
    const svfloat32_t v_one = svdup_f32(1.0f);
    const svfloat32_t v_zero = svdup_f32(0.0f);
    const svfloat32_t nuvx = sve_xor_f32(pg, uvx, sign_mask);
    const svfloat32_t nuvy = sve_xor_f32(pg, uvy, sign_mask);
    const svfloat32_t nuvz = sve_xor_f32(pg, uvz, sign_mask);
    const svfloat32_t cos_theta = sve_min_f32(pg, sve_dot(pg, nuvx, nuvy, nuvz, nx, ny, nz), v_one);
    const svfloat32_t px = svmul_f32_x(pg, svadd_f32_x(pg, uvx, svmul_f32_x(pg, nx, cos_theta)), ratio);
    const svfloat32_t py = svmul_f32_x(pg, svadd_f32_x(pg, uvy, svmul_f32_x(pg, ny, cos_theta)), ratio);
    const svfloat32_t pz = svmul_f32_x(pg, svadd_f32_x(pg, uvz, svmul_f32_x(pg, nz, cos_theta)), ratio);
    const svfloat32_t k = sve_max_f32(pg, v_zero, svsub_f32_x(pg, v_one, sve_dot(pg, px, py, pz, px, py, pz)));
    const svfloat32_t neg_sqrt_k = sve_xor_f32(pg, svsqrt_f32_x(pg, k), sign_mask);
    const svfloat32_t sx = svadd_f32_x(pg, px, svmul_f32_x(pg, nx, neg_sqrt_k));
    const svfloat32_t sy = svadd_f32_x(pg, py, svmul_f32_x(pg, ny, neg_sqrt_k));
    const svfloat32_t sz = svadd_f32_x(pg, pz, svmul_f32_x(pg, nz, neg_sqrt_k));
    sve_normalize(pg, sx, sy, sz, rx, ry, rz);
}

inline void sve_det_sincos(svbool_t pg, svfloat32_t vx, svfloat32_t& out_s, svfloat32_t& out_c) {
    const svfloat32_t kf = svrintm_f32_x(pg, svadd_f32_x(pg,
        svmul_f32_x(pg, vx, svdup_f32(0.63661977236758134308f)), svdup_f32(0.5f)));
    const svuint32_t qu = svreinterpret_u32_s32(svcvt_s32_f32_x(pg, kf));
    const svfloat32_t r = svsub_f32_x(pg,
        svsub_f32_x(pg,
            svsub_f32_x(pg, vx, svmul_f32_x(pg, kf, svdup_f32(1.5703125f))),
            svmul_f32_x(pg, kf, svdup_f32(4.837512969970703e-4f))),
        svmul_f32_x(pg, kf, svdup_f32(7.549789948768648e-8f)));
    const svfloat32_t r2 = svmul_f32_x(pg, r, r);

    const svfloat32_t sp = svadd_f32_x(pg, r, svmul_f32_x(pg, svmul_f32_x(pg, r, r2),
        svadd_f32_x(pg, svdup_f32(-1.66666667e-1f),
            svmul_f32_x(pg, r2, svadd_f32_x(pg, svdup_f32(8.33333333e-3f),
                svmul_f32_x(pg, r2, svadd_f32_x(pg, svdup_f32(-1.98412698e-4f),
                    svmul_f32_x(pg, r2, svdup_f32(2.75573192e-6f)))))))));
    const svfloat32_t cp = svadd_f32_x(pg, svdup_f32(1.0f), svmul_f32_x(pg, r2,
        svadd_f32_x(pg, svdup_f32(-0.5f),
            svmul_f32_x(pg, r2, svadd_f32_x(pg, svdup_f32(4.16666667e-2f),
                svmul_f32_x(pg, r2, svadd_f32_x(pg, svdup_f32(-1.38888889e-3f),
                    svmul_f32_x(pg, r2, svdup_f32(2.48015873e-5f)))))))));

    const svuint32_t u1 = svdup_u32(1u);
    const svuint32_t u2 = svdup_u32(2u);
    const svbool_t swap_m = svcmpeq_n_u32(pg, svand_u32_x(pg, qu, u1), 1u);
    const svfloat32_t sin_mag = svsel_f32(swap_m, cp, sp);
    const svfloat32_t cos_mag = svsel_f32(swap_m, sp, cp);

    const svuint32_t sin_sign = svlsl_n_u32_x(pg, svand_u32_x(pg, qu, u2), 30u);
    const svuint32_t cos_sign = svlsl_n_u32_x(pg, svand_u32_x(pg, svadd_u32_x(pg, qu, u1), u2), 30u);

    out_s = sve_xor_f32(pg, sin_mag, sin_sign);
    out_c = sve_xor_f32(pg, cos_mag, cos_sign);
}

inline void generate_primary_packet_sve(
    const CameraPod& cam,
    const float* px_f, const float* py_f,
    const float* jx_f, const float* jy_f,
    uint32_t n_lanes,
    PacketRay16& pkt) {
    const svfloat32_t v_ox = svdup_f32(cam.pos_x);
    const svfloat32_t v_oy = svdup_f32(cam.pos_y);
    const svfloat32_t v_oz = svdup_f32(cam.pos_z);
    const svfloat32_t v_fx = svdup_f32(cam.fwd_x);
    const svfloat32_t v_fy = svdup_f32(cam.fwd_y);
    const svfloat32_t v_fz = svdup_f32(cam.fwd_z);
    const svfloat32_t v_rx = svdup_f32(cam.right_x);
    const svfloat32_t v_ry = svdup_f32(cam.right_y);
    const svfloat32_t v_rz = svdup_f32(cam.right_z);
    const svfloat32_t v_ux = svdup_f32(cam.up_x);
    const svfloat32_t v_uy = svdup_f32(cam.up_y);
    const svfloat32_t v_uz = svdup_f32(cam.up_z);
    const svfloat32_t v_inv_w = svdup_f32(cam.inv_w);
    const svfloat32_t v_inv_h = svdup_f32(cam.inv_h);
    const svfloat32_t v_hw = svdup_f32(cam.half_w);
    const svfloat32_t v_hh = svdup_f32(cam.half_h);
    const svfloat32_t v_one = svdup_f32(1.0f);
    const svfloat32_t v_two = svdup_f32(2.0f);

    const uint32_t step = static_cast<uint32_t>(svcntw());
    for (uint32_t base = 0u; base < n_lanes; base += step) {
        const svbool_t pg = svwhilelt_b32(base, n_lanes);
        const svfloat32_t u = svmul_f32_x(pg, svadd_f32_x(pg, svld1_f32(pg, px_f + base), svld1_f32(pg, jx_f + base)), v_inv_w);
        const svfloat32_t v = svmul_f32_x(pg, svadd_f32_x(pg, svld1_f32(pg, py_f + base), svld1_f32(pg, jy_f + base)), v_inv_h);
        const svfloat32_t sx = svmul_f32_x(pg, svsub_f32_x(pg, svmul_f32_x(pg, v_two, u), v_one), v_hw);
        const svfloat32_t sy = svmul_f32_x(pg, svsub_f32_x(pg, v_one, svmul_f32_x(pg, v_two, v)), v_hh);

        const svfloat32_t dx = svadd_f32_x(pg, svadd_f32_x(pg, v_fx, svmul_f32_x(pg, v_rx, sx)), svmul_f32_x(pg, v_ux, sy));
        const svfloat32_t dy = svadd_f32_x(pg, svadd_f32_x(pg, v_fy, svmul_f32_x(pg, v_ry, sx)), svmul_f32_x(pg, v_uy, sy));
        const svfloat32_t dz = svadd_f32_x(pg, svadd_f32_x(pg, v_fz, svmul_f32_x(pg, v_rz, sx)), svmul_f32_x(pg, v_uz, sy));

        svfloat32_t ndx{}, ndy{}, ndz{};
        sve_normalize(pg, dx, dy, dz, ndx, ndy, ndz);

        svst1_f32(pg, pkt.ox + base, v_ox);
        svst1_f32(pg, pkt.oy + base, v_oy);
        svst1_f32(pg, pkt.oz + base, v_oz);
        svst1_f32(pg, pkt.dx + base, ndx);
        svst1_f32(pg, pkt.dy + base, ndy);
        svst1_f32(pg, pkt.dz + base, ndz);
        svst1_f32(pg, pkt.ix + base, sve_safe_inv(pg, ndx));
        svst1_f32(pg, pkt.iy + base, sve_safe_inv(pg, ndy));
        svst1_f32(pg, pkt.iz + base, sve_safe_inv(pg, ndz));
    }
}

// ============================================================================
// Unified VLA Vectorized BSDF Batch Shader (4-wide on 128b, 8-wide on >=256b)
// ============================================================================
struct alignas(64) SveShadeIn {
    float ox[8], oy[8], oz[8];
    float dx[8], dy[8], dz[8];
    float tpx[8], tpy[8], tpz[8];
    float ht[8], hu[8], hv[8];
    uint32_t tri_id[8];
    uint8_t src_slot[8];
    uint32_t count;
};

struct alignas(64) SveShadeOut {
    float nox[8], noy[8], noz[8];
    float ndx[8], ndy[8], ndz[8];
    float nix[8], niy[8], niz[8];
    float tpx[8], tpy[8], tpz[8];
    uint32_t alive_mask;
};

inline void sve_shade_batch(
    const BucketTaskPod& task,
    uint32_t batch_cap,
    const SveShadeIn& in,
    PodPcg32* rngs_by_slot,
    PodVec3* tile_accum,
    SveShadeOut& out) {
    const uint32_t n = in.count;
    out.alive_mask = 0u;
    if (n == 0u) return;

    alignas(64) float n0x[8]{}, n0y[8]{}, n0z[8]{};
    alignas(64) float n1x[8]{}, n1y[8]{}, n1z[8]{};
    alignas(64) float n2x[8]{}, n2y[8]{}, n2z[8]{};
    alignas(64) float bcx[8]{}, bcy[8]{}, bcz[8]{};
    alignas(64) float rough[8]{}, ior_a[8]{};
    alignas(64) float r1_a[8]{}, r2_a[8]{};
    int32_t tex_id[8]{};
    uint32_t m_matte = 0u, m_metal = 0u, m_glass = 0u, m_emit = 0u, m_tex = 0u;

    for (uint32_t k = 0u; k < n; ++k) {
        if (k + 1u < n) {
            sve_prefetch_l1(&task.cold_shade[in.tri_id[k + 1u]]);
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

    for (uint32_t k = n; k < batch_cap; ++k) {
        n0y[k] = 1.0f; ior_a[k] = 1.5f; rough[k] = 0.2f;
    }

    const svbool_t pg = svwhilelt_b32(0u, batch_cap);
    const svuint32_t lane_bits = sve_lane_bits(pg);
    const svfloat32_t v_one = svdup_f32(1.0f);
    const svfloat32_t v_zero = svdup_f32(0.0f);
    const svuint32_t sign_mask = svdup_u32(0x80000000u);
    const svfloat32_t v_eps_off = svdup_f32(0.0005f);

    const svfloat32_t hu = svld1_f32(pg, in.hu);
    const svfloat32_t hv = svld1_f32(pg, in.hv);
    const svfloat32_t hw = svsub_f32_x(pg, svsub_f32_x(pg, v_one, hu), hv);

    const svfloat32_t inx = svadd_f32_x(pg, svadd_f32_x(pg, svmul_f32_x(pg, svld1_f32(pg, n0x), hw), svmul_f32_x(pg, svld1_f32(pg, n1x), hu)), svmul_f32_x(pg, svld1_f32(pg, n2x), hv));
    const svfloat32_t iny = svadd_f32_x(pg, svadd_f32_x(pg, svmul_f32_x(pg, svld1_f32(pg, n0y), hw), svmul_f32_x(pg, svld1_f32(pg, n1y), hu)), svmul_f32_x(pg, svld1_f32(pg, n2y), hv));
    const svfloat32_t inz = svadd_f32_x(pg, svadd_f32_x(pg, svmul_f32_x(pg, svld1_f32(pg, n0z), hw), svmul_f32_x(pg, svld1_f32(pg, n1z), hu)), svmul_f32_x(pg, svld1_f32(pg, n2z), hv));
    svfloat32_t nx{}, ny{}, nz{};
    sve_normalize(pg, inx, iny, inz, nx, ny, nz);

    const svfloat32_t rdx = svld1_f32(pg, in.dx);
    const svfloat32_t rdy = svld1_f32(pg, in.dy);
    const svfloat32_t rdz = svld1_f32(pg, in.dz);
    const svbool_t front_face = svcmplt_f32(pg, sve_dot(pg, rdx, rdy, rdz, nx, ny, nz), v_zero);
    const svfloat32_t ffnx = svsel_f32(front_face, nx, sve_xor_f32(pg, nx, sign_mask));
    const svfloat32_t ffny = svsel_f32(front_face, ny, sve_xor_f32(pg, ny, sign_mask));
    const svfloat32_t ffnz = svsel_f32(front_face, nz, sve_xor_f32(pg, nz, sign_mask));

    const svfloat32_t ht = svld1_f32(pg, in.ht);
    const svfloat32_t hpx = svadd_f32_x(pg, svld1_f32(pg, in.ox), svmul_f32_x(pg, rdx, ht));
    const svfloat32_t hpy = svadd_f32_x(pg, svld1_f32(pg, in.oy), svmul_f32_x(pg, rdy, ht));
    const svfloat32_t hpz = svadd_f32_x(pg, svld1_f32(pg, in.oz), svmul_f32_x(pg, rdz, ht));

    if (m_tex != 0u) {
        alignas(64) float u0a[8]{}, u1a[8]{}, u2a[8]{};
        alignas(64) float v0a[8]{}, v1a[8]{}, v2a[8]{};
        uint32_t tgm = m_tex;
        while (tgm != 0u) {
            const uint32_t k = zapt_ctz32(tgm);
            tgm &= tgm - 1u;
            const ColdShade& cs = task.cold_shade[in.tri_id[k]];
            u0a[k] = cs.u0; u1a[k] = cs.u1; u2a[k] = cs.u2;
            v0a[k] = cs.v0_uv; v1a[k] = cs.v1_uv; v2a[k] = cs.v2_uv;
        }
        const svfloat32_t tu = svadd_f32_x(pg, svadd_f32_x(pg, svmul_f32_x(pg, svld1_f32(pg, u0a), hw), svmul_f32_x(pg, svld1_f32(pg, u1a), hu)), svmul_f32_x(pg, svld1_f32(pg, u2a), hv));
        const svfloat32_t tv = svadd_f32_x(pg, svadd_f32_x(pg, svmul_f32_x(pg, svld1_f32(pg, v0a), hw), svmul_f32_x(pg, svld1_f32(pg, v1a), hu)), svmul_f32_x(pg, svld1_f32(pg, v2a), hv));
        const svfloat32_t fu = svsub_f32_x(pg, tu, svrintm_f32_x(pg, tu));
        const svfloat32_t fv = svsub_f32_x(pg, tv, svrintm_f32_x(pg, tv));
        alignas(64) float fu_a[8], fv_a[8];
        svst1_f32(pg, fu_a, fu);
        svst1_f32(pg, fv_a, fv);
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

    const svfloat32_t v_bcx = svld1_f32(pg, bcx);
    const svfloat32_t v_bcy = svld1_f32(pg, bcy);
    const svfloat32_t v_bcz = svld1_f32(pg, bcz);
    const svfloat32_t tpx_in = svld1_f32(pg, in.tpx);
    const svfloat32_t tpy_in = svld1_f32(pg, in.tpy);
    const svfloat32_t tpz_in = svld1_f32(pg, in.tpz);

    svfloat32_t out_ox = svadd_f32_x(pg, hpx, svmul_f32_x(pg, ffnx, v_eps_off));
    svfloat32_t out_oy = svadd_f32_x(pg, hpy, svmul_f32_x(pg, ffny, v_eps_off));
    svfloat32_t out_oz = svadd_f32_x(pg, hpz, svmul_f32_x(pg, ffnz, v_eps_off));
    svfloat32_t out_dx = v_zero;
    svfloat32_t out_dy = v_one;
    svfloat32_t out_dz = v_zero;
    svfloat32_t out_tpx = svmul_f32_x(pg, tpx_in, v_bcx);
    svfloat32_t out_tpy = svmul_f32_x(pg, tpy_in, v_bcy);
    svfloat32_t out_tpz = svmul_f32_x(pg, tpz_in, v_bcz);

    if ((m_matte | m_metal) != 0u) {
        svfloat32_t tx{}, ty{}, tz{}, bx{}, by{}, bz{};
        sve_build_onb(pg, ffnx, ffny, ffnz, tx, ty, tz, bx, by, bz);
        svfloat32_t sp{}, cp{};
        sve_det_sincos(pg, svmul_f32_x(pg, svdup_f32(kPodTwoPi), svld1_f32(pg, r1_a)), sp, cp);
        const svfloat32_t r2 = svld1_f32(pg, r2_a);

        if (m_matte != 0u) {
            const svfloat32_t r = svsqrt_f32_x(pg, r2);
            const svfloat32_t z = svsqrt_f32_x(pg, sve_max_f32(pg, v_zero, svsub_f32_x(pg, v_one, r2)));
            const svfloat32_t rcp = svmul_f32_x(pg, r, cp);
            const svfloat32_t rsp = svmul_f32_x(pg, r, sp);
            const svfloat32_t mdx = svadd_f32_x(pg, svadd_f32_x(pg, svmul_f32_x(pg, tx, rcp), svmul_f32_x(pg, bx, rsp)), svmul_f32_x(pg, ffnx, z));
            const svfloat32_t mdy = svadd_f32_x(pg, svadd_f32_x(pg, svmul_f32_x(pg, ty, rcp), svmul_f32_x(pg, by, rsp)), svmul_f32_x(pg, ffny, z));
            const svfloat32_t mdz = svadd_f32_x(pg, svadd_f32_x(pg, svmul_f32_x(pg, tz, rcp), svmul_f32_x(pg, bz, rsp)), svmul_f32_x(pg, ffnz, z));
            sve_normalize(pg, mdx, mdy, mdz, out_dx, out_dy, out_dz);
        }

        if (m_metal != 0u) {
            const svfloat32_t vr = svld1_f32(pg, rough);
            const svfloat32_t alpha = sve_max_f32(pg, svdup_f32(0.02f), svmul_f32_x(pg, vr, vr));
            const svfloat32_t a2m1 = svsub_f32_x(pg, svmul_f32_x(pg, alpha, alpha), v_one);
            const svfloat32_t denom = svadd_f32_x(pg, v_one, svmul_f32_x(pg, a2m1, r2));
            const svfloat32_t cos_t = svsqrt_f32_x(pg, svdiv_f32_x(pg, svsub_f32_x(pg, v_one, r2), denom));
            const svfloat32_t sin_t = svsqrt_f32_x(pg, sve_max_f32(pg, v_zero, svsub_f32_x(pg, v_one, svmul_f32_x(pg, cos_t, cos_t))));
            const svfloat32_t scp = svmul_f32_x(pg, sin_t, cp);
            const svfloat32_t ssp = svmul_f32_x(pg, sin_t, sp);
            const svfloat32_t rhx = svadd_f32_x(pg, svadd_f32_x(pg, svmul_f32_x(pg, tx, scp), svmul_f32_x(pg, bx, ssp)), svmul_f32_x(pg, ffnx, cos_t));
            const svfloat32_t rhy = svadd_f32_x(pg, svadd_f32_x(pg, svmul_f32_x(pg, ty, scp), svmul_f32_x(pg, by, ssp)), svmul_f32_x(pg, ffny, cos_t));
            const svfloat32_t rhz = svadd_f32_x(pg, svadd_f32_x(pg, svmul_f32_x(pg, tz, scp), svmul_f32_x(pg, bz, ssp)), svmul_f32_x(pg, ffnz, cos_t));
            svfloat32_t hx{}, hy{}, hz{};
            sve_normalize(pg, rhx, rhy, rhz, hx, hy, hz);
            svfloat32_t rx{}, ry{}, rz{}, ndx{}, ndy{}, ndz{};
            sve_reflect(pg, rdx, rdy, rdz, hx, hy, hz, rx, ry, rz);
            sve_normalize(pg, rx, ry, rz, ndx, ndy, ndz);
            const svbool_t below = svcmple_f32(pg, sve_dot(pg, ndx, ndy, ndz, ffnx, ffny, ffnz), v_zero);
            if ((sve_movemask(pg, below, lane_bits) & m_metal) != 0u) {
                svfloat32_t fx{}, fy{}, fz{}, fdx{}, fdy{}, fdz{};
                sve_reflect(pg, rdx, rdy, rdz, ffnx, ffny, ffnz, fx, fy, fz);
                sve_normalize(pg, fx, fy, fz, fdx, fdy, fdz);
                ndx = svsel_f32(below, fdx, ndx);
                ndy = svsel_f32(below, fdy, ndy);
                ndz = svsel_f32(below, fdz, ndz);
            }
            if (m_matte == 0u) {
                out_dx = ndx; out_dy = ndy; out_dz = ndz;
            } else {
                const svbool_t metal_p = sve_mask_to_pred(pg, m_metal, lane_bits);
                out_dx = svsel_f32(metal_p, ndx, out_dx);
                out_dy = svsel_f32(metal_p, ndy, out_dy);
                out_dz = svsel_f32(metal_p, ndz, out_dz);
            }
        }
    }

    if (m_glass != 0u) {
        const svfloat32_t v_ior = svld1_f32(pg, ior_a);
        const svfloat32_t ratio = svsel_f32(front_face, svdiv_f32_x(pg, v_one, v_ior), v_ior);
        const svfloat32_t nrdx = sve_xor_f32(pg, rdx, sign_mask);
        const svfloat32_t nrdy = sve_xor_f32(pg, rdy, sign_mask);
        const svfloat32_t nrdz = sve_xor_f32(pg, rdz, sign_mask);
        const svfloat32_t cos_t = sve_min_f32(pg, sve_dot(pg, nrdx, nrdy, nrdz, ffnx, ffny, ffnz), v_one);
        const svfloat32_t sin_t = svsqrt_f32_x(pg, sve_max_f32(pg, v_zero, svsub_f32_x(pg, v_one, svmul_f32_x(pg, cos_t, cos_t))));
        const svbool_t tir = svcmpgt_f32(pg, svmul_f32_x(pg, ratio, sin_t), v_one);
        const svfloat32_t fres = sve_schlick_fresnel(pg, cos_t, v_ior);

        const uint32_t tir_bits = sve_movemask(pg, tir, lane_bits);
        alignas(64) float fres_a[8];
        svst1_f32(pg, fres_a, fres);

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
            svfloat32_t rx{}, ry{}, rz{}, gdx{}, gdy{}, gdz{};
            sve_reflect(pg, rdx, rdy, rdz, ffnx, ffny, ffnz, rx, ry, rz);
            sve_normalize(pg, rx, ry, rz, gdx, gdy, gdz);
            const svbool_t refl_p = sve_mask_to_pred(pg, g_refl_mask, lane_bits);
            out_dx  = svsel_f32(refl_p, gdx,    out_dx);
            out_dy  = svsel_f32(refl_p, gdy,    out_dy);
            out_dz  = svsel_f32(refl_p, gdz,    out_dz);
            out_tpx = svsel_f32(refl_p, tpx_in, out_tpx);
            out_tpy = svsel_f32(refl_p, tpy_in, out_tpy);
            out_tpz = svsel_f32(refl_p, tpz_in, out_tpz);
        }
        if (g_refr_mask != 0u) {
            svfloat32_t gdx{}, gdy{}, gdz{};
            sve_refract(pg, rdx, rdy, rdz, ffnx, ffny, ffnz, ratio, gdx, gdy, gdz);
            const svbool_t refr_p = sve_mask_to_pred(pg, g_refr_mask, lane_bits);
            out_dx = svsel_f32(refr_p, gdx, out_dx);
            out_dy = svsel_f32(refr_p, gdy, out_dy);
            out_dz = svsel_f32(refr_p, gdz, out_dz);
            out_ox = svsel_f32(refr_p, svsub_f32_x(pg, hpx, svmul_f32_x(pg, ffnx, v_eps_off)), out_ox);
            out_oy = svsel_f32(refr_p, svsub_f32_x(pg, hpy, svmul_f32_x(pg, ffny, v_eps_off)), out_oy);
            out_oz = svsel_f32(refr_p, svsub_f32_x(pg, hpz, svmul_f32_x(pg, ffnz, v_eps_off)), out_oz);
        }
    }

    svfloat32_t fdx{}, fdy{}, fdz{};
    sve_normalize(pg, out_dx, out_dy, out_dz, fdx, fdy, fdz);
    svst1_f32(pg, out.nox, out_ox);
    svst1_f32(pg, out.noy, out_oy);
    svst1_f32(pg, out.noz, out_oz);
    svst1_f32(pg, out.ndx, fdx);
    svst1_f32(pg, out.ndy, fdy);
    svst1_f32(pg, out.ndz, fdz);
    svst1_f32(pg, out.nix, sve_safe_inv(pg, fdx));
    svst1_f32(pg, out.niy, sve_safe_inv(pg, fdy));
    svst1_f32(pg, out.niz, sve_safe_inv(pg, fdz));
    svst1_f32(pg, out.tpx, out_tpx);
    svst1_f32(pg, out.tpy, out_tpy);
    svst1_f32(pg, out.tpz, out_tpz);
}

} // namespace

bool render_bucket_sve(const BucketTaskPod& task) {
    const uint32_t w = task.img_w;
    const uint32_t bw = task.x1 - task.x0;
    const uint32_t spp = task.spp;
    const uint32_t max_bounces = task.max_bounces;

    const bool use_wide8 = (svcntw() >= 8u) &&
                           (task.accel.qbvh8 != nullptr) &&
                           (task.accel.qbvh8_count > 0u);
    const uint32_t shade_cap = use_wide8 ? 8u : 4u;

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

            PacketRay16 pkt{};
            PodPcg32 rngs[16];
            alignas(64) float jx_f[16]{};
            alignas(64) float jy_f[16]{};
            CompactHit hits[16];
            ActiveRays16 buf_a;
            ActiveRays16 buf_b;
            SveShadeIn sh_in{};
            SveShadeOut sh_out;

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

                generate_primary_packet_sve(task.cam, lane_px_f, lane_py_f, jx_f, jy_f, n_lanes, pkt);
                intersect_packet_sve(task.accel, pkt, hits);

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
                    sve_shade_batch(task, shade_cap, sh_in, rngs, tile_accum, sh_out);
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
                    if (sh_in.count == shade_cap) {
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
                            intersect_single_sve(task.accel, pod_to_single_ray(ray), hit);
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
                            if (!pod_shade_hit_cold(task, ray, hit, tp, rng, emission, next_ray)) {
                                tile_accum[lane] = pv_add(tile_accum[lane], emission);
                                break;
                            }
                            ray = next_ray;
                        }
                        break;
                    }

                    intersect_pool2_sve(
                        task.accel, use_wide8,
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
                        if (sh_in.count == shade_cap) {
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
