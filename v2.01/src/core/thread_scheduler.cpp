#if defined(_WIN32)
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
#if defined(_M_ARM64)
#include <intrin.h>
#endif
#else
#include <climits>
#include <condition_variable>
#include <pthread.h>
#if defined(__APPLE__)
#include <pthread/qos.h>
#endif
#if defined(__linux__) || defined(__ANDROID__)
#include <sched.h>
#endif
#if defined(__linux__) && !defined(__ANDROID__)
#include <sys/mman.h>
#endif
#endif
#if defined(__x86_64__) || defined(_M_X64)
#include <xmmintrin.h>
#endif
#include "core/thread_scheduler.h"
#include "contracts/bsdf_pod.h"
#include "contracts/det_math.h"
#include "contracts/sha256.h"
#include "core/bvh_wide.h"
#include "core/shader_bsdf.h"
#include "guard/verify_guard.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstring>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

#if defined(_MSC_VER)
#pragma fp_contract(off)
#elif defined(__clang__)
#pragma STDC FP_CONTRACT OFF
#endif

namespace zapt {
namespace {

inline void zapt_atomic_store_u8(uint8_t& cell, uint8_t val) {
#if defined(__GNUC__) || defined(__clang__)
    __atomic_store_n(&cell, val, __ATOMIC_RELAXED);
#else
    std::atomic_ref<uint8_t>(cell).store(val, std::memory_order_relaxed);
#endif
}

inline void zapt_cpu_relax() {
#if defined(__x86_64__) || defined(_M_X64)
    _mm_pause();
#elif defined(_MSC_VER) && defined(_M_ARM64)
    __yield();
#elif defined(__aarch64__)
    asm volatile("yield" ::: "memory");
#else
    std::this_thread::yield();
#endif
}

#if !defined(_WIN32)
struct PosixEvent {
    std::mutex mtx;
    std::condition_variable cv;
    bool signaled = false;
    void set() {
        {
            std::lock_guard<std::mutex> lk(mtx);
            signaled = true;
        }
        cv.notify_all();
    }
    void reset() {
        std::lock_guard<std::mutex> lk(mtx);
        signaled = false;
    }
    void wait() {
        std::unique_lock<std::mutex> lk(mtx);
        cv.wait(lk, [&]() { return signaled; });
    }
    bool wait_for_ms(uint32_t ms) {
        std::unique_lock<std::mutex> lk(mtx);
        return cv.wait_for(lk, std::chrono::milliseconds(ms), [&]() { return signaled; });
    }
};
#endif

inline uint8_t wide_width_for_isa(IsaPath isa) {
    if (isa == IsaPath::SSE42 || isa == IsaPath::NEON) return 4u;
    if (isa == IsaPath::AVX2 || isa == IsaPath::AVX512) return 8u;
    if (isa == IsaPath::SVE) {
#if defined(ZAPT_ENABLE_SVE)
        return (query_sve_vl_bytes_sve() >= 32u) ? 8u : 4u;
#else
        return 4u;
#endif
    }
    return 0u;
}

constexpr uint32_t kMaxRampWaves = 32u; // Scales 8 (<=64T) -> 16 (<=256T) -> 32 (up to 2048T / 32 Win32 groups)
constexpr uint64_t kMaxPingPongBytes = 256ull * 1024ull * 1024ull; // Ping-pong up to 4K/8K without doubling 16K/32K RAM
constexpr uint64_t kMaxFastMemcmpBytes = 32ull * 1024ull * 1024ull; // Sub-ms 0-byte reference memcmp up to 4K (23.7 MB)

using BucketKernelFn = bool (*)(const BucketTaskPod&);

enum class PoolPhase : uint32_t {
    Warmup     = 0u,
    RenderPrep = 1u,
    Render     = 2u,
    Cooldown   = 3u,
    Exit       = 4u
};

bool poll_atomic_cancel(const void* raw) {
    const auto* flag = static_cast<const std::atomic<bool>*>(raw);
    return (flag != nullptr) && flag->load(std::memory_order_relaxed);
}

BucketKernelFn select_bucket_fn(IsaPath isa) {
    switch (isa) {
#if defined(ZAPT_ENABLE_X86_SIMD) || (defined(_WIN32) && (defined(_M_X64) || defined(__x86_64__)))
        case IsaPath::SSE42:  return &render_bucket_sse42;
        case IsaPath::AVX2:   return &render_bucket_avx2;
        case IsaPath::AVX512: return &render_bucket_avx512;
#endif
#if defined(ZAPT_ENABLE_NEON)
        case IsaPath::NEON:   return &render_bucket_neon;
#endif
#if defined(ZAPT_ENABLE_SVE)
        case IsaPath::SVE:    return &render_bucket_sve;
#endif
        case IsaPath::Scalar:
        default:              return &render_bucket_scalar;
    }
}

void build_scene_pod_tables(const Scene& scene,
                            std::vector<MaterialPod>& out_mats,
                            std::vector<TexturePodView>& out_tex) {
    out_mats.resize(scene.materials.size());
    for (size_t i = 0u; i < scene.materials.size(); ++i) {
        const Material& m = scene.materials[i];
        MaterialPod& p = out_mats[i];
        p.type = static_cast<uint8_t>(m.type);
        p.pad[0] = p.pad[1] = p.pad[2] = 0u;
        p.albedo_x = m.albedo.x; p.albedo_y = m.albedo.y; p.albedo_z = m.albedo.z;
        p.emit_x = m.emission.x; p.emit_y = m.emission.y; p.emit_z = m.emission.z;
        p.roughness = m.roughness;
        p.ior = m.ior;
        p.texture_id = m.texture_id;
    }
    out_tex.resize(scene.textures.size());
    for (size_t i = 0u; i < scene.textures.size(); ++i) {
        const Texture2D& t = scene.textures[i];
        out_tex[i].width = t.width;
        out_tex[i].height = t.height;
        out_tex[i].rgb = t.rgb.empty() ? nullptr : t.rgb.data();
    }
}

CameraPod to_camera_pod(const CameraBasis& c) {
    return {
        c.pos.x, c.pos.y, c.pos.z,
        c.fwd.x, c.fwd.y, c.fwd.z,
        c.right.x, c.right.y, c.right.z,
        c.up.x, c.up.y, c.up.z,
        c.half_w, c.half_h, c.inv_w, c.inv_h
    };
}

// Interruptible millisecond sleep in <=10ms slices so Cancel responds immediately mid-ramp
bool sleep_interruptible_ms(uint32_t ms, const std::atomic<bool>* cancel_flag) {
    if (ms == 0u) {
        return !(cancel_flag != nullptr && cancel_flag->load(std::memory_order_relaxed));
    }
    const auto end_t = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
    while (true) {
        if (cancel_flag != nullptr && cancel_flag->load(std::memory_order_relaxed)) {
            return false;
        }
        const auto now = std::chrono::steady_clock::now();
        if (now >= end_t) {
            return true;
        }
        const auto rem = std::chrono::duration_cast<std::chrono::milliseconds>(end_t - now).count();
        const auto slice = (rem > 10) ? 10 : std::max<long long>(1, rem);
        std::this_thread::sleep_for(std::chrono::milliseconds(slice));
    }
}

std::mutex g_accel_mutex;
FastAccel g_cached_accel;

struct NumaReplica {
    void* mem = nullptr;
    size_t bytes = 0;
    AccelView view{};
    const ColdShade* cold_shade = nullptr;
};

#if defined(__linux__) || defined(__ANDROID__)
bool pin_current_thread_to_cpu_linux(int cpu_id) {
    if (cpu_id < 0) return false;
    if (cpu_id < CPU_SETSIZE) {
        cpu_set_t set;
        CPU_ZERO(&set);
        CPU_SET(cpu_id, &set);
        return sched_setaffinity(0, sizeof(set), &set) == 0;
    }
#if defined(CPU_ALLOC)
    const size_t n_cpus = static_cast<size_t>(cpu_id) + 1u;
    cpu_set_t* dyn_set = CPU_ALLOC(n_cpus);
    if (dyn_set != nullptr) {
        const size_t sz = CPU_ALLOC_SIZE(n_cpus);
        CPU_ZERO_S(sz, dyn_set);
        CPU_SET_S(static_cast<size_t>(cpu_id), sz, dyn_set);
        const bool ok = (sched_setaffinity(0, sz, dyn_set) == 0);
        CPU_FREE(dyn_set);
        return ok;
    }
#endif
    return false;
}
#endif

#if defined(_WIN32)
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

