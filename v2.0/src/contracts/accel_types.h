#pragma once
#include <cstdint>

namespace zapt {

constexpr uint32_t kWideLeafBit    = 0x80000000u;
constexpr uint32_t kMaxMergedLeaf4 = 4u; // Strictly 1 TriBlock4 per leaf on SSE4.2
constexpr uint32_t kMaxMergedLeaf8 = 8u; // Strictly 1 TriBlock8 per leaf on AVX2 & AVX-512

// 36-byte hot traversal triangle (precomputed edges, canonical BVH leaf order)
struct HotTri {
    float v0x, v0y, v0z;
    float e1x, e1y, e1z; // v1 - v0
    float e2x, e2y, e2z; // v2 - v0
};
static_assert(sizeof(HotTri) == 36, "HotTri must be 36 bytes");

// 64-byte leaf-ordered cold shading record (exact 1 cache line, zero indirection)
struct alignas(64) ColdShade {
    float n0x, n0y, n0z;
    float n1x, n1y, n1z;
    float n2x, n2y, n2z;
    float u0, v0_uv;
    float u1, v1_uv;
    float u2, v2_uv;
    uint32_t material_id;
};
static_assert(sizeof(ColdShade) == 64, "ColdShade must be 64 bytes");

// 32-byte compact BVH2 node (2 nodes per 64-byte cache line) for Scalar baseline
struct alignas(32) HotBvh2Node {
    float bmin[3];
    uint32_t left_or_first;
    float bmax[3];
    uint32_t tri_count;
};
static_assert(sizeof(HotBvh2Node) == 32, "HotBvh2Node must be 32 bytes");

// 80-byte 16-bit Compressed Wide BVH4 node (CWBVH4) for SSE4.2
// child_meta[i]: bit7==1 -> leaf TriBlock4 at (tri_base + (m & 3)), else internal at (child_base + (m & 3)).
struct alignas(16) QBvh4Node {
    float ox, oy, oz;      // 0..11   (12B) parent AABB min origin
    int8_t ex, ey, ez;     // 12..14  (3B)  exact IEEE-754 power-of-2 step exponents
    uint8_t valid_mask;    // 15      (1B)  bitmask of active children (0..3)
    uint16_t qx[2][4];     // 16..31  (16B) qx[0]=qmin, qx[1]=qmax
    uint16_t qy[2][4];     // 32..47  (16B)
    uint16_t qz[2][4];     // 48..63  (16B)
    uint32_t child_base;   // 64..67  (4B)  first contiguous internal child in qbvh4[]
    uint32_t tri_base;     // 68..71  (4B)  first contiguous TriBlock4 leaf in tri_blocks4[]
    uint8_t child_meta[4]; // 72..75  (4B)
    uint32_t pad;          // 76..79  (4B)
};
static_assert(sizeof(QBvh4Node) == 80, "QBvh4Node must be 80 bytes");

// 128-byte 16-bit Compressed Wide BVH8 node (CWBVH8, exact 2 cache lines) for AVX2 & AVX-512
// child_meta[i]: bit7==1 -> leaf TriBlock8 at (tri_base + (m & 7)), else internal at (child_base + (m & 7)).
struct alignas(64) QBvh8Node {
    float ox, oy, oz;      // 0..11    (12B) parent AABB min origin
    int8_t ex, ey, ez;     // 12..14   (3B)  exact IEEE-754 power-of-2 step exponents
    uint8_t valid_mask;    // 15       (1B)  bitmask of active children (0..7)
    uint16_t qx[2][8];     // 16..47   (32B) qx[0]=qmin, qx[1]=qmax
    uint16_t qy[2][8];     // 48..79   (32B)
    uint16_t qz[2][8];     // 80..111  (32B)
    uint32_t child_base;   // 112..115 (4B)  first contiguous internal child in qbvh8[]
    uint32_t tri_base;     // 116..119 (4B)  first contiguous TriBlock8 leaf in tri_blocks8[]
    uint8_t child_meta[8]; // 120..127 (8B)
};
static_assert(sizeof(QBvh8Node) == 128, "QBvh8Node must be 128 bytes");

// 160-byte pre-packed 4-wide SoA triangle block for SSE4.2
struct alignas(16) TriBlock4 {
    float v0x[4], v0y[4], v0z[4];
    float e1x[4], e1y[4], e1z[4];
    float e2x[4], e2y[4], e2z[4];
    uint32_t tri_id[4];    // canonical ColdShade index (0xFFFFFFFFu = dummy lane)
};
static_assert(sizeof(TriBlock4) == 160, "TriBlock4 must be 160 bytes");

// 320-byte pre-packed 8-wide SoA triangle block for AVX2 & AVX-512 (exact 5 cache lines, 64B aligned)
struct alignas(64) TriBlock8 {
    float v0x[8], v0y[8], v0z[8];
    float e1x[8], e1y[8], e1z[8];
    float e2x[8], e2y[8], e2z[8];
    uint32_t tri_id[8];    // canonical ColdShade index (0xFFFFFFFFu = dummy lane)
};
static_assert(sizeof(TriBlock8) == 320, "TriBlock8 must be 320 bytes");

// Pure POD raw-pointer view passed to isolated SIMD translation units (zero STL COMDAT leakage)
struct AccelView {
    const HotTri* hot_tris = nullptr;
    uint32_t hot_tri_count = 0;
    const HotBvh2Node* bvh2 = nullptr;
    uint32_t bvh2_count = 0;
    const QBvh4Node* qbvh4 = nullptr;
    uint32_t qbvh4_count = 0;
    const TriBlock4* tri_blocks4 = nullptr;
    uint32_t tri_block4_count = 0;
    const QBvh8Node* qbvh8 = nullptr;
    uint32_t qbvh8_count = 0;
    const TriBlock8* tri_blocks8 = nullptr;
    uint32_t tri_block8_count = 0;
};

struct SingleRay {
    float ox, oy, oz;
    float dx, dy, dz;
    float ix, iy, iz;
};

struct CompactHit {
    float t = 1e30f;
    float u = 0.0f;
    float v = 0.0f;
    uint32_t tri_id = 0xFFFFFFFFu; // 0xFFFFFFFFu == miss; else canonical ColdShade index
};

#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(disable: 4324)
#endif
struct alignas(64) PacketRay16 {
    float ox[16]{};
    float oy[16]{};
    float oz[16]{};
    float dx[16]{};
    float dy[16]{};
    float dz[16]{};
    float ix[16]{};
    float iy[16]{};
    float iz[16]{};
    uint32_t count = 0;
};
#ifdef _MSC_VER
#pragma warning(pop)
#endif

struct BucketTaskPod;

// Baseline x64 Scalar hot kernel (Hot BVH2 + deferred-div Moller-Trumbore)
void intersect_single_hot_scalar(const AccelView& accel, const SingleRay& ray, CompactHit& out_hit);
bool render_bucket_scalar(const BucketTaskPod& task);

// Isolated SSE4.2 kernels (Per-Bucket POD Boundary + 16-bit CWBVH4 + 4-wide XMM)
bool render_bucket_sse42(const BucketTaskPod& task);
void intersect_packet_sse42(const AccelView& accel, const PacketRay16& pkt, CompactHit* out_hits);
void intersect_single_qbvh4_sse42(const AccelView& accel, const SingleRay& ray, CompactHit& out_hit);
const char* kernel_isa_tag_sse42();

// Isolated AVX2 kernels (Per-Bucket POD Boundary + 16-bit CWBVH8 + 8-wide YMM)
bool render_bucket_avx2(const BucketTaskPod& task);
void intersect_packet_avx2(const AccelView& accel, const PacketRay16& pkt, CompactHit* out_hits);
void intersect_single_qbvh8_avx2(const AccelView& accel, const SingleRay& ray, CompactHit& out_hit);
const char* kernel_isa_tag_avx2();

// Isolated AVX-512 kernels (Per-Bucket POD Boundary + 512-bit ZMM Packet + 32-YMM EVEX)
bool render_bucket_avx512(const BucketTaskPod& task);
void intersect_packet_avx512(const AccelView& accel, const PacketRay16& pkt, CompactHit* out_hits);
void intersect_single_qbvh8_avx512(const AccelView& accel, const SingleRay& ray, CompactHit& out_hit);
const char* kernel_isa_tag_avx512();

// Isolated ARM64 NEON kernels (Per-Bucket POD Boundary + 16-bit CWBVH4 + 4-wide AdvSIMD)
bool render_bucket_neon(const BucketTaskPod& task);
void intersect_packet_neon(const AccelView& accel, const PacketRay16& pkt, CompactHit* out_hits);
void intersect_single_qbvh4_neon(const AccelView& accel, const SingleRay& ray, CompactHit& out_hit);
const char* kernel_isa_tag_neon();

// Isolated ARM64 SVE kernels (Per-Bucket POD Boundary + VLA Predicated CWBVH4/CWBVH8)
bool render_bucket_sve(const BucketTaskPod& task);
void intersect_packet_sve(const AccelView& accel, const PacketRay16& pkt, CompactHit* out_hits);
void intersect_single_sve(const AccelView& accel, const SingleRay& ray, CompactHit& out_hit);
const char* kernel_isa_tag_sve();
uint32_t query_sve_vl_bytes_sve();

} // namespace zapt

