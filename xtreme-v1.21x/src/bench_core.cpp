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
#include "bench_core.h"
#include "sha256.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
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

std::string json_escape(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 8u);
    for (char c : s) {
        switch (c) {
            case '\"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:   out.push_back(c); break;
        }
    }
    return out;
}

uint32_t hw_threads_in_first_n_cores(const CpuInfo& cpu, uint32_t core_count) {
    const uint32_t clamped = std::clamp(core_count, 1u, std::max(1u, cpu.physical_cores));
    uint32_t sum = 0;
    for (uint32_t c = 0; c < clamped && c < cpu.cores.size(); ++c) {
        sum += static_cast<uint32_t>(cpu.cores[c].slots.size());
    }
    return std::max(1u, sum);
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
    info.l3_slices = l3_slices;
    info.l3_slice_bytes = max_l3_slice;
    info.l3_total_bytes = sum_l3;
}

std::string classify_cache_advisory(const CpuInfo& cpu,
                                    uint32_t cores_used,
                                    uint64_t tree_bytes,
                                    uint64_t hot_bytes) {
    bool active_l3_less = false;
    const uint32_t check_n = std::min(cores_used, static_cast<uint32_t>(cpu.cores.size()));
    for (uint32_t c = 0; c < check_n; ++c) {
        if (!cpu.cores[c].has_l3) {
            active_l3_less = true;
            break;
        }
    }
    if (cpu.l3_slice_bytes == 0u) {
        return "DRAM-STREAMING (No L3 Reported)";
    }
    if (active_l3_less) {
        if (hot_bytes <= cpu.l3_slice_bytes) return "L3-RESIDENT on P/E + DRAM-STREAM on LP-E";
        return "TREE-L3 on P/E + DRAM-STREAM on LP-E";
    }
    if (hot_bytes <= cpu.l3_slice_bytes) return "L3-RESIDENT (Compute-Bound)";
    if (tree_bytes <= cpu.l3_slice_bytes) return "TREE-L3 / TRI-STREAM (Hybrid IMC + L3)";
    return "EXTREME DRAM/IMC SPILL (Exceeds L3 Slice)";
}

void append_reason(std::string& dst, const char* msg) {
    if (!dst.empty()) dst += "; ";
    dst += msg;
}

} // namespace