    const uint8_t nw = wide_width_for_isa(isa);
    if (nw == 4u) {
        part1_sz = accel.qbvh4.size() * sizeof(QBvh4Node);
        part2_sz = accel.tri_blocks4.size() * sizeof(TriBlock4);
        part1_src = accel.qbvh4.data();
        part2_src = accel.tri_blocks4.data();
    } else if (nw == 8u) {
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

    void* block = nullptr;
#ifdef MEM_LARGE_PAGES
    const SIZE_T lp_min = GetLargePageMinimum();
    if (lp_min > 0u && total >= lp_min) {
        const size_t lp_total = (total + static_cast<size_t>(lp_min) - 1u) & ~(static_cast<size_t>(lp_min) - 1u);
        block = VirtualAllocExNuma(
            GetCurrentProcess(),
            nullptr,
            lp_total,
            MEM_RESERVE | MEM_COMMIT | MEM_LARGE_PAGES,
            PAGE_READWRITE,
            static_cast<DWORD>(node_id));
    }
#endif
    if (block == nullptr) {
        block = VirtualAllocExNuma(
            GetCurrentProcess(),
            nullptr,
            total,
            MEM_RESERVE | MEM_COMMIT,
            PAGE_READWRITE,
            static_cast<DWORD>(node_id));
    }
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

    if (nw == 4u) {
        rep.view.qbvh4 = reinterpret_cast<const QBvh4Node*>(base + off1);
        rep.view.tri_blocks4 = reinterpret_cast<const TriBlock4*>(base + off2);
    } else if (nw == 8u) {
        rep.view.qbvh8 = reinterpret_cast<const QBvh8Node*>(base + off1);
        rep.view.tri_blocks8 = reinterpret_cast<const TriBlock8*>(base + off2);
    } else {
        rep.view.bvh2 = reinterpret_cast<const HotBvh2Node*>(base + off1);
        rep.view.hot_tris = reinterpret_cast<const HotTri*>(base + off2);
    }
    return rep;
}
#elif defined(__linux__) && !defined(__ANDROID__)
// Zero-dependency Linux multi-socket NUMA BVH replication:
// Reserves unfaulted anonymous pages via mmap() and performs first-touch memcpy()
// on a worker thread pinned to a CPU on the target NUMA node, binding physical pages
// directly to local socket DRAM without requiring libnuma.
NumaReplica create_numa_replica_linux(const FastAccel& accel, IsaPath isa, int target_cpu_id) {
    NumaReplica rep{};
    rep.view = accel.view();
    rep.cold_shade = accel.cold_shade.empty() ? nullptr : accel.cold_shade.data();
    auto align64 = [](size_t v) -> size_t { return (v + 63u) & ~static_cast<size_t>(63u); };

    const size_t cold_sz = accel.cold_shade.size() * sizeof(ColdShade);
    size_t part1_sz = 0;
    size_t part2_sz = 0;
    const void* part1_src = nullptr;
    const void* part2_src = nullptr;

    const uint8_t nw = wide_width_for_isa(isa);
    if (nw == 4u) {
        part1_sz = accel.qbvh4.size() * sizeof(QBvh4Node);
        part2_sz = accel.tri_blocks4.size() * sizeof(TriBlock4);
        part1_src = accel.qbvh4.data();
        part2_src = accel.tri_blocks4.data();
    } else if (nw == 8u) {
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

    void* block = mmap(nullptr, total, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (block == MAP_FAILED || block == nullptr) {
        return rep;
    }
#ifdef MADV_HUGEPAGE
    if (total >= 2u * 1024u * 1024u) {
        (void)madvise(block, total, MADV_HUGEPAGE);
    }
#endif

    auto* base = static_cast<uint8_t*>(block);
    const void* cold_src = accel.cold_shade.empty() ? nullptr : accel.cold_shade.data();
    auto do_first_touch_copy = [=]() {
        (void)pin_current_thread_to_cpu_linux(target_cpu_id);
        if (part1_sz > 0u && part1_src != nullptr) std::memcpy(base + off1, part1_src, part1_sz);
        if (part2_sz > 0u && part2_src != nullptr) std::memcpy(base + off2, part2_src, part2_sz);
        if (cold_sz > 0u && cold_src != nullptr)   std::memcpy(base + off3, cold_src, cold_sz);
    };
    try {
        std::thread touch_th(do_first_touch_copy);
        touch_th.join();
    } catch (...) {
        (void)munmap(block, total);
        return rep;
    }

    rep.mem = block;
    rep.bytes = total;
    rep.cold_shade = (cold_sz > 0u) ? reinterpret_cast<const ColdShade*>(base + off3) : nullptr;

    if (nw == 4u) {
        rep.view.qbvh4 = reinterpret_cast<const QBvh4Node*>(base + off1);
        rep.view.tri_blocks4 = reinterpret_cast<const TriBlock4*>(base + off2);
    } else if (nw == 8u) {
        rep.view.qbvh8 = reinterpret_cast<const QBvh8Node*>(base + off1);
        rep.view.tri_blocks8 = reinterpret_cast<const TriBlock8*>(base + off2);
    } else {
        rep.view.bvh2 = reinterpret_cast<const HotBvh2Node*>(base + off1);
        rep.view.hot_tris = reinterpret_cast<const HotTri*>(base + off2);
    }
    return rep;
}
#endif // _WIN32 / __linux__

void destroy_numa_replica(NumaReplica& rep) {
#if defined(_WIN32)
    if (rep.mem != nullptr) {
        VirtualFree(rep.mem, 0, MEM_RELEASE);
        rep.mem = nullptr;
        rep.bytes = 0;
    }
#elif defined(__linux__) && !defined(__ANDROID__)
    if (rep.mem != nullptr && rep.bytes > 0u) {
        (void)munmap(rep.mem, rep.bytes);
    }
    rep.mem = nullptr;
    rep.bytes = 0;
#else
    rep.mem = nullptr;
    rep.bytes = 0;
#endif
}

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

struct SharedRenderContext {
    const Scene* scene = nullptr;
    RenderConfig cfg{};
    IsaPath isa = IsaPath::Scalar;
    BucketKernelFn bucket_fn = nullptr;
    const MaterialPod* pod_materials = nullptr;
    uint32_t pod_material_count = 0u;
    const TexturePodView* pod_textures = nullptr;
    uint32_t pod_texture_count = 0u;
    std::atomic<uint32_t>* completed_buckets = nullptr;
    std::vector<uint8_t>* bucket_states = nullptr;
    std::vector<uint8_t>* audit_states = nullptr;
    std::atomic<bool>* cancel_flag = nullptr;
    const uint32_t* tile_order = nullptr;
    uint32_t bucket_size = 32u;
    uint32_t tiles_x = 0;
    uint32_t tiles_y = 0;
    uint32_t total_buckets = 0;
    uint32_t bulk_batch = 1;
    uint32_t bulk_limit = 0;
    uint32_t total_workers = 1;
    uint32_t num_waves = 1;
    CameraPod cam{};
    float inv_spp = 0.0f;

#if defined(_WIN32)
    HANDLE h_ready_event = nullptr;
    HANDLE h_pass_done_event = nullptr;
    HANDLE h_wave_start[kMaxRampWaves]{};
#else
    PosixEvent spawn_gate;
    PosixEvent ready_event;
    PosixEvent pass_done_event;
    PosixEvent wave_start[kMaxRampWaves];
#endif

    alignas(64) std::atomic<uint32_t> ready_workers{0};
    alignas(64) std::atomic<uint32_t> prep_ready{0};
    alignas(64) std::atomic<uint32_t> phase{static_cast<uint32_t>(PoolPhase::Warmup)};
    alignas(64) std::atomic<uint32_t> active_waves{0};
    alignas(64) std::atomic<uint32_t> pass_epoch{0};
    alignas(64) std::atomic<uint8_t*> active_dst_rgb{nullptr};
    alignas(64) std::atomic<uint32_t> next_bucket{0};
    alignas(64) std::atomic<uint32_t> local_done{0};
    alignas(64) std::atomic<uint32_t> pass_finished_workers{0};
    alignas(64) std::atomic<uint32_t> pinned_ok{0};
    alignas(64) std::atomic<bool> keep_warm{false};
    alignas(64) TripleClockSpan pass_clk{};
};

struct WorkerParam {
    SharedRenderContext* ctx = nullptr;
    AccelView accel_view{};
    const ColdShade* cold_shade = nullptr;
    ThreadSlot slot{};
    uint32_t wave_id = 0u;
    bool pin_requested = false;
};

BucketTaskPod make_scratch_ramp_task(const SharedRenderContext& ctx,
                                     const AccelView& accel_view,
                                     const ColdShade* cold_shade,
                                     uint8_t* scratch_rgb48,
                                     uint32_t bounce_cap = 4u) {
    BucketTaskPod t{};
    t.accel = accel_view;
    t.cold_shade = cold_shade;
    t.materials = ctx.pod_materials;
    t.material_count = ctx.pod_material_count;
    t.textures = ctx.pod_textures;
    t.texture_count = ctx.pod_texture_count;
    t.cam = ctx.cam;
    t.cam.inv_w = 0.25f;
    t.cam.inv_h = 0.25f;
    t.img_w = 4u;
    t.img_h = 4u;
    t.spp = 1u;
    t.max_bounces = std::min(bounce_cap, ctx.cfg.max_bounces);
    t.inv_spp = 1.0f;
    t.x0 = 0u;
    t.y0 = 0u;
    t.x1 = 4u;
    t.y1 = 4u;
    t.local_rgb = scratch_rgb48;
    t.dst_rgb24 = scratch_rgb48;
    t.poll_cancel_fn = (ctx.cancel_flag != nullptr) ? &poll_atomic_cancel : nullptr;
    t.cancel_ctx = ctx.cancel_flag;
    return t;
}

void render_pass_buckets(SharedRenderContext& ctx,
                         const AccelView& accel_view,
                         const ColdShade* cold_shade,
                         uint8_t* dst_rgb24,
                         uint8_t* local_rgb) {
    const uint32_t w = ctx.cfg.width;
    const uint32_t h = ctx.cfg.height;
    const uint32_t bkt = is_valid_bucket_size(ctx.bucket_size) ? ctx.bucket_size : 32u;

    BucketTaskPod task{};
    task.accel = accel_view;
    task.cold_shade = cold_shade;
    task.materials = ctx.pod_materials;
    task.material_count = ctx.pod_material_count;
    task.textures = ctx.pod_textures;
    task.texture_count = ctx.pod_texture_count;
    task.cam = ctx.cam;
    task.img_w = w;
    task.img_h = h;
    task.spp = ctx.cfg.spp;
    task.max_bounces = ctx.cfg.max_bounces;
    task.inv_spp = ctx.inv_spp;
    task.local_rgb = local_rgb;
    task.dst_rgb24 = dst_rgb24;
    task.poll_cancel_fn = (ctx.cancel_flag != nullptr) ? &poll_atomic_cancel : nullptr;
    task.cancel_ctx = ctx.cancel_flag;

    const BucketKernelFn fn = (ctx.bucket_fn != nullptr) ? ctx.bucket_fn : &render_bucket_scalar;

    const uint32_t bulk_batch = (ctx.bulk_batch > 1u) ? ctx.bulk_batch : 1u;
    const uint32_t bulk_limit = ctx.bulk_limit;

    while (true) {
        if (ctx.cancel_flag != nullptr && ctx.cancel_flag->load(std::memory_order_relaxed)) {
            break;
        }
        // Adaptive lock-free batched claiming: cuts cross-socket atomic contention 4x-8x
        // on 64T..2048T servers during the bulk 75%, then drops to 1-by-1 for tail balance.
        uint32_t claim = 1u;
        if (bulk_batch > 1u && ctx.next_bucket.load(std::memory_order_relaxed) < bulk_limit) {
            claim = bulk_batch;
        }
        const uint32_t start_seq = ctx.next_bucket.fetch_add(claim, std::memory_order_relaxed);
        if (start_seq >= ctx.total_buckets) {
            break;
        }
        const uint32_t end_seq = std::min(ctx.total_buckets, start_seq + claim);
        uint32_t batch_done = 0u;
        bool aborted = false;

        for (uint32_t seq_idx = start_seq; seq_idx < end_seq; ++seq_idx) {
            if (ctx.cancel_flag != nullptr && ctx.cancel_flag->load(std::memory_order_relaxed)) {
                aborted = true;
                break;
            }
            const uint32_t tile_idx = ctx.tile_order[seq_idx];
            if (ctx.bucket_states != nullptr && tile_idx < ctx.bucket_states->size()) {
                zapt_atomic_store_u8((*ctx.bucket_states)[tile_idx], 1u);
            }
            const uint32_t tx = tile_idx % ctx.tiles_x;
            const uint32_t ty = tile_idx / ctx.tiles_x;
            task.x0 = tx * bkt;
            task.y0 = ty * bkt;
            task.x1 = std::min(w, task.x0 + bkt);
            task.y1 = std::min(h, task.y0 + bkt);
            // Coarse Per-Bucket ISA Boundary: 1 call per bucket, 0 per-bounce vzeroupper penalties
            const bool completed = fn(task);
            if (!completed) {
                if (ctx.bucket_states != nullptr && tile_idx < ctx.bucket_states->size()) {
                    zapt_atomic_store_u8((*ctx.bucket_states)[tile_idx], 0u);
                }
                aborted = true;
                break;
            }
            if (ctx.bucket_states != nullptr && tile_idx < ctx.bucket_states->size()) {
                zapt_atomic_store_u8((*ctx.bucket_states)[tile_idx], 2u);
            }
            if (ctx.audit_states != nullptr && tile_idx < ctx.audit_states->size()) {
                (*ctx.audit_states)[tile_idx] = 2u;
            }
            ++batch_done;
        }

        if (batch_done > 0u) {
            ctx.local_done.fetch_add(batch_done, std::memory_order_relaxed);
            if (ctx.completed_buckets != nullptr) {
                ctx.completed_buckets->fetch_add(batch_done, std::memory_order_relaxed);
            }
        }
        if (aborted) {
            break;
        }
    }
}

#if defined(_WIN32)
DWORD WINAPI persistent_worker_proc(LPVOID raw) {
#else
void persistent_worker_proc(WorkerParam* raw) {
#endif
    auto* wp = static_cast<WorkerParam*>(raw);
    SharedRenderContext& ctx = *wp->ctx;
    const uint32_t wave_id = wp->wave_id;
    const BucketKernelFn fn = (ctx.bucket_fn != nullptr) ? ctx.bucket_fn : &render_bucket_scalar;

    if (wp->pin_requested) {
#if defined(_WIN32)
        PROCESSOR_NUMBER pn{};
        GetCurrentProcessorNumberEx(&pn);
        if (pn.Group == wp->slot.group && pn.Number == wp->slot.number) {
            ctx.pinned_ok.fetch_add(1u, std::memory_order_relaxed);
        }
#elif defined(__linux__) || defined(__ANDROID__)
        const int cpu_id = static_cast<int>(wp->slot.group) * 64 + static_cast<int>(wp->slot.number);
        if (pin_current_thread_to_cpu_linux(cpu_id)) {
            ctx.pinned_ok.fetch_add(1u, std::memory_order_relaxed);
        }
#endif
    }
#if defined(__APPLE__)
    if (pthread_set_qos_class_self_np(QOS_CLASS_USER_INITIATED, 0) == 0) {
        ctx.pinned_ok.fetch_add(1u, std::memory_order_relaxed);
    }
#endif

    const uint32_t bkt = is_valid_bucket_size(ctx.bucket_size) ? ctx.bucket_size : 32u;
    std::vector<uint8_t> local_rgb(static_cast<size_t>(bkt) * static_cast<size_t>(bkt) * 3u, 0u);
    alignas(64) uint8_t scratch_rgb[48]{};
    BucketTaskPod scratch_task = make_scratch_ramp_task(ctx, wp->accel_view, wp->cold_shade, scratch_rgb, 4u);
    BucketTaskPod bridge_task  = make_scratch_ramp_task(ctx, wp->accel_view, wp->cold_shade, scratch_rgb, 2u);

#if !defined(_WIN32)
    // Wait until main thread finishes spawning all workers and locks ctx.total_workers
    ctx.spawn_gate.wait();
#endif

    // Signal thread spawned + affinity pinned + local buffer allocated (all before ramp/timer)
    if (ctx.ready_workers.fetch_add(1u, std::memory_order_acq_rel) + 1u == ctx.total_workers) {
        #if defined(_WIN32)
        SetEvent(ctx.h_ready_event);
#else
        ctx.ready_event.set();
#endif
    }

    // Wait for this worker's staggered wave release
    #if defined(_WIN32)
    WaitForSingleObject(ctx.h_wave_start[wave_id], INFINITE);
#else
    ctx.wave_start[wave_id].wait();
#endif

    // Phase 1: Optional Pre-Timer Soft-Start Warm-Up (active ISA math on scratch buffer)
    while (static_cast<PoolPhase>(ctx.phase.load(std::memory_order_acquire)) == PoolPhase::Warmup) {
        if (ctx.cancel_flag != nullptr && ctx.cancel_flag->load(std::memory_order_relaxed)) {
#if defined(_WIN32)
            if (ctx.h_pass_done_event) SetEvent(ctx.h_pass_done_event);
            return 0;
#else
            ctx.pass_done_event.set();
            return;
#endif
        }
        (void)fn(scratch_task);
    }

    // Phase 1b: Microsecond spin-barrier handoff so all warmed waves hit Tile 0 together
    if (static_cast<PoolPhase>(ctx.phase.load(std::memory_order_acquire)) == PoolPhase::RenderPrep) {
        ctx.prep_ready.fetch_add(1u, std::memory_order_acq_rel);
        uint32_t spins = 0u;
        while (static_cast<PoolPhase>(ctx.phase.load(std::memory_order_acquire)) == PoolPhase::RenderPrep) {
            if (ctx.cancel_flag != nullptr && ctx.cancel_flag->load(std::memory_order_relaxed)) {
#if defined(_WIN32)
                if (ctx.h_pass_done_event) SetEvent(ctx.h_pass_done_event);
                return 0;
#else
                ctx.pass_done_event.set();
                return;
#endif
            }
            zapt_cpu_relax();
            if ((++spins & 4095u) == 0u) {
                std::this_thread::yield();
            }
        }
    }

    // Phase 2: Persistent Timed Render Passes (zero thread teardown between soak passes)
    uint32_t my_epoch = 0u;
    uint32_t idle_spins = 0u;
    while (static_cast<PoolPhase>(ctx.phase.load(std::memory_order_acquire)) == PoolPhase::Render) {
        if (ctx.cancel_flag != nullptr && ctx.cancel_flag->load(std::memory_order_relaxed)) {
#if defined(_WIN32)
            if (ctx.h_pass_done_event) SetEvent(ctx.h_pass_done_event);
            return 0;
#else
            ctx.pass_done_event.set();
            return;
#endif
        }
        const uint32_t target_epoch = ctx.pass_epoch.load(std::memory_order_acquire);
        if (target_epoch <= my_epoch) {
            // V1.27X/V2.0 Soft-Bridge: when ramp is active and not oversubscribed, keep early-finishing
            // workers electrically warm on a ~10 us L1D micro-task instead of dropping to _mm_pause(),
            // preventing Vcore shoot-up & inter-pass wake spikes.
            if (my_epoch > 0u && ctx.keep_warm.load(std::memory_order_relaxed)) {
                (void)fn(bridge_task);
            } else {
                zapt_cpu_relax();
                if ((++idle_spins & 1023u) == 0u) {
                    std::this_thread::yield();
                }
            }
            continue;
        }
        idle_spins = 0u;
        my_epoch = target_epoch;
        uint8_t* dst = ctx.active_dst_rgb.load(std::memory_order_acquire);
        render_pass_buckets(ctx, wp->accel_view, wp->cold_shade, dst, local_rgb.data());
        if (ctx.pass_finished_workers.fetch_add(1u, std::memory_order_acq_rel) + 1u == ctx.total_workers) {
            ctx.pass_clk.end();
#if defined(_WIN32)
            SetEvent(ctx.h_pass_done_event);
#else
            ctx.pass_done_event.set();
#endif
        }
    }

    // Phase 3: Optional Post-Timer Reverse-Wave Soft-Stop Cool-Down (bleeds VRM current smoothly)
    while (static_cast<PoolPhase>(ctx.phase.load(std::memory_order_acquire)) == PoolPhase::Cooldown) {
        if (ctx.cancel_flag != nullptr && ctx.cancel_flag->load(std::memory_order_relaxed)) {
            break;
        }
        if (wave_id >= ctx.active_waves.load(std::memory_order_acquire)) {
            break;
        }
        (void)fn(scratch_task);
    }

#if defined(_WIN32)
    return 0;
#endif
}

#if !defined(_WIN32)
void* persistent_worker_entry_posix(void* raw) {
    persistent_worker_proc(static_cast<WorkerParam*>(raw));
    return nullptr;
}
#endif

} // namespace

const char* isa_path_name(IsaPath isa) {
    switch (isa) {
        case IsaPath::Scalar: return "Scalar";
        case IsaPath::SSE42:  return "SSE4.2";
        case IsaPath::AVX2:   return "AVX2";
        case IsaPath::AVX512: return "AVX-512";
        case IsaPath::NEON:   return "NEON";
        case IsaPath::SVE:    return "SVE";
        default:              return "Unknown";
    }
}

const char* isa_kernel_tag(IsaPath isa) {
    switch (isa) {
#if defined(ZAPT_ENABLE_X86_SIMD) || (defined(_WIN32) && (defined(_M_X64) || defined(__x86_64__)))
        case IsaPath::SSE42:  return kernel_isa_tag_sse42();
        case IsaPath::AVX2:   return kernel_isa_tag_avx2();
        case IsaPath::AVX512: return kernel_isa_tag_avx512();
#endif
#if defined(ZAPT_ENABLE_NEON)
        case IsaPath::NEON:   return kernel_isa_tag_neon();
#endif
#if defined(ZAPT_ENABLE_SVE)
        case IsaPath::SVE:    return kernel_isa_tag_sve();
#endif
        case IsaPath::Scalar:
        default:              return "Scalar [Hot BVH2 + Deferred-Div + 64B ColdShade]";
    }
}

ScopedCachedAccel acquire_cached_accel(const Scene& scene, IsaPath isa) {
    ScopedCachedAccel out{};
    out.lock = std::unique_lock<std::mutex>(g_accel_mutex);
    if (g_cached_accel.geometry_hash != scene.geometry_hash ||
        g_cached_accel.orig_tri_count != scene.triangles.size() ||
        g_cached_accel.orig_bvh_count != scene.bvh_nodes.size()) {
        g_cached_accel = build_fast_accel(scene);
    }
    if (isa == IsaPath::SSE42 || isa == IsaPath::NEON) {
        ensure_qbvh4(g_cached_accel);
    } else if (isa == IsaPath::AVX2 || isa == IsaPath::AVX512) {
        ensure_qbvh8(g_cached_accel);
    } else if (isa == IsaPath::SVE) {
        ensure_qbvh4(g_cached_accel);
        ensure_qbvh8(g_cached_accel);
    }
    out.view = g_cached_accel.view();
    out.cold_shade = g_cached_accel.cold_shade.empty() ? nullptr : g_cached_accel.cold_shade.data();
    return out;
}

void render_frame_single_thread(
    const Scene& scene,
    const FastAccel& accel,
    const RenderConfig& cfg,
    IsaPath isa,
    std::vector<uint8_t>& out_rgb24,
    uint32_t bucket_size) {
    const uint32_t w = cfg.width;
    const uint32_t h = cfg.height;
    const uint32_t bkt = is_valid_bucket_size(bucket_size) ? bucket_size : 32u;
    out_rgb24.assign(static_cast<size_t>(w) * static_cast<size_t>(h) * 3u, 0u);

    const uint32_t tiles_x = (w + bkt - 1u) / bkt;
    const uint32_t tiles_y = (h + bkt - 1u) / bkt;
    const std::vector<uint32_t> order = build_spiral_order(tiles_x, tiles_y);

    std::vector<MaterialPod> pod_mats;
    std::vector<TexturePodView> pod_tex;
    build_scene_pod_tables(scene, pod_mats, pod_tex);

    SharedRenderContext ctx{};
    ctx.scene = &scene;
    ctx.cfg = cfg;
    ctx.isa = isa;
    ctx.bucket_fn = select_bucket_fn(isa);
    ctx.pod_materials = pod_mats.empty() ? nullptr : pod_mats.data();
    ctx.pod_material_count = static_cast<uint32_t>(pod_mats.size());
    ctx.pod_textures = pod_tex.empty() ? nullptr : pod_tex.data();
    ctx.pod_texture_count = static_cast<uint32_t>(pod_tex.size());
    ctx.tile_order = order.data();
    ctx.bucket_size = bkt;
    ctx.tiles_x = tiles_x;
    ctx.tiles_y = tiles_y;
    ctx.total_buckets = tiles_x * tiles_y;
    ctx.cam = to_camera_pod(make_camera_basis(w, h));
    ctx.inv_spp = 1.0f / static_cast<float>(cfg.spp);

    std::vector<uint8_t> local_rgb(static_cast<size_t>(bkt) * static_cast<size_t>(bkt) * 3u, 0u);
    render_pass_buckets(ctx, accel.view(), accel.cold_shade.empty() ? nullptr : accel.cold_shade.data(),
                        out_rgb24.data(), local_rgb.data());
}

SoakRenderResult render_soak_mt(
    const Scene& scene,
    const RenderConfig& cfg,
    IsaPath isa,
    const std::vector<ThreadSlot>& slots,
    std::vector<uint8_t>& out_rgb24,
    uint32_t duration_sec,
    uint32_t ramp_ms,
    std::atomic<uint32_t>* completed_buckets,
    std::vector<uint8_t>* bucket_states,
    std::atomic<bool>* cancel_flag,
    uint32_t bucket_size,
    std::atomic<uint32_t>* current_pass_out,
    std::atomic<uint32_t>* live_sha_mismatches_out,
    SoakPassCallback on_pass) {
    using Clock = std::chrono::steady_clock;
    const uint32_t w = cfg.width;
    const uint32_t h = cfg.height;
    const uint32_t bkt = is_valid_bucket_size(bucket_size) ? bucket_size : 32u;
    const uint32_t clamped_ramp_ms = std::min(ramp_ms, kMaxRampMs);

    const size_t expected_rgb = static_cast<size_t>(w) * static_cast<size_t>(h) * 3u;
    if (out_rgb24.size() != expected_rgb) {
        out_rgb24.assign(expected_rgb, 0u);
    } else if (duration_sec == 0u) {
        std::fill(out_rgb24.begin(), out_rgb24.end(), static_cast<uint8_t>(0u));
    }

    bool use_ping_pong = (duration_sec > 0u) && (expected_rgb > 0u) &&
                         (static_cast<uint64_t>(expected_rgb) <= kMaxPingPongBytes);
    std::vector<uint8_t> ping_buf;
    if (use_ping_pong) {
        try {
            ping_buf.resize(expected_rgb, 0u);
        } catch (...) {
            ping_buf.clear();
            use_ping_pong = false;
        }
    }
    bool use_fast_memcmp = false;
    bool has_ref_pass1 = false;
    std::vector<uint8_t> ref_pass1_buf;
    if (use_ping_pong && expected_rgb > 0u && static_cast<uint64_t>(expected_rgb) <= kMaxFastMemcmpBytes) {
        try {
            ref_pass1_buf.resize(expected_rgb, 0u);
            use_fast_memcmp = true;
        } catch (...) {
            ref_pass1_buf.clear();
            use_fast_memcmp = false;
        }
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
        if (isa == IsaPath::SSE42 || isa == IsaPath::NEON) {
            ensure_qbvh4(g_cached_accel);
        } else if (isa == IsaPath::AVX2 || isa == IsaPath::AVX512) {
            ensure_qbvh8(g_cached_accel);
        } else if (isa == IsaPath::SVE) {
            ensure_qbvh4(g_cached_accel);
            ensure_qbvh8(g_cached_accel);
        }
        const auto a1 = Clock::now();
        accel_build_ms = std::chrono::duration<double, std::milli>(a1 - a0).count();
        default_view = g_cached_accel.view();
        default_cold = g_cached_accel.cold_shade.empty() ? nullptr : g_cached_accel.cold_shade.data();
        const uint8_t wwidth = wide_width_for_isa(isa);
        accel_tree_bytes = g_cached_accel.active_tree_bytes(wwidth);
        accel_hot_bytes = g_cached_accel.active_hot_bytes(wwidth);
        accel_cold_bytes = g_cached_accel.cold_shade_bytes();

#if defined(_WIN32)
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
#elif defined(__linux__) && !defined(__ANDROID__)
        std::map<uint8_t, int> node_first_cpu;
        for (const ThreadSlot& sl : slots) {
            if (node_first_cpu.find(sl.numa_node) == node_first_cpu.end()) {
                node_first_cpu[sl.numa_node] = static_cast<int>(sl.group) * 64 + static_cast<int>(sl.number);
            }
        }
        if (node_first_cpu.size() > 1u) {
            for (const auto& kv : node_first_cpu) {
                numa_replicas[kv.first] = create_numa_replica_linux(g_cached_accel, isa, kv.second);
            }
        }
#endif
    }

    const uint32_t tiles_x = (w + bkt - 1u) / bkt;
    const uint32_t tiles_y = (h + bkt - 1u) / bkt;
    const uint32_t total_buckets = tiles_x * tiles_y;
    const std::vector<uint32_t> spiral_order = build_spiral_order(tiles_x, tiles_y);
    std::vector<uint8_t> audit_states(total_buckets, 0u);

    std::vector<MaterialPod> pod_mats;
    std::vector<TexturePodView> pod_tex;
    build_scene_pod_tables(scene, pod_mats, pod_tex);

    SharedRenderContext ctx{};
    ctx.scene = &scene;
    ctx.cfg = cfg;
    ctx.isa = isa;
    ctx.bucket_fn = select_bucket_fn(isa);
    ctx.pod_materials = pod_mats.empty() ? nullptr : pod_mats.data();
    ctx.pod_material_count = static_cast<uint32_t>(pod_mats.size());
    ctx.pod_textures = pod_tex.empty() ? nullptr : pod_tex.data();
    ctx.pod_texture_count = static_cast<uint32_t>(pod_tex.size());
    ctx.completed_buckets = completed_buckets;
    ctx.bucket_states = bucket_states;
    ctx.audit_states = &audit_states;
    ctx.cancel_flag = cancel_flag;
    ctx.tile_order = spiral_order.data();
    ctx.bucket_size = bkt;
    ctx.tiles_x = tiles_x;
    ctx.tiles_y = tiles_y;
    ctx.total_buckets = total_buckets;
    ctx.cam = to_camera_pod(make_camera_basis(w, h));
    ctx.inv_spp = 1.0f / static_cast<float>(cfg.spp);

    const uint32_t thread_count = std::min(static_cast<uint32_t>(slots.size()), kMaxBenchThreads);
    // Scalable Soft-Start/Soft-Stop waves:
    //   <= 64T      : up to  8 waves (preserves classic desktop/laptop ramp)
    //   65..256T    : 16 waves       (smooth multi-CCD / dual-socket server ramp)
    //   257..2048T  : 32 waves       (up to 1 Windows Processor Group per wave at 2048T)
    uint32_t target_waves = (thread_count > 256u) ? 32u : ((thread_count > 64u) ? 16u : 8u);
    if (clamped_ramp_ms > 0u && clamped_ramp_ms < target_waves) {
        target_waves = clamped_ramp_ms;
    }
    const uint32_t n_waves = (thread_count > 1u) ? std::min(std::min(kMaxRampWaves, target_waves), thread_count) : 1u;
    ctx.num_waves = n_waves;

    // Configure adaptive batched tile claiming for 64T..2048T systems
    if (thread_count >= 512u && static_cast<uint64_t>(total_buckets) >= static_cast<uint64_t>(thread_count) * 64ull) {
        ctx.bulk_batch = 8u;
        const uint32_t tail = std::max(thread_count * 8u, total_buckets / 4u);
        ctx.bulk_limit = (total_buckets > tail) ? (total_buckets - tail) : 0u;
    } else if (thread_count >= 64u && static_cast<uint64_t>(total_buckets) >= static_cast<uint64_t>(thread_count) * 16ull) {
        ctx.bulk_batch = 4u;
        const uint32_t tail = std::max(thread_count * 4u, total_buckets / 4u);
        ctx.bulk_limit = (total_buckets > tail) ? (total_buckets - tail) : 0u;
    } else {
        ctx.bulk_batch = 1u;
        ctx.bulk_limit = 0u;
    }

    const uint64_t primary_rays = static_cast<uint64_t>(w) * static_cast<uint64_t>(h) * static_cast<uint64_t>(cfg.spp);
    std::set<uint8_t> active_numa_nodes;
    for (uint32_t i = 0u; i < thread_count; ++i) {
        active_numa_nodes.insert(slots[i].numa_node);
    }
    const uint32_t slot_numa_used = std::max(1u, static_cast<uint32_t>(active_numa_nodes.size()));
    const uint32_t numa_used = numa_replicas.empty()
        ? slot_numa_used
        : std::max(slot_numa_used, static_cast<uint32_t>(numa_replicas.size()));
    const double target_ms = static_cast<double>(duration_sec) * 1000.0;

    SoakRenderResult result{};
    double sum_render_ms = 0.0;
    bool all_passes_tiles_ok = true;
    bool any_pass_skew_flagged = false;
    double max_pass_skew_pct = 0.0;
    std::string pass1_sha;
    uint8_t* last_written_buf = out_rgb24.data();
    BucketRenderStats last_pass_stats{};

    auto prepare_pass_counters = [&]() {
        ctx.next_bucket.store(0u, std::memory_order_relaxed);
        ctx.local_done.store(0u, std::memory_order_relaxed);
        ctx.pass_finished_workers.store(0u, std::memory_order_relaxed);
        std::fill(audit_states.begin(), audit_states.end(), static_cast<uint8_t>(0u));
        if (completed_buckets != nullptr) {
            completed_buckets->store(0u, std::memory_order_relaxed);
        }
        if (bucket_states != nullptr) {
            if (bucket_states->size() != total_buckets) {
                bucket_states->assign(total_buckets, 0u);
            } else {
                for (uint8_t& cell : *bucket_states) {
                    zapt_atomic_store_u8(cell, 0u);
                }
            }
        }
    };

    auto build_pass_stats = [&](const TripleClockSpan& clk, uint32_t actual_threads) -> BucketRenderStats {
        bool tiles_ok = true;
        for (uint8_t st : audit_states) {
            if (st != 2u) {
                tiles_ok = false;
                break;
            }
        }
        BucketRenderStats s{};
        s.render_ms = clk.qpc_ms;
        s.tick64_ms = clk.tick64_ms;
        s.tsc_delta = clk.tsc_delta;
        s.timer_skew_pct = clk.timer_skew_pct;
        s.timer_skew_flagged = clk.timer_skew_flagged;
        s.threads_used = actual_threads;
        s.pinned_ok = ctx.pinned_ok.load(std::memory_order_relaxed);
        s.numa_nodes_used = numa_used;
        s.total_buckets = total_buckets;
        s.buckets_done = ctx.local_done.load(std::memory_order_relaxed);
        s.all_tiles_completed = tiles_ok && (s.buckets_done == total_buckets);
        s.primary_rays = primary_rays;
        s.accel_build_ms = accel_build_ms;
        s.accel_tree_bytes = accel_tree_bytes;
        s.accel_hot_bytes = accel_hot_bytes;
        s.accel_cold_bytes = accel_cold_bytes;
        s.ramp_ms_used = (actual_threads > 1u) ? clamped_ramp_ms : 0u;
        return s;
    };

    // Spawn persistent worker pool once
    std::vector<WorkerParam> params;
#if defined(_WIN32)
    std::vector<HANDLE> handles;
#else
    std::vector<pthread_t> workers;
#endif
    if (thread_count > 0u) {
        bool events_ok = true;
#if defined(_WIN32)
        ctx.h_ready_event = CreateEventA(nullptr, TRUE, FALSE, nullptr);
        ctx.h_pass_done_event = CreateEventA(nullptr, TRUE, FALSE, nullptr);
        if (ctx.h_ready_event == nullptr || ctx.h_pass_done_event == nullptr) {
            events_ok = false;
        }
        for (uint32_t wv = 0u; wv < n_waves; ++wv) {
            ctx.h_wave_start[wv] = CreateEventA(nullptr, TRUE, FALSE, nullptr);
            if (ctx.h_wave_start[wv] == nullptr) {
                events_ok = false;
            }
        }
        if (!events_ok) {
            if (ctx.h_ready_event) { CloseHandle(ctx.h_ready_event); ctx.h_ready_event = nullptr; }
            if (ctx.h_pass_done_event) { CloseHandle(ctx.h_pass_done_event); ctx.h_pass_done_event = nullptr; }
            for (uint32_t wv = 0u; wv < n_waves; ++wv) {
                if (ctx.h_wave_start[wv]) { CloseHandle(ctx.h_wave_start[wv]); ctx.h_wave_start[wv] = nullptr; }
            }
            ctx.total_workers = 0u;
        }
#endif
        if (events_ok) {
            params.resize(thread_count);
#if defined(_WIN32)
            handles.reserve(thread_count);
#else
            workers.reserve(thread_count);
#endif
            for (uint32_t i = 0u; i < thread_count; ++i) {
                params[i].ctx = &ctx;
                params[i].slot = slots[i];
                params[i].wave_id = i % n_waves;
                params[i].pin_requested = (slots[i].number < 64u);
                auto nit = numa_replicas.find(slots[i].numa_node);
                if (nit != numa_replicas.end() && nit->second.mem != nullptr) {
                    params[i].accel_view = nit->second.view;
                    params[i].cold_shade = nit->second.cold_shade;
                } else {
                    params[i].accel_view = default_view;
                    params[i].cold_shade = default_cold;
                }
#if defined(_WIN32)
                HANDLE h_thread = CreateThread(nullptr, 0, persistent_worker_proc, &params[i], CREATE_SUSPENDED, nullptr);
                if (h_thread != nullptr) {
                    SetThreadPriority(h_thread, THREAD_PRIORITY_BELOW_NORMAL);
#ifdef THREAD_POWER_THROTTLING_CURRENT_VERSION
                    THREAD_POWER_THROTTLING_STATE tts{};
                    tts.Version = THREAD_POWER_THROTTLING_CURRENT_VERSION;
                    tts.ControlMask = THREAD_POWER_THROTTLING_EXECUTION_SPEED;
                    tts.StateMask = 0u;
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
#endif
            }
#if defined(_WIN32)
            ctx.total_workers = static_cast<uint32_t>(handles.size());
#else
            // Explicit >= 2 MB stack guarantees static musl (128 KB default stack) never overflows
            pthread_attr_t pattr;
            const bool have_attr = (pthread_attr_init(&pattr) == 0);
            if (have_attr) {
                size_t stack_bytes = 2u * 1024u * 1024u;
#ifdef PTHREAD_STACK_MIN
                if (static_cast<size_t>(PTHREAD_STACK_MIN) > stack_bytes) {
                    stack_bytes = static_cast<size_t>(PTHREAD_STACK_MIN);
                }
#endif
                (void)pthread_attr_setstacksize(&pattr, stack_bytes);
            }
            for (uint32_t i = 0u; i < thread_count; ++i) {
                pthread_t th{};
                const int rc = pthread_create(&th, have_attr ? &pattr : nullptr, persistent_worker_entry_posix, &params[i]);
                if (rc == 0) workers.push_back(th);
            }
            if (have_attr) (void)pthread_attr_destroy(&pattr);
            ctx.total_workers = static_cast<uint32_t>(workers.size());
#endif
        }
    }

    auto soak_t0 = Clock::now();
    bool cancelled = (cancel_flag != nullptr && cancel_flag->load(std::memory_order_relaxed));
    bool deferred_final_sha = false;
    uint32_t deferred_final_pass = 0u;
    BucketRenderStats deferred_final_stats{};
    double deferred_final_wall_ms = 0.0;

    if (ctx.total_workers > 0u) {
        const uint32_t hw_conc = std::thread::hardware_concurrency();
        const bool oversubscribed = (hw_conc > 0u) && (ctx.total_workers > hw_conc);
        // Full scalable 8/16/32-wave Soft-Start/Soft-Bridge/Soft-Stop on all native topologies (up to 2,048T);
        // skip Warmup/Cooldown spin loops only when custom --threads exceeds logical hardware concurrency.
        const bool do_ramp = (clamped_ramp_ms > 0u) && (ctx.total_workers > 1u) && !oversubscribed;
        ctx.keep_warm.store(do_ramp, std::memory_order_release);
        ctx.phase.store(static_cast<uint32_t>(do_ramp ? PoolPhase::Warmup : PoolPhase::Render), std::memory_order_release);

#if defined(_WIN32)
        for (HANDLE h_thread : handles) {
            ResumeThread(h_thread);
        }
        WaitForSingleObject(ctx.h_ready_event, INFINITE);
#else
        ctx.spawn_gate.set();
        ctx.ready_event.wait();
#endif

        // Pre-Timer Scalable 8/16/32-Wave Soft-Start with 40ms Wave-0 Vcore Pull-Down (strictly outside QPC timer)
        // Holding Wave 0 for an extra 40ms steps package voltage down from single-thread turbo
        // before Waves 1..N-1 engage, eliminating start-of-run EDC inrush spikes.
        if (do_ramp && !cancelled) {
            const uint32_t step_ms = std::max(1u, clamped_ramp_ms / n_waves);
            const uint32_t pre_pulldown_ms = (clamped_ramp_ms >= 80u) ? 40u : (clamped_ramp_ms / 2u);
            for (uint32_t wv = 0u; wv < n_waves; ++wv) {
                ctx.active_waves.store(wv + 1u, std::memory_order_release);
                #if defined(_WIN32)
                SetEvent(ctx.h_wave_start[wv]);
#else
                ctx.wave_start[wv].set();
#endif
                const uint32_t dwell_ms = (wv == 0u) ? (step_ms + pre_pulldown_ms) : step_ms;
                if (!sleep_interruptible_ms(dwell_ms, cancel_flag)) {
                    cancelled = true;
                    break;
                }
            }
            if (!cancelled) {
                ctx.prep_ready.store(0u, std::memory_order_relaxed);
                ctx.phase.store(static_cast<uint32_t>(PoolPhase::RenderPrep), std::memory_order_release);
                uint32_t prep_spins = 0u;
                while (ctx.prep_ready.load(std::memory_order_acquire) < ctx.total_workers) {
                    if (cancel_flag != nullptr && cancel_flag->load(std::memory_order_relaxed)) {
                        cancelled = true;
                        break;
                    }
                    zapt_cpu_relax();
                    if ((++prep_spins & 1023u) == 0u) {
                        std::this_thread::yield();
                    }
                }
            }
        }

        if (!cancelled) {
            soak_t0 = Clock::now();
            uint32_t pass_num = 1u;
            uint8_t* cur_buf = out_rgb24.data();

            // Launch Pass 1
            prepare_pass_counters();
            if (current_pass_out != nullptr) current_pass_out->store(1u, std::memory_order_relaxed);
            ctx.active_dst_rgb.store(cur_buf, std::memory_order_release);
            #if defined(_WIN32)
            ResetEvent(ctx.h_pass_done_event);
#else
            ctx.pass_done_event.reset();
#endif

            ctx.pass_clk = TripleClockSpan{};
            ctx.pass_clk.begin();
            ctx.pass_epoch.store(1u, std::memory_order_release);
            ctx.phase.store(static_cast<uint32_t>(PoolPhase::Render), std::memory_order_release);
            if (!do_ramp) {
                for (uint32_t wv = 0u; wv < n_waves; ++wv) {
#if defined(_WIN32)
                    SetEvent(ctx.h_wave_start[wv]);
#else
                    ctx.wave_start[wv].set();
#endif
                }
            }

            while (true) {
                // Interruptible wait: wakes immediately on pass completion (WAIT_OBJECT_0),
                // and polls cancel_flag every 20 ms to guarantee zero cancel-race deadlocks.
                // Exact pass end timestamp is stamped by the last worker before signaling pass_done_event.
                while (true) {
#if defined(_WIN32)
                    const bool done_now = (WaitForSingleObject(ctx.h_pass_done_event, 20u) == WAIT_OBJECT_0);
#else
                    const bool done_now = ctx.pass_done_event.wait_for_ms(20u);
#endif
                    if (done_now) {
                        break;
                    }
                    if (cancel_flag != nullptr && cancel_flag->load(std::memory_order_relaxed)) {
                        cancelled = true;
                        break;
                    }
                }

                if (cancelled || (cancel_flag != nullptr && cancel_flag->load(std::memory_order_relaxed))) {
                    cancelled = true;
                    break;
                }

                const BucketRenderStats pstats = build_pass_stats(ctx.pass_clk, ctx.total_workers);
                last_pass_stats = pstats;
                last_written_buf = cur_buf;
                ++result.passes_completed;
                sum_render_ms += pstats.render_ms;
                if (result.passes_completed == 1u) result.first_pass_ms = pstats.render_ms;
                result.last_pass_ms = pstats.render_ms;
                if (!pstats.all_tiles_completed) all_passes_tiles_ok = false;
                if (pstats.timer_skew_flagged) any_pass_skew_flagged = true;
                if (pstats.timer_skew_pct > max_pass_skew_pct) max_pass_skew_pct = pstats.timer_skew_pct;

                const double wall_ms = std::chrono::duration<double, std::milli>(Clock::now() - soak_t0).count();
                const bool need_next = (duration_sec > 0u) && (wall_ms < target_ms);

                if (need_next && use_ping_pong) {
                    // Zero-stall handoff (<50 us): launch Pass N+1 into opposite ping-pong buffer BEFORE verifying Pass N!
                    uint8_t* completed_buf = cur_buf;
                    const uint32_t completed_pass = pass_num;
                    ++pass_num;
                    cur_buf = (completed_buf == out_rgb24.data()) ? ping_buf.data() : out_rgb24.data();

                    prepare_pass_counters();
                    if (current_pass_out != nullptr) current_pass_out->store(pass_num, std::memory_order_relaxed);
                    ctx.active_dst_rgb.store(cur_buf, std::memory_order_release);
#if defined(_WIN32)
                    ResetEvent(ctx.h_pass_done_event);
#else
                    ctx.pass_done_event.reset();
#endif
                    ctx.pass_clk = TripleClockSpan{};
                    ctx.pass_clk.begin();
                    ctx.pass_epoch.store(pass_num, std::memory_order_release);

                    // Background 0-byte integrity check on completed_buf while workers saturate Pass N+1.
                    // For <=32 MB (1080p/2K/4K), sub-millisecond full-buffer memcmp against Pass 1 eliminates
                    // the ~49 ms scalar SHA-256 bottleneck on sub-50 ms high-core-count passes while checking every byte;
                    // full RFC 6234 SHA-256 of Pass 1 and Final Pass is cross-checked post-cooldown.
                    if (use_fast_memcmp) {
                        if (completed_pass == 1u) {
                            std::memcpy(ref_pass1_buf.data(), completed_buf, expected_rgb);
                            has_ref_pass1 = true;
                        } else if (std::memcmp(completed_buf, ref_pass1_buf.data(), expected_rgb) != 0) {
                            ++result.sha_mismatches;
                            if (live_sha_mismatches_out != nullptr) {
                                live_sha_mismatches_out->store(result.sha_mismatches, std::memory_order_relaxed);
                            }
                        }
                    } else {
                        const std::string psha = sha256_hex(completed_buf, expected_rgb);
                        if (completed_pass == 1u) {
                            pass1_sha = psha;
                        } else if (psha != pass1_sha) {
                            ++result.sha_mismatches;
                            if (live_sha_mismatches_out != nullptr) {
                                live_sha_mismatches_out->store(result.sha_mismatches, std::memory_order_relaxed);
                            }
                        }
                    }
                    if (on_pass) {
                        on_pass(completed_pass, pstats, wall_ms, result.sha_mismatches);
                    }
                    continue;
                }

                if (!need_next) {
                    // V1.27X Zero-Spike Cooldown Handoff:
                    // Exit render loop IMMEDIATELY so workers transition straight from Render/Soft-Bridge
                    // into Reverse-Wave Cooldown with zero pre-cooldown SHA-256 idle stall.
                    if (duration_sec > 0u) {
                        deferred_final_sha = true;
                        deferred_final_pass = pass_num;
                        deferred_final_stats = pstats;
                        deferred_final_wall_ms = wall_ms;
                    }
                    break;
                }

                // Non-ping-pong intermediate soak pass (>256 MB FB): workers stay warm via Soft-Bridge
                // during SHA-256 verification, avoiding Vcore shoot-up before Pass N+1.
                if (duration_sec > 0u) {
                    const std::string psha = sha256_hex(cur_buf, expected_rgb);
                    if (pass_num == 1u) {
                        pass1_sha = psha;
                    } else if (psha != pass1_sha) {
                        ++result.sha_mismatches;
                        if (live_sha_mismatches_out != nullptr) {
                            live_sha_mismatches_out->store(result.sha_mismatches, std::memory_order_relaxed);
                        }
                    }
                    if (on_pass) {
                        on_pass(pass_num, pstats, wall_ms, result.sha_mismatches);
                    }
                }

                ++pass_num;
                prepare_pass_counters();
                if (current_pass_out != nullptr) current_pass_out->store(pass_num, std::memory_order_relaxed);
                ctx.active_dst_rgb.store(cur_buf, std::memory_order_release);
#if defined(_WIN32)
                ResetEvent(ctx.h_pass_done_event);
#else
                ctx.pass_done_event.reset();
#endif
                ctx.pass_clk = TripleClockSpan{};
                ctx.pass_clk.begin();
                ctx.pass_epoch.store(pass_num, std::memory_order_release);
            }
        }

        // Post-Timer Reverse-Wave Soft-Stop (strictly outside QPC timer, skipped on Cancel)
        ctx.keep_warm.store(false, std::memory_order_release);
        if (do_ramp && !cancelled) {
            ctx.active_waves.store(n_waves, std::memory_order_release);
            ctx.phase.store(static_cast<uint32_t>(PoolPhase::Cooldown), std::memory_order_release);
            const uint32_t step_ms = std::max(1u, clamped_ramp_ms / n_waves);
            for (uint32_t rem_w = n_waves; rem_w-- > 0u;) {
                ctx.active_waves.store(rem_w, std::memory_order_release);
                if (rem_w > 0u && !sleep_interruptible_ms(step_ms, cancel_flag)) {
                    break;
                }
            }
        }

        // Clean shutdown: release any parked waves and join all workers
        ctx.phase.store(static_cast<uint32_t>(PoolPhase::Exit), std::memory_order_release);
        ctx.active_waves.store(0u, std::memory_order_release);
        for (uint32_t wv = 0u; wv < n_waves; ++wv) {
#if defined(_WIN32)
            if (ctx.h_wave_start[wv]) SetEvent(ctx.h_wave_start[wv]);
#else
            ctx.wave_start[wv].set();
#endif
        }
#if defined(_WIN32)
        for (HANDLE h_thread : handles) {
            WaitForSingleObject(h_thread, INFINITE);
            CloseHandle(h_thread);
        }
#else
        for (pthread_t th : workers) {
            (void)pthread_join(th, nullptr);
        }
#endif

        // Ensure out_rgb24 holds the final completed pass pixels without reallocating out_rgb24
        if (!cancelled && last_written_buf != out_rgb24.data() && expected_rgb > 0u) {
            std::memcpy(out_rgb24.data(), last_written_buf, expected_rgb);
        }

        // Verify final soak pass SHA-256 cleanly AFTER Cooldown & worker shutdown
        if (deferred_final_sha && !cancelled) {
            const std::string psha = sha256_hex(out_rgb24.data(), expected_rgb);
            if (use_fast_memcmp && has_ref_pass1) {
                const bool bytes_ok = (std::memcmp(out_rgb24.data(), ref_pass1_buf.data(), expected_rgb) == 0);
                pass1_sha = sha256_hex(ref_pass1_buf.data(), expected_rgb);
                if (!bytes_ok || psha != pass1_sha) {
                    ++result.sha_mismatches;
                    if (live_sha_mismatches_out != nullptr) {
                        live_sha_mismatches_out->store(result.sha_mismatches, std::memory_order_relaxed);
                    }
                }
            } else if (deferred_final_pass == 1u) {
                pass1_sha = psha;
            } else if (psha != pass1_sha) {
                ++result.sha_mismatches;
                if (live_sha_mismatches_out != nullptr) {
                    live_sha_mismatches_out->store(result.sha_mismatches, std::memory_order_relaxed);
                }
            }
            if (on_pass) {
                on_pass(deferred_final_pass, deferred_final_stats, deferred_final_wall_ms, result.sha_mismatches);
            }
        }
    } else {
        // Inline single-threaded fallback (when thread_count == 0 or CreateThread unavailable)
        std::vector<uint8_t> local_rgb(static_cast<size_t>(bkt) * static_cast<size_t>(bkt) * 3u, 0u);
        soak_t0 = Clock::now();
        uint32_t pass_num = 1u;
        while (true) {
            if (cancel_flag != nullptr && cancel_flag->load(std::memory_order_relaxed)) {
                cancelled = true;
                break;
            }
            prepare_pass_counters();
            if (current_pass_out != nullptr) current_pass_out->store(pass_num, std::memory_order_relaxed);
            TripleClockSpan clk{};
            clk.begin();
            render_pass_buckets(ctx, default_view, default_cold, out_rgb24.data(), local_rgb.data());
            clk.end();
            if (cancel_flag != nullptr && cancel_flag->load(std::memory_order_relaxed)) {
                cancelled = true;
                break;
            }
            const BucketRenderStats pstats = build_pass_stats(clk, 1u);
            last_pass_stats = pstats;
            ++result.passes_completed;
            sum_render_ms += pstats.render_ms;
            if (result.passes_completed == 1u) result.first_pass_ms = pstats.render_ms;
            result.last_pass_ms = pstats.render_ms;
            if (!pstats.all_tiles_completed) all_passes_tiles_ok = false;
            if (pstats.timer_skew_flagged) any_pass_skew_flagged = true;
            if (pstats.timer_skew_pct > max_pass_skew_pct) max_pass_skew_pct = pstats.timer_skew_pct;

            const double wall_ms = std::chrono::duration<double, std::milli>(Clock::now() - soak_t0).count();
            if (duration_sec > 0u) {
                const std::string psha = sha256_hex(out_rgb24);
                if (pass_num == 1u) pass1_sha = psha;
                else if (psha != pass1_sha) {
                    ++result.sha_mismatches;
                    if (live_sha_mismatches_out != nullptr) {
                        live_sha_mismatches_out->store(result.sha_mismatches, std::memory_order_relaxed);
                    }
                }
                if (on_pass) on_pass(pass_num, pstats, wall_ms, result.sha_mismatches);
            }
            if (duration_sec == 0u || wall_ms >= target_ms) break;
            ++pass_num;
        }
    }

#if defined(_WIN32)
    if (ctx.h_ready_event) CloseHandle(ctx.h_ready_event);
    if (ctx.h_pass_done_event) CloseHandle(ctx.h_pass_done_event);
    for (uint32_t wv = 0u; wv < n_waves; ++wv) {
        if (ctx.h_wave_start[wv]) CloseHandle(ctx.h_wave_start[wv]);
    }
#endif
    for (auto& kv : numa_replicas) {
        destroy_numa_replica(kv.second);
    }

    result.total_wall_ms = std::chrono::duration<double, std::milli>(Clock::now() - soak_t0).count();
    result.cancelled = cancelled;
    result.agg_stats = last_pass_stats;
    result.agg_stats.timer_skew_flagged = any_pass_skew_flagged;
    result.agg_stats.timer_skew_pct = max_pass_skew_pct;
    if (result.passes_completed > 0u) {
        result.agg_stats.render_ms = sum_render_ms / static_cast<double>(result.passes_completed);
    }
    result.agg_stats.all_tiles_completed = all_passes_tiles_ok && (result.passes_completed > 0u) && !cancelled;
    return result;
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
    uint32_t bucket_size,
    uint32_t ramp_ms) {
    const SoakRenderResult sr = render_soak_mt(
        scene, cfg, isa, slots, out_rgb24,
        0u, ramp_ms, completed_buckets, bucket_states, cancel_flag, bucket_size);
    return sr.agg_stats;
}

} // namespace zapt
