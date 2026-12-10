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
#include <intrin.h>
#include "core/cpu_topology.h"
#include "guard/verify_guard.h"
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace zapt {
namespace {

std::string trim_spaces(const std::string& s) {
    size_t start = 0;
    while (start < s.size() && (s[start] == ' ' || s[start] == '\t' || s[start] == '\0')) {
        ++start;
    }
    size_t end = s.size();
    while (end > start && (s[end - 1] == ' ' || s[end - 1] == '\t' || s[end - 1] == '\0')) {
        --end;
    }
    return s.substr(start, end - start);
}

std::string read_cpu_brand() {
    int regs[4]{};
    __cpuid(regs, static_cast<int>(0x80000000u));
    const uint32_t max_ext = static_cast<uint32_t>(regs[0]);
    if (max_ext < 0x80000004u) {
        return "Unknown x86-64 CPU";
    }
    char brand[49]{};
    for (uint32_t i = 0; i < 3u; ++i) {
        int part[4]{};
        __cpuid(part, static_cast<int>(0x80000002u + i));
        std::memcpy(brand + i * 16u, part, 16u);
    }
    brand[48] = '\0';
    std::string cleaned = trim_spaces(std::string(brand));
    return cleaned.empty() ? "Unknown x86-64 CPU" : cleaned;
}

struct CpuSetMeta {
    uint8_t efficiency_class = 0;
    uint8_t scheduling_class = 0;
    uint8_t numa_node = 0;
};

using SlotKey = std::pair<uint16_t, uint8_t>;

std::map<SlotKey, CpuSetMeta> query_cpu_set_metadata() {
    std::map<SlotKey, CpuSetMeta> meta;
    ULONG len = 0;
    GetSystemCpuSetInformation(nullptr, 0u, &len, GetCurrentProcess(), 0u);
    if (len == 0u) {
        return meta;
    }
    std::vector<uint8_t> buf(len, 0u);
    if (!GetSystemCpuSetInformation(
            reinterpret_cast<PSYSTEM_CPU_SET_INFORMATION>(buf.data()),
            len, &len, GetCurrentProcess(), 0u)) {
        return meta;
    }
    size_t offset = 0;
    while (offset < static_cast<size_t>(len)) {
        const auto* entry = reinterpret_cast<const SYSTEM_CPU_SET_INFORMATION*>(buf.data() + offset);
        if (entry->Size == 0u) {
            break;
        }
        if (entry->Type == CpuSetInformation) {
            const SlotKey key{entry->CpuSet.Group, entry->CpuSet.LogicalProcessorIndex};
            CpuSetMeta m{};
            m.efficiency_class = entry->CpuSet.EfficiencyClass;
            m.scheduling_class = entry->CpuSet.SchedulingClass;
            m.numa_node = entry->CpuSet.NumaNodeIndex;
            meta[key] = m;
        }
        offset += entry->Size;
    }
    return meta;
}

void query_cache_topology(CpuInfo& info, std::map<SlotKey, uint64_t>& out_slot_l3) {
    DWORD byte_len = 0;
    GetLogicalProcessorInformationEx(RelationCache, nullptr, &byte_len);
    if (byte_len == 0u) {
        return;
    }
    std::vector<uint8_t> buf(byte_len, 0u);
    if (!GetLogicalProcessorInformationEx(
            RelationCache,
            reinterpret_cast<PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX>(buf.data()),
            &byte_len)) {
        return;
    }
    uint32_t min_l1d_kb = 0xFFFFFFFFu;
    uint32_t min_l2_kb = 0xFFFFFFFFu;
    uint32_t max_l2_kb = 0u;
    uint32_t l3_slices = 0u;
    uint64_t max_l3_slice = 0u;
    uint64_t sum_l3 = 0u;
    size_t offset = 0;
    while (offset < static_cast<size_t>(byte_len)) {
        const auto* entry =
            reinterpret_cast<const SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX*>(buf.data() + offset);
        if (entry->Size == 0u) {
            break;
        }
        if (entry->Relationship == RelationCache) {
            const CACHE_RELATIONSHIP& c = entry->Cache;
            const uint64_t cbytes = static_cast<uint64_t>(c.CacheSize);
            if (c.Level == 1u && (c.Type == CacheData || c.Type == CacheUnified)) {
                const uint32_t kb = static_cast<uint32_t>(cbytes / 1024ull);
                if (kb > 0u && kb < min_l1d_kb) min_l1d_kb = kb;
            } else if (c.Level == 2u) {
                const uint32_t kb = static_cast<uint32_t>(cbytes / 1024ull);
                if (kb > 0u && kb < min_l2_kb) min_l2_kb = kb;
                if (kb > max_l2_kb) max_l2_kb = kb;
            } else if (c.Level == 3u && cbytes > 0u) {
                ++l3_slices;
                sum_l3 += cbytes;
                if (cbytes > max_l3_slice) max_l3_slice = cbytes;
                const WORD gc = (c.GroupCount == 0u) ? 1u : c.GroupCount;
                const GROUP_AFFINITY* gms = (c.GroupCount == 0u) ? &c.GroupMask : c.GroupMasks;
                for (WORD g = 0; g < gc; ++g) {
                    const GROUP_AFFINITY& gm = gms[g];
                    for (uint8_t bit = 0; bit < 64u; ++bit) {
                        if ((gm.Mask & (static_cast<KAFFINITY>(1ull) << bit)) != 0u) {
                            const SlotKey key{gm.Group, bit};
                            if (cbytes > out_slot_l3[key]) out_slot_l3[key] = cbytes;
                        }
                    }
                }
            }
        }
        offset += entry->Size;
    }
    if (min_l1d_kb != 0xFFFFFFFFu) info.l1d_kb = min_l1d_kb;
    info.l2_kb = max_l2_kb;
    info.l2_min_kb = (min_l2_kb != 0xFFFFFFFFu) ? min_l2_kb : max_l2_kb;
    info.l3_slices = l3_slices;
    info.l3_slice_bytes = max_l3_slice;
    info.l3_total_bytes = sum_l3;
}

} // namespace

bool disable_process_power_throttling() {
#ifdef PROCESS_POWER_THROTTLING_CURRENT_VERSION
    PROCESS_POWER_THROTTLING_STATE pts{};
    pts.Version = PROCESS_POWER_THROTTLING_CURRENT_VERSION;
    pts.ControlMask = PROCESS_POWER_THROTTLING_EXECUTION_SPEED;
    pts.StateMask = 0u;
    return SetProcessInformation(GetCurrentProcess(), ProcessPowerThrottling, &pts, sizeof(pts)) != FALSE;
#else
    return false;
#endif
}

uint32_t hw_threads_in_first_n_cores(const CpuInfo& cpu, uint32_t core_count) {
    const uint32_t clamped = std::clamp(core_count, 1u, std::max(1u, cpu.physical_cores));
    uint32_t sum = 0;
    for (uint32_t c = 0; c < clamped && c < cpu.cores.size(); ++c) {
        sum += static_cast<uint32_t>(cpu.cores[c].slots.size());
    }
    return std::max(1u, sum);
}

uint32_t core_index_for_logical_slot(const CpuInfo& cpu, uint32_t logical_slot_index) {
    uint32_t cursor = 0u;
    for (uint32_t c = 0u; c < static_cast<uint32_t>(cpu.cores.size()); ++c) {
        const uint32_t n = static_cast<uint32_t>(cpu.cores[c].slots.size());
        if (logical_slot_index < cursor + n) {
            return c;
        }
        cursor += n;
    }
    return 0u;
}

std::string classify_cache_advisory(const CpuInfo& cpu,
                                    uint32_t cores_used,
                                    uint64_t tree_bytes,
                                    uint64_t hot_bytes,
                                    uint64_t cold_and_tex_bytes,
                                    PinMode pin_mode,
                                    const std::vector<uint32_t>* pinned_indices) {
    // hot_bytes already includes tree_bytes; total_ws covers Tree + HotTris/TriBlocks + ColdShade + Textures
    const uint64_t total_ws = hot_bytes + cold_and_tex_bytes;

    // 1. Check strict L1D / L0D residency (reserving 25% of L1D for thread-private stack/tile buffers)
    const uint64_t l1d_bytes = static_cast<uint64_t>(cpu.l1d_kb > 0u ? cpu.l1d_kb : 32u) * 1024ull;
    if (total_ws > 0u && total_ws <= (l1d_bytes * 3ull) / 4ull) {
        return "L1D-RESIDENT (Pure ALU/SIMD Compute)";
    }

    // 2. Check strict L2 residency (fits inside private/cluster L2 even on L3-less LP-E & mobile cores)
    const uint32_t eff_l2_kb = (cpu.l2_min_kb > 0u) ? cpu.l2_min_kb : cpu.l2_kb;
    const uint64_t l2_bytes = static_cast<uint64_t>(eff_l2_kb) * 1024ull;
    if (l2_bytes > 0u && total_ws <= (l2_bytes * 7ull) / 8ull) {
        return "L2-RESIDENT (All-Core & LP-E Friendly)";
    }

    std::vector<uint32_t> active_cores;
    if (pin_mode == PinMode::Cores && pinned_indices != nullptr && !pinned_indices->empty()) {
        for (uint32_t ci : *pinned_indices) {
            if (ci < cpu.cores.size()) active_cores.push_back(ci);
        }
    } else if (pin_mode == PinMode::Threads && pinned_indices != nullptr && !pinned_indices->empty()) {
        std::set<uint32_t> unique_cores;
        for (uint32_t ti : *pinned_indices) {
            if (ti < cpu.all_slots.size()) {
                unique_cores.insert(core_index_for_logical_slot(cpu, ti));
            }
        }
        active_cores.assign(unique_cores.begin(), unique_cores.end());
    } else {
        const uint32_t check_n = std::min(cores_used, static_cast<uint32_t>(cpu.cores.size()));
        active_cores.reserve(check_n);
        for (uint32_t c = 0u; c < check_n; ++c) {
            active_cores.push_back(c);
        }
    }

    uint32_t l3_cores = 0u;
    uint32_t l3_less_cores = 0u;
    uint64_t eff_l3_slice = 0u;
    for (uint32_t ci : active_cores) {
        const PhysicalCore& pc = cpu.cores[ci];
        if (!pc.has_l3) {
            ++l3_less_cores;
        } else {
            ++l3_cores;
            if (pc.l3_bytes > 0u) {
                eff_l3_slice = (eff_l3_slice == 0u) ? pc.l3_bytes : std::min(eff_l3_slice, pc.l3_bytes);
            }
        }
    }
    if (eff_l3_slice == 0u) {
        eff_l3_slice = cpu.l3_slice_bytes;
    }

    if (l3_less_cores > 0u && l3_cores == 0u) {
        return "DRAM-STREAMING (Pinned L3-less LP-E Cores Only)";
    }
    if (eff_l3_slice == 0u) {
        return "DRAM-STREAMING (No L3 Reported)";
    }
    if (l3_less_cores > 0u) {
        if (total_ws <= eff_l3_slice) return "L3-RESIDENT on P/E + DRAM-STREAM on LP-E";
        if (hot_bytes <= eff_l3_slice) return "HOT-L3 on P/E + DRAM-STREAM on LP-E";
        return "EXTREME DRAM/IMC SPILL (Exceeds L3 Slice)";
    }
    if (total_ws <= eff_l3_slice) return "L3-RESIDENT (Compute-Bound)";
    if (hot_bytes <= eff_l3_slice) return "HOT-L3 / COLD-STREAM (Hybrid L3 + IMC)";
    if (tree_bytes <= eff_l3_slice) return "TREE-L3 / TRI-STREAM (Hybrid IMC + L3)";
    return "EXTREME DRAM/IMC SPILL (Exceeds L3 Slice)";
}

CpuInfo query_cpu_info() {
    CpuInfo info{};
    info.power_throttling_disabled = disable_process_power_throttling();
    info.guard = query_verify_guard_env();
    info.brand = read_cpu_brand();

    int regs0[4]{};
    __cpuid(regs0, 0);
    const int max_leaf = regs0[0];
    if (max_leaf >= 1) {
        int regs1[4]{};
        __cpuid(regs1, 1);
        const uint32_t ecx1 = static_cast<uint32_t>(regs1[2]);
        info.has_sse42 = (ecx1 & (1u << 20u)) != 0u;
        const bool has_osxsave = (ecx1 & (1u << 27u)) != 0u;
        const bool has_avx = (ecx1 & (1u << 28u)) != 0u;
        if (has_osxsave && has_avx && max_leaf >= 7) {
            const uint64_t xcr0 = _xgetbv(0);
            const bool os_avx = (xcr0 & 0x6ull) == 0x6ull;
            const bool os_avx512 = (xcr0 & 0xE6ull) == 0xE6ull;
            int regs7[4]{};
            __cpuidex(regs7, 7, 0);
            const uint32_t ebx7 = static_cast<uint32_t>(regs7[1]);
            info.has_avx2 = os_avx && ((ebx7 & (1u << 5u)) != 0u);
            constexpr uint32_t kAvx512Mask =
                (1u << 16u) | (1u << 17u) | (1u << 28u) | (1u << 30u) | (1u << 31u);
            info.has_avx512 = os_avx512 && ((ebx7 & kAvx512Mask) == kAvx512Mask);
        }
    }

    if (info.has_avx512) info.best_isa = IsaPath::AVX512;
    else if (info.has_avx2) info.best_isa = IsaPath::AVX2;
    else if (info.has_sse42) info.best_isa = IsaPath::SSE42;
    else info.best_isa = IsaPath::Scalar;

    const WORD active_groups = GetActiveProcessorGroupCount();
    info.processor_groups = (active_groups > 0u) ? static_cast<uint32_t>(active_groups) : 1u;

    ULONG highest_numa = 0;
    if (GetNumaHighestNodeNumber(&highest_numa)) {
        info.numa_nodes = static_cast<uint32_t>(highest_numa) + 1u;
    }

    const std::map<SlotKey, CpuSetMeta> cpuset_meta = query_cpu_set_metadata();
    std::map<SlotKey, uint64_t> slot_l3;
    query_cache_topology(info, slot_l3);
    const bool have_l3_map = !slot_l3.empty();

    DWORD byte_len = 0;
    GetLogicalProcessorInformationEx(RelationProcessorCore, nullptr, &byte_len);
    if (byte_len > 0u) {
        std::vector<uint8_t> buf(byte_len, 0u);
        if (GetLogicalProcessorInformationEx(
                RelationProcessorCore,
                reinterpret_cast<PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX>(buf.data()),
                &byte_len)) {
            size_t offset = 0;
            while (offset < static_cast<size_t>(byte_len)) {
                const auto* entry =
                    reinterpret_cast<const SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX*>(buf.data() + offset);
                if (entry->Size == 0u) break;
                if (entry->Relationship == RelationProcessorCore) {
                    PhysicalCore core{};
                    core.efficiency_class = entry->Processor.EfficiencyClass;
                    core.scheduling_class = 0u;
                    core.numa_node = 0u;
                    core.has_l3 = !have_l3_map;
                    core.l3_bytes = 0u;
                    for (WORD g = 0; g < entry->Processor.GroupCount; ++g) {
                        const GROUP_AFFINITY& gm = entry->Processor.GroupMask[g];
                        for (uint8_t bit = 0; bit < 64u; ++bit) {
                            if ((gm.Mask & (static_cast<KAFFINITY>(1ull) << bit)) != 0u) {
                                uint8_t slot_numa = 0u;
                                const SlotKey key{gm.Group, bit};
                                const auto mit = cpuset_meta.find(key);
                                if (mit != cpuset_meta.end()) {
                                    if (mit->second.efficiency_class > core.efficiency_class) {
                                        core.efficiency_class = mit->second.efficiency_class;
                                    }
                                    if (mit->second.scheduling_class > core.scheduling_class) {
                                        core.scheduling_class = mit->second.scheduling_class;
                                    }
                                    slot_numa = mit->second.numa_node;
                                    core.numa_node = slot_numa;
                                }
                                core.slots.push_back({gm.Group, bit, slot_numa});
                                const auto lit = slot_l3.find(key);
                                if (lit != slot_l3.end() && lit->second > 0u) {
                                    core.has_l3 = true;
                                    if (lit->second > core.l3_bytes) core.l3_bytes = lit->second;
                                }
                            }
                        }
                    }
                    if (!core.slots.empty()) info.cores.push_back(std::move(core));
                }
                offset += entry->Size;
            }
        }
    }

    if (info.cores.empty()) {
        PhysicalCore fallback{};
        fallback.has_l3 = true;
        fallback.slots.push_back({0u, 0u, 0u});
        info.cores.push_back(std::move(fallback));
    }

    std::set<uint16_t> tier_keys;
    uint32_t l3_less_count = 0u;
    for (const PhysicalCore& c : info.cores) {
        const uint16_t tk = static_cast<uint16_t>((c.has_l3 ? 0x100u : 0x000u) | c.efficiency_class);
        tier_keys.insert(tk);
        if (have_l3_map && !c.has_l3) ++l3_less_count;
    }
    info.core_tiers = static_cast<uint32_t>(std::max<size_t>(1u, tier_keys.size()));
    info.l3_less_cores = l3_less_count;
    info.is_hybrid = (info.core_tiers > 1u) || (l3_less_count > 0u);

    std::sort(info.cores.begin(), info.cores.end(), [](const PhysicalCore& a, const PhysicalCore& b) {
        if (a.has_l3 != b.has_l3) return a.has_l3 && !b.has_l3;
        if (a.efficiency_class != b.efficiency_class) return a.efficiency_class > b.efficiency_class;
        if (a.scheduling_class != b.scheduling_class) return a.scheduling_class > b.scheduling_class;
        if (a.slots.size() != b.slots.size()) return a.slots.size() > b.slots.size();
        if (a.slots[0].group != b.slots[0].group) return a.slots[0].group < b.slots[0].group;
        return a.slots[0].number < b.slots[0].number;
    });

    for (uint32_t i = 0; i < info.cores.size(); ++i) {
        info.cores[i].core_index = i;
        for (const ThreadSlot& sl : info.cores[i].slots) {
            info.all_slots.push_back(sl);
        }
    }
    info.physical_cores = static_cast<uint32_t>(info.cores.size());
    info.logical_threads = static_cast<uint32_t>(info.all_slots.size());
    info.single_core_threads = static_cast<uint32_t>(info.cores[0].slots.size());

    char topo_buf[192]{};
    const double l3_slice_mb = static_cast<double>(info.l3_slice_bytes) / (1024.0 * 1024.0);
    if (info.is_hybrid) {
        if (info.l3_less_cores > 0u) {
            std::snprintf(topo_buf, sizeof(topo_buf),
                "Hybrid %uC/%uT (%u tiers, %u L3-less) | %ux%.0f MB L3 | %u KB L1D",
                info.physical_cores, info.logical_threads, info.core_tiers, info.l3_less_cores,
                info.l3_slices, l3_slice_mb, info.l1d_kb);
        } else {
            std::snprintf(topo_buf, sizeof(topo_buf),
                "Hybrid %uC/%uT (%u tiers) | %ux%.0f MB L3 | %u KB L1D",
                info.physical_cores, info.logical_threads, info.core_tiers,
                info.l3_slices, l3_slice_mb, info.l1d_kb);
        }
    } else {
        std::snprintf(topo_buf, sizeof(topo_buf),
            "Symmetric %uC/%uT | %ux%.0f MB L3 | %u KB L1D",
            info.physical_cores, info.logical_threads,
            info.l3_slices, l3_slice_mb, info.l1d_kb);
    }
    info.topology_summary = topo_buf;

    MEMORYSTATUSEX mem{};
    mem.dwLength = sizeof(mem);
    if (GlobalMemoryStatusEx(&mem)) {
        info.ram_mb = static_cast<uint64_t>(mem.ullTotalPhys / (1024ull * 1024ull));
        info.avail_ram_mb = static_cast<uint64_t>(mem.ullAvailPhys / (1024ull * 1024ull));
    }
    return info;
}

std::vector<ThreadSlot> build_thread_slots(
    const CpuInfo& cpu,
    uint32_t requested_cores,
    uint32_t requested_threads,
    uint32_t& out_cores_used) {
    const uint32_t max_cores = std::max(1u, static_cast<uint32_t>(cpu.cores.size()));
    const uint32_t core_count = std::clamp((requested_cores == 0u) ? max_cores : requested_cores, 1u, max_cores);
    size_t max_smt = 1;
    for (uint32_t c = 0; c < core_count; ++c) {
        max_smt = std::max(max_smt, cpu.cores[c].slots.size());
    }
    std::vector<ThreadSlot> pool;
    pool.reserve(static_cast<size_t>(core_count) * max_smt);
    for (size_t smt = 0; smt < max_smt; ++smt) {
        for (uint32_t c = 0; c < core_count; ++c) {
            if (smt < cpu.cores[c].slots.size()) pool.push_back(cpu.cores[c].slots[smt]);
        }
    }
    if (pool.empty()) pool.push_back({0u, 0u, 0u});
    uint32_t target_threads = (requested_threads == 0u) ? static_cast<uint32_t>(pool.size()) : requested_threads;
    target_threads = std::clamp(target_threads, 1u, kMaxBenchThreads);
    out_cores_used = std::min(core_count, target_threads);
    std::vector<ThreadSlot> out;
    out.reserve(target_threads);
    for (uint32_t i = 0; i < target_threads; ++i) {
        out.push_back(pool[static_cast<size_t>(i) % pool.size()]);
    }
    return out;
}

std::vector<ThreadSlot> build_manual_thread_slots(
    const CpuInfo& cpu,
    PinMode pin_mode,
    const std::vector<uint32_t>& pinned_indices,
    uint32_t& out_cores_used) {
    if (pin_mode == PinMode::Auto || pinned_indices.empty()) {
        return build_thread_slots(cpu, cpu.physical_cores, cpu.logical_threads, out_cores_used);
    }

    std::vector<uint32_t> sorted = pinned_indices;
    std::sort(sorted.begin(), sorted.end());
    sorted.erase(std::unique(sorted.begin(), sorted.end()), sorted.end());

    std::vector<ThreadSlot> out;
    if (pin_mode == PinMode::Cores) {
        std::vector<uint32_t> valid_cores;
        valid_cores.reserve(sorted.size());
        size_t max_smt = 1u;
        for (uint32_t ci : sorted) {
            if (ci < cpu.cores.size() && !cpu.cores[ci].slots.empty()) {
                valid_cores.push_back(ci);
                max_smt = std::max(max_smt, cpu.cores[ci].slots.size());
            }
        }
        if (valid_cores.empty()) {
            return build_thread_slots(cpu, 1u, 1u, out_cores_used);
        }
        out.reserve(std::min<size_t>(valid_cores.size() * max_smt, kMaxBenchThreads));
        // SMT round-robin across exact user-selected physical cores
        for (size_t smt = 0u; smt < max_smt && out.size() < kMaxBenchThreads; ++smt) {
            for (uint32_t ci : valid_cores) {
                if (smt < cpu.cores[ci].slots.size()) {
                    out.push_back(cpu.cores[ci].slots[smt]);
                    if (out.size() >= kMaxBenchThreads) break;
                }
            }
        }
        out_cores_used = std::min(static_cast<uint32_t>(valid_cores.size()),
                                  static_cast<uint32_t>(out.size()));
    } else {
        // PinMode::Threads — exact user-selected logical slots in cpu.all_slots[]
        std::set<uint32_t> distinct_cores;
        out.reserve(std::min<size_t>(sorted.size(), kMaxBenchThreads));
        for (uint32_t ti : sorted) {
            if (ti < cpu.all_slots.size()) {
                out.push_back(cpu.all_slots[ti]);
                distinct_cores.insert(core_index_for_logical_slot(cpu, ti));
                if (out.size() >= kMaxBenchThreads) break;
            }
        }
        if (out.empty()) {
            return build_thread_slots(cpu, 1u, 1u, out_cores_used);
        }
        out_cores_used = std::max(1u, static_cast<uint32_t>(distinct_cores.size()));
    }

    if (out.empty()) {
        out.push_back({0u, 0u, 0u});
        out_cores_used = 1u;
    }
    return out;
}

std::vector<ThreadSlot> resolve_thread_slots(
    const CpuInfo& cpu,
    const BenchRequest& req,
    uint32_t& out_cores_used) {
    if (req.pin_mode != PinMode::Auto && !req.pinned_indices.empty()) {
        return build_manual_thread_slots(cpu, req.pin_mode, req.pinned_indices, out_cores_used);
    }
    return build_thread_slots(cpu, req.requested_cores, req.requested_threads, out_cores_used);
}

} // namespace zapt