#ifndef ZAPT_SIMD_KERNEL_ONLY
#include "contracts/types.h"
#include <vector>

namespace zapt {

struct FastAccel {
    uint64_t geometry_hash = 0;
    size_t orig_tri_count = 0;
    size_t orig_bvh_count = 0;
    double build_ms = 0.0;

    std::vector<ColdShade> cold_shade;
    std::vector<HotTri> hot_tris;
    std::vector<HotBvh2Node> hot_bvh2;
    std::vector<uint32_t> subtree_first;
    std::vector<uint32_t> subtree_count;

    std::vector<QBvh4Node> qbvh4;
    std::vector<TriBlock4> tri_blocks4;

    std::vector<QBvh8Node> qbvh8;
    std::vector<TriBlock8> tri_blocks8;

    AccelView view() const {
        AccelView v{};
        v.hot_tris = hot_tris.empty() ? nullptr : hot_tris.data();
        v.hot_tri_count = static_cast<uint32_t>(hot_tris.size());
        v.bvh2 = hot_bvh2.empty() ? nullptr : hot_bvh2.data();
        v.bvh2_count = static_cast<uint32_t>(hot_bvh2.size());
        v.qbvh4 = qbvh4.empty() ? nullptr : qbvh4.data();
        v.qbvh4_count = static_cast<uint32_t>(qbvh4.size());
        v.tri_blocks4 = tri_blocks4.empty() ? nullptr : tri_blocks4.data();
        v.tri_block4_count = static_cast<uint32_t>(tri_blocks4.size());
        v.qbvh8 = qbvh8.empty() ? nullptr : qbvh8.data();
        v.qbvh8_count = static_cast<uint32_t>(qbvh8.size());
        v.tri_blocks8 = tri_blocks8.empty() ? nullptr : tri_blocks8.data();
        v.tri_block8_count = static_cast<uint32_t>(tri_blocks8.size());
        return v;
    }