bool disable_process_eco_qos() {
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

CpuInfo query_cpu_info() {
    CpuInfo info{};
    info.eco_qos_disabled = disable_process_eco_qos();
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
                                    if (mit->second.efficiency_class > core.efficiency_class) core.efficiency_class = mit->second.efficiency_class;
                                    if (mit->second.scheduling_class > core.scheduling_class) core.scheduling_class = mit->second.scheduling_class;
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

const char* official_preset_name(OfficialPreset p) {
    switch (p) {
        case OfficialPreset::Xtreme4K:      return "Official Extreme 4K (4K 256spp D4 8b - 17B Max Rays)";
        case OfficialPreset::Xtreme1080p:   return "Official Extreme 1080p (1080p 128spp D4 8b - Fast/SC)";
        case OfficialPreset::ClassicVerify: return "Official Classic Check (1080p 16spp D1 6b - Golden SHA)";
        case OfficialPreset::Custom:
        default:                            return "Custom / Diagnostic (UNOFFICIAL)";
    }
}

const char* official_preset_code(OfficialPreset p) {
    switch (p) {
        case OfficialPreset::Xtreme4K:      return "XTREME-4K";
        case OfficialPreset::Xtreme1080p:   return "XTREME-1080P";
        case OfficialPreset::ClassicVerify: return "CLASSIC-CHECK";
        case OfficialPreset::Custom:
        default:                            return "CUSTOM-DIAG";
    }
}

const char* official_status_label(OfficialStatus st) {
    switch (st) {
        case OfficialStatus::VerifiedOfficial: return "OFFICIAL [VERIFIED]";
        case OfficialStatus::CustomDiagnostic: return "CUSTOM / DIAGNOSTIC (UNOFFICIAL)";
        case OfficialStatus::InvalidCorrupted:
        default:                               return "INVALID RUN (REJECTED)";
    }
}

const char* res_preset_name(ResPreset preset) {
    switch (preset) {
        case ResPreset::Res1080p: return "1080p (1920x1080)";
        case ResPreset::Res2K:    return "2K (2560x1440)";
        case ResPreset::Res4K:    return "4K (3840x2160)";
        case ResPreset::Res8K:    return "8K (7680x4320)";
        case ResPreset::Res16K:   return "16K (15360x8640)";
        case ResPreset::Res32K:   return "32K (30720x17280)";
        case ResPreset::Custom:   return "Custom";
        default:                  return "Unknown";
    }
}

const char* thread_mode_name(ThreadMode mode) {
    switch (mode) {
        case ThreadMode::AllCore:      return "All-Core";
        case ThreadMode::SingleCore:   return "Single-Core (SMT)";
        case ThreadMode::SingleThread: return "Single-Thread (1T)";
        case ThreadMode::Custom:       return "Custom";
        default:                       return "Unknown";
    }
}

void res_preset_dimensions(ResPreset preset, uint32_t& out_w, uint32_t& out_h) {
    switch (preset) {
        case ResPreset::Res1080p: out_w = 1920u;  out_h = 1080u;  break;
        case ResPreset::Res2K:    out_w = 2560u;  out_h = 1440u;  break;
        case ResPreset::Res4K:    out_w = 3840u;  out_h = 2160u;  break;
        case ResPreset::Res8K:    out_w = 7680u;  out_h = 4320u;  break;
        case ResPreset::Res16K:   out_w = 15360u; out_h = 8640u;  break;
        case ResPreset::Res32K:   out_w = 30720u; out_h = 17280u; break;
        case ResPreset::Custom:
        default:
            out_w = std::clamp(out_w, kMinRenderWidth, kMaxRenderWidth);
            out_h = std::clamp(out_h, kMinRenderHeight, kMaxRenderHeight);
            break;
    }
}

uint64_t estimate_framebuffer_bytes(uint32_t width, uint32_t height) {
    return static_cast<uint64_t>(width) * static_cast<uint64_t>(height) * 3ull;
}

void apply_official_preset(BenchRequest& req, const CpuInfo& cpu) {
    if (req.official_preset == OfficialPreset::Xtreme4K) {
        req.res_preset = ResPreset::Res4K;
        req.cfg.width = 3840u;
        req.cfg.height = 2160u;
        req.cfg.spp = 256u;
        req.cfg.max_bounces = 8u;
        req.cfg.scene_detail = 4u;
        req.auto_isa = true;
        req.isa = cpu.best_isa;
        req.bucket_size = 0u;
        req.duration_sec = 0u;
        if (req.thread_mode == ThreadMode::Custom) req.thread_mode = ThreadMode::AllCore;
    } else if (req.official_preset == OfficialPreset::Xtreme1080p) {
        req.res_preset = ResPreset::Res1080p;
        req.cfg.width = 1920u;
        req.cfg.height = 1080u;
        req.cfg.spp = 128u;
        req.cfg.max_bounces = 8u;
        req.cfg.scene_detail = 4u;
        req.auto_isa = true;
        req.isa = cpu.best_isa;
        req.bucket_size = 0u;
        req.duration_sec = 0u;
        if (req.thread_mode == ThreadMode::Custom) req.thread_mode = ThreadMode::AllCore;
    } else if (req.official_preset == OfficialPreset::ClassicVerify) {
        req.res_preset = ResPreset::Res1080p;
        req.cfg.width = 1920u;
        req.cfg.height = 1080u;
        req.cfg.spp = 16u;
        req.cfg.max_bounces = 6u;
        req.cfg.scene_detail = 1u;
        req.auto_isa = true;
        req.isa = cpu.best_isa;
        req.bucket_size = 0u;
        req.duration_sec = 0u;
        if (req.thread_mode == ThreadMode::Custom) req.thread_mode = ThreadMode::AllCore;
    }
}

BenchRequest make_default_request(const CpuInfo& cpu) {
    BenchRequest req{};
    req.official_preset = OfficialPreset::Xtreme4K;
    req.thread_mode = ThreadMode::AllCore;
    apply_official_preset(req, cpu);
    req.requested_cores = cpu.physical_cores;
    req.requested_threads = cpu.logical_threads;
    return req;
}

void sanitize_request(BenchRequest& req, const CpuInfo& cpu) {
    if (req.official_preset != OfficialPreset::Custom) {
        apply_official_preset(req, cpu);
    } else {
        if (req.res_preset != ResPreset::Custom) {
            res_preset_dimensions(req.res_preset, req.cfg.width, req.cfg.height);
        } else {
            req.cfg.width = std::clamp(req.cfg.width, kMinRenderWidth, kMaxRenderWidth);
            req.cfg.height = std::clamp(req.cfg.height, kMinRenderHeight, kMaxRenderHeight);
        }
        req.cfg.spp = std::clamp(req.cfg.spp, 1u, 1024u);
        req.cfg.max_bounces = std::clamp(req.cfg.max_bounces, 1u, 16u);
        req.cfg.scene_detail = std::clamp(req.cfg.scene_detail, 1u, 4u);
        req.duration_sec = std::min(req.duration_sec, 3600u);
        if (req.bucket_size != 0u && req.bucket_size != 16u && req.bucket_size != 32u && req.bucket_size != 64u) {
            req.bucket_size = 0u;
        }
    }
    const uint32_t max_cores = std::max(1u, cpu.physical_cores);
    switch (req.thread_mode) {
        case ThreadMode::AllCore:
            req.requested_cores = max_cores;
            req.requested_threads = std::clamp(cpu.logical_threads, 1u, kMaxBenchThreads);
            break;
        case ThreadMode::SingleCore:
            req.requested_cores = 1u;
            req.requested_threads = std::max(1u, cpu.single_core_threads);
            break;
        case ThreadMode::SingleThread:
            req.requested_cores = 1u;
            req.requested_threads = 1u;
            break;
        case ThreadMode::Custom:
        default: {
            uint32_t c = (req.requested_cores == 0u) ? max_cores : req.requested_cores;
            req.requested_cores = std::clamp(c, 1u, max_cores);
            uint32_t t = (req.requested_threads == 0u)
                ? hw_threads_in_first_n_cores(cpu, req.requested_cores)
                : req.requested_threads;
            req.requested_threads = std::clamp(t, 1u, kMaxBenchThreads);
            break;
        }
    }
}

IsaPath resolve_isa(const BenchRequest& req, const CpuInfo& cpu) {
    if (req.auto_isa) return cpu.best_isa;
    switch (req.isa) {
        case IsaPath::AVX512: return cpu.has_avx512 ? IsaPath::AVX512 : cpu.best_isa;
        case IsaPath::AVX2:   return cpu.has_avx2   ? IsaPath::AVX2   : cpu.best_isa;
        case IsaPath::SSE42:  return cpu.has_sse42  ? IsaPath::SSE42  : IsaPath::Scalar;
        case IsaPath::Scalar:
        default:              return IsaPath::Scalar;
    }
}

uint32_t resolve_bucket_size(const BenchRequest& req, const CpuInfo& cpu, uint32_t threads_used) {
    if (req.bucket_size == 16u || req.bucket_size == 32u || req.bucket_size == 64u) {
        return req.bucket_size;
    }
    if (cpu.is_hybrid && threads_used > 1u) {
        return 16u;
    }
    const uint64_t tiles_x_32 = (static_cast<uint64_t>(req.cfg.width) + 31ull) / 32ull;
    const uint64_t tiles_y_32 = (static_cast<uint64_t>(req.cfg.height) + 31ull) / 32ull;
    const uint64_t total_32 = tiles_x_32 * tiles_y_32;
    if (threads_used > 1u && total_32 < static_cast<uint64_t>(threads_used) * 4ull) {
        return 16u;
    }
    return 32u;
}

uint32_t compute_score_pts(double primary_mrays_s, uint32_t scene_detail, uint32_t max_bounces) {
    const double detail_scale =
        1.0 + 0.18 * static_cast<double>(scene_detail > 1u ? (scene_detail - 1u) : 0u);
    const double bounce_scale = static_cast<double>(std::max(1u, max_bounces)) / 6.0;
    return static_cast<uint32_t>(std::llround(primary_mrays_s * 1000.0 * detail_scale * bounce_scale));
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

BenchResult finalize_bench_result(
    const CpuInfo& cpu,
    const BenchRequest& req,
    IsaPath used_isa,
    uint32_t cores_used,
    uint32_t bucket_size,
    const Scene& scene,
    double scene_gen_ms,
    double bvh_ms,
    const BucketRenderStats& stats,
    const std::vector<uint8_t>& rgb24,
    bool cancelled,
    bool sentinel_ok,
    const std::string& sentinel_sha,
    double sentinel_ms,
    const SpotVerifyStats& spot_stats,
    bool debugger_seen_post,
    uint32_t passes_completed,
    double total_elapsed_ms,
    uint32_t first_pass_pts,
    uint32_t last_pass_pts,
    uint32_t sha_mismatches) {
    BenchResult res{};
    res.official_preset = req.official_preset;
    res.preset_name = official_preset_name(req.official_preset);
    res.preset_code = official_preset_code(req.official_preset);
    res.res_preset_name = res_preset_name(req.res_preset);
    res.thread_mode_name = thread_mode_name(req.thread_mode);
    res.isa_name = isa_path_name(used_isa);
    res.kernel_tag = isa_kernel_tag(used_isa);
    res.width = req.cfg.width;
    res.height = req.cfg.height;
    res.spp = req.cfg.spp;
    res.max_bounces = req.cfg.max_bounces;
    res.scene_detail = req.cfg.scene_detail;
    res.bucket_size = bucket_size;
    res.duration_sec = req.duration_sec;
    res.passes_completed = std::max(1u, passes_completed);
    res.sha_mismatches = sha_mismatches;
    res.cores_used = cores_used;
    res.threads_used = stats.threads_used;
    res.pinned_ok = stats.pinned_ok;
    res.numa_nodes_used = stats.numa_nodes_used;
    res.total_buckets = stats.total_buckets;
    res.buckets_done = stats.buckets_done;
    res.triangles = scene.triangles.size();
    res.bvh_nodes = scene.bvh_nodes.size();
    res.framebuffer_mb = static_cast<double>(estimate_framebuffer_bytes(res.width, res.height)) / (1024.0 * 1024.0);
    res.accel_tree_mb = static_cast<double>(stats.accel_tree_bytes) / (1024.0 * 1024.0);
    res.accel_hot_mb = static_cast<double>(stats.accel_hot_bytes) / (1024.0 * 1024.0);
    res.accel_cold_mb = static_cast<double>(stats.accel_cold_bytes) / (1024.0 * 1024.0);
    res.cache_advisory = classify_cache_advisory(cpu, cores_used, stats.accel_tree_bytes, stats.accel_hot_bytes);
    res.scene_gen_ms = scene_gen_ms;
    res.bvh_ms = bvh_ms;
    res.render_ms = stats.render_ms;
    res.total_elapsed_ms = (total_elapsed_ms > 0.0) ? total_elapsed_ms : stats.render_ms;
    res.geometry_hash = scene.geometry_hash;
    res.exe_sha256 = cpu.guard.exe_sha256;
    res.cancelled = cancelled;

    VerificationReport& vr = res.verify;
    vr.sentinel_ok = sentinel_ok;
    vr.sentinel_sha256 = sentinel_sha;
    vr.sentinel_ms = sentinel_ms;
    vr.spot = spot_stats;
    vr.qpc_ms = stats.render_ms;
    vr.tick64_ms = stats.tick64_ms;
    vr.tsc_delta = stats.tsc_delta;
    vr.timer_skew_pct = stats.timer_skew_pct;
    vr.timer_skew_ok = !stats.timer_skew_flagged;
    vr.tiles_complete_ok = stats.all_tiles_completed;
    vr.vm_eligible = !cpu.guard.guest_vm_detected;
    vr.debugger_clean = (!cpu.guard.debugger_detected) && (!debugger_seen_post);

    const uint32_t d_idx = std::clamp(req.cfg.scene_detail, 1u, 4u) - 1u;
    vr.geom_hash_ok = (scene.geometry_hash == kExpectedGeomHash[d_idx]);

    if (cancelled || stats.render_ms <= 0.0) {
        res.frame_sha256 = "CANCELLED";
        res.result_sha256 = "CANCELLED";
        res.official_status = OfficialStatus::InvalidCorrupted;
        res.status_badge = "CANCELLED";
        res.valid_score = false;
        return res;
    }

    res.frame_sha256 = sha256_hex(rgb24);
    const char* exp_full = expected_full_frame_sha256(
        req.cfg.width, req.cfg.height, req.cfg.spp, req.cfg.max_bounces, req.cfg.scene_detail);
    if (exp_full != nullptr) {
        vr.canonical_frame_checked = true;
        vr.canonical_frame_ok = (res.frame_sha256 == exp_full);
    }

    const bool is_official_cfg =
        (req.official_preset != OfficialPreset::Custom) &&
        (req.thread_mode == ThreadMode::AllCore ||
         req.thread_mode == ThreadMode::SingleCore ||
         req.thread_mode == ThreadMode::SingleThread) &&
        (req.duration_sec == 0u);

    // Zero-Mercy Integrity Gate
    if (!vr.geom_hash_ok)      append_reason(vr.invalid_reason, "GEOMETRY TAMPERED");
    if (!vr.tiles_complete_ok) append_reason(vr.invalid_reason, "DROPPED/INCOMPLETE TILES");
    if (!vr.sentinel_ok)       append_reason(vr.invalid_reason, "GOLDEN SENTINEL SHA MISMATCH");
    if (!vr.spot.passed)       append_reason(vr.invalid_reason, "SCALAR SPOT-VERIFY CORRUPTION");
    if (vr.canonical_frame_checked && !vr.canonical_frame_ok) {
        append_reason(vr.invalid_reason, "CANONICAL FRAME SHA MISMATCH");
    }
    if (sha_mismatches > 0u)   append_reason(vr.invalid_reason, "MULTI-PASS SHA DRIFT");
    if (!vr.timer_skew_ok)     append_reason(vr.invalid_reason, "QPC/TICK64 TIMER SKEW");
    if (!vr.debugger_clean)    append_reason(vr.invalid_reason, "DEBUGGER ATTACHED");
    if (is_official_cfg && !vr.vm_eligible) {
        append_reason(vr.invalid_reason, "GUEST VM DETECTED");
    }

    const double render_sec = stats.render_ms / 1000.0;
    res.primary_mrays_s = (static_cast<double>(stats.primary_rays) / render_sec) / 1.0e6;
    const uint32_t raw_pts = compute_score_pts(res.primary_mrays_s, req.cfg.scene_detail, req.cfg.max_bounces);

    if (!vr.invalid_reason.empty()) {
        res.valid_score = false;
        res.score_pts = 0u;
        res.official_status = OfficialStatus::InvalidCorrupted;
        res.status_badge = std::string("INVALID RUN - ") + vr.invalid_reason;
    } else {
        res.valid_score = true;
        res.score_pts = raw_pts;
        res.first_pass_pts = (first_pass_pts > 0u) ? first_pass_pts : res.score_pts;
        res.last_pass_pts = (last_pass_pts > 0u) ? last_pass_pts : res.score_pts;
        if (res.first_pass_pts > 0u && res.passes_completed > 1u) {
            res.thermal_droop_pct =
                (static_cast<double>(res.first_pass_pts) - static_cast<double>(res.last_pass_pts)) * 100.0 /
                static_cast<double>(res.first_pass_pts);
        }
        res.official_status = is_official_cfg
            ? OfficialStatus::VerifiedOfficial
            : OfficialStatus::CustomDiagnostic;
        res.status_badge = official_status_label(res.official_status);
    }

    char canonical[1280]{};
    std::snprintf(
        canonical, sizeof(canonical),
        "ZeoAcinuzPathTracerX|%s|%s|%s|%s|%s|%s|%ux%u|%u|%u|%u|%uC|%uT|%.3f|%u|%016llx|%s|%s|%s",
        kBenchVersion,
        res.preset_code.c_str(),
        official_status_label(res.official_status),
        cpu.brand.c_str(),
        res.thread_mode_name.c_str(),
        res.isa_name.c_str(),
        res.width, res.height, res.spp, res.max_bounces, res.scene_detail,
        res.cores_used, res.threads_used,
        res.render_ms, res.score_pts,
        static_cast<unsigned long long>(res.geometry_hash),
        res.frame_sha256.c_str(),
        vr.sentinel_sha256.c_str(),
        res.exe_sha256.c_str());
    res.result_sha256 = sha256_hex(reinterpret_cast<const uint8_t*>(canonical), std::strlen(canonical));
    return res;
}

bool write_result_json(const std::string& path, const CpuInfo& cpu, const BenchResult& res) {
    std::ofstream ofs(path, std::ios::binary | std::ios::trunc);
    if (!ofs) return false;
    char geom_hex[32]{};
    std::snprintf(geom_hex, sizeof(geom_hex), "0x%016llx", static_cast<unsigned long long>(res.geometry_hash));
    char num_buf[256]{};
    ofs << "{\n";
    ofs << "  \"benchmark\": \"" << kBenchName << "\",\n";
    ofs << "  \"version\": \"" << kBenchVersion << "\",\n";
    ofs << "  \"verification\": {\n";
    ofs << "    \"official_status\": \"" << json_escape(official_status_label(res.official_status)) << "\",\n";
    ofs << "    \"valid_score\": " << (res.valid_score ? "true" : "false") << ",\n";
    ofs << "    \"preset_code\": \"" << json_escape(res.preset_code) << "\",\n";
    ofs << "    \"invalid_reason\": \"" << json_escape(res.verify.invalid_reason) << "\",\n";
    ofs << "    \"geom_hash_ok\": " << (res.verify.geom_hash_ok ? "true" : "false") << ",\n";
    ofs << "    \"tiles_complete_ok\": " << (res.verify.tiles_complete_ok ? "true" : "false") << ",\n";
    ofs << "    \"sentinel_ok\": " << (res.verify.sentinel_ok ? "true" : "false") << ",\n";
    ofs << "    \"sentinel_sha256\": \"" << res.verify.sentinel_sha256 << "\",\n";
    ofs << "    \"spot_verify_ok\": " << (res.verify.spot.passed ? "true" : "false") << ",\n";
    ofs << "    \"spot_verify_checked\": " << res.verify.spot.pixels_checked << ",\n";
    ofs << "    \"spot_verify_mismatched\": " << res.verify.spot.pixels_mismatched << ",\n";
    ofs << "    \"canonical_frame_checked\": " << (res.verify.canonical_frame_checked ? "true" : "false") << ",\n";
    ofs << "    \"canonical_frame_ok\": " << (res.verify.canonical_frame_ok ? "true" : "false") << ",\n";
    ofs << "    \"timer_source\": \"" << json_escape(cpu.guard.timer_source) << "\",\n";
    ofs << "    \"qpc_freq_hz\": " << cpu.guard.qpc_freq_hz << ",\n";
    std::snprintf(num_buf, sizeof(num_buf), "%.3f", res.verify.tick64_ms);
    ofs << "    \"tick64_ms\": " << num_buf << ",\n";
    ofs << "    \"tsc_delta\": " << res.verify.tsc_delta << ",\n";
    std::snprintf(num_buf, sizeof(num_buf), "%.4f", res.verify.timer_skew_pct);
    ofs << "    \"timer_skew_pct\": " << num_buf << ",\n";
    ofs << "    \"timer_skew_ok\": " << (res.verify.timer_skew_ok ? "true" : "false") << ",\n";
    ofs << "    \"environment\": \"" << json_escape(cpu.guard.env_summary) << "\",\n";
    ofs << "    \"vm_eligible\": " << (res.verify.vm_eligible ? "true" : "false") << ",\n";
    ofs << "    \"debugger_clean\": " << (res.verify.debugger_clean ? "true" : "false") << ",\n";
    ofs << "    \"exe_sha256\": \"" << res.exe_sha256 << "\"\n";
    ofs << "  },\n";
    ofs << "  \"system\": {\n";
    ofs << "    \"cpu\": \"" << json_escape(cpu.brand) << "\",\n";
    ofs << "    \"topology\": \"" << json_escape(cpu.topology_summary) << "\",\n";
    ofs << "    \"physical_cores\": " << cpu.physical_cores << ",\n";
    ofs << "    \"logical_threads\": " << cpu.logical_threads << ",\n";
    ofs << "    \"ram_mb\": " << cpu.ram_mb << ",\n";
    ofs << "    \"eco_qos_disabled\": " << (cpu.eco_qos_disabled ? "true" : "false") << ",\n";
    ofs << "    \"high_priority_ok\": " << (cpu.guard.high_priority_ok ? "true" : "false") << ",\n";
    ofs << "    \"isa_caps\": { \"sse42\": " << (cpu.has_sse42 ? "true" : "false")
        << ", \"avx2\": " << (cpu.has_avx2 ? "true" : "false")
        << ", \"avx512\": " << (cpu.has_avx512 ? "true" : "false") << " }\n";
    ofs << "  },\n";
    ofs << "  \"run\": {\n";
    ofs << "    \"preset_name\": \"" << json_escape(res.preset_name) << "\",\n";
    ofs << "    \"thread_mode\": \"" << json_escape(res.thread_mode_name) << "\",\n";
    ofs << "    \"isa\": \"" << json_escape(res.isa_name) << "\",\n";
    ofs << "    \"kernel_tag\": \"" << json_escape(res.kernel_tag) << "\",\n";
    ofs << "    \"width\": " << res.width << ",\n";
    ofs << "    \"height\": " << res.height << ",\n";
    ofs << "    \"spp\": " << res.spp << ",\n";
    ofs << "    \"max_bounces\": " << res.max_bounces << ",\n";
    ofs << "    \"scene_detail\": " << res.scene_detail << ",\n";
    ofs << "    \"bucket_size\": " << res.bucket_size << ",\n";
    ofs << "    \"cores_used\": " << res.cores_used << ",\n";
    ofs << "    \"threads_used\": " << res.threads_used << ",\n";
    ofs << "    \"pinned_ok\": " << res.pinned_ok << ",\n";
    ofs << "    \"triangles\": " << res.triangles << ",\n";
    ofs << "    \"bvh_nodes\": " << res.bvh_nodes << ",\n";
    std::snprintf(num_buf, sizeof(num_buf), "%.2f", res.accel_tree_mb);
    ofs << "    \"accel_tree_mb\": " << num_buf << ",\n";
    std::snprintf(num_buf, sizeof(num_buf), "%.2f", res.accel_hot_mb);
    ofs << "    \"accel_hot_mb\": " << num_buf << ",\n";
    std::snprintf(num_buf, sizeof(num_buf), "%.2f", res.accel_cold_mb);
    ofs << "    \"accel_cold_mb\": " << num_buf << ",\n";
    ofs << "    \"cache_advisory\": \"" << json_escape(res.cache_advisory) << "\"\n";
    ofs << "  },\n";
    ofs << "  \"result\": {\n";
    ofs << "    \"score_pts\": " << res.score_pts << ",\n";
    std::snprintf(num_buf, sizeof(num_buf), "%.3f", res.render_ms);
    ofs << "    \"render_ms\": " << num_buf << ",\n";
    std::snprintf(num_buf, sizeof(num_buf), "%.3f", res.primary_mrays_s);
    ofs << "    \"primary_mrays_per_sec\": " << num_buf << ",\n";
    ofs << "    \"geometry_hash\": \"" << geom_hex << "\",\n";
    ofs << "    \"frame_sha256\": \"" << res.frame_sha256 << "\",\n";
    ofs << "    \"result_sha256\": \"" << res.result_sha256 << "\"\n";
    ofs << "  }\n";
    ofs << "}\n";
    return ofs.good();
}

} // namespace zapt