    // active_wide_width: 0 = HotBVH2 (Scalar), 4 = CWBVH4 (SSE4.2 / NEON / 128b-SVE), 8 = CWBVH8 (AVX2 / AVX-512 / >=256b-SVE)
    uint64_t active_tree_bytes(uint8_t active_wide_width) const {
        if (active_wide_width == 4u) {
            return static_cast<uint64_t>(qbvh4.size()) * sizeof(QBvh4Node);
        }
        if (active_wide_width == 8u) {
            return static_cast<uint64_t>(qbvh8.size()) * sizeof(QBvh8Node);
        }
        return static_cast<uint64_t>(hot_bvh2.size()) * sizeof(HotBvh2Node);
    }

    uint64_t active_hot_bytes(uint8_t active_wide_width) const {
        if (active_wide_width == 4u) {
            return static_cast<uint64_t>(qbvh4.size()) * sizeof(QBvh4Node) +
                   static_cast<uint64_t>(tri_blocks4.size()) * sizeof(TriBlock4);
        }
        if (active_wide_width == 8u) {
            return static_cast<uint64_t>(qbvh8.size()) * sizeof(QBvh8Node) +
                   static_cast<uint64_t>(tri_blocks8.size()) * sizeof(TriBlock8);
        }
        return static_cast<uint64_t>(hot_bvh2.size()) * sizeof(HotBvh2Node) +
               static_cast<uint64_t>(hot_tris.size()) * sizeof(HotTri);
    }

    uint64_t cold_shade_bytes() const {
        return static_cast<uint64_t>(cold_shade.size()) * sizeof(ColdShade);
    }
};

} // namespace zapt
#endif // ZAPT_SIMD_KERNEL_ONLY
