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
#include <intrin.h>
#include "core/cpu_topology.h"
#include "contracts/accel_types.h"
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
#if defined(_M_X64) || defined(__x86_64__)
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
#else
    char brand[128]{};
    DWORD cb = sizeof(brand) - 1u;
    if (RegGetValueA(HKEY_LOCAL_MACHINE,
                     "HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0",
                     "ProcessorNameString",
                     RRF_RT_REG_SZ, nullptr, brand, &cb) == ERROR_SUCCESS && brand[0] != '\0') {
        std::string cleaned = trim_spaces(std::string(brand));
        if (!cleaned.empty()) return cleaned;
    }
    return "Windows ARM64 Processor";
#endif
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

CpuInfo query_cpu_info() {
    CpuInfo info{};
    info.power_throttling_disabled = disable_process_power_throttling();
    info.guard = query_verify_guard_env();
    info.brand = read_cpu_brand();

#if defined(_M_X64) || defined(__x86_64__)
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
#elif defined(_M_ARM64)
#if defined(ZAPT_ENABLE_NEON)
    info.has_neon = true;
    info.best_isa = IsaPath::NEON;
#else
    info.best_isa = IsaPath::Scalar;
#endif
#endif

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
            if (info.l3_slices > 0u) {
                std::snprintf(topo_buf, sizeof(topo_buf),
                    "Hybrid %uC/%uT (%u tiers, %u L3-less) | %ux%.0f MB L3 | %u KB L1D",
                    info.physical_cores, info.logical_threads, info.core_tiers, info.l3_less_cores,
                    info.l3_slices, l3_slice_mb, info.l1d_kb);
            } else {
                std::snprintf(topo_buf, sizeof(topo_buf),
                    "Hybrid %uC/%uT (%u tiers, %u L3-less) | %.0f MB L3 | %u KB L1D",
                    info.physical_cores, info.logical_threads, info.core_tiers, info.l3_less_cores,
                    l3_slice_mb, info.l1d_kb);
            }
        } else if (info.l3_slices > 0u) {
            std::snprintf(topo_buf, sizeof(topo_buf),
                "Hybrid %uC/%uT (%u tiers) | %ux%.0f MB L3 | %u KB L1D",
                info.physical_cores, info.logical_threads, info.core_tiers,
                info.l3_slices, l3_slice_mb, info.l1d_kb);
        } else {
            std::snprintf(topo_buf, sizeof(topo_buf),
                "Hybrid %uC/%uT (%u tiers) | %.0f MB L3 | %u KB L1D",
                info.physical_cores, info.logical_threads, info.core_tiers,
                l3_slice_mb, info.l1d_kb);
        }
    } else {
        if (info.l3_slices > 0u) {
            std::snprintf(topo_buf, sizeof(topo_buf),
                "Symmetric %uC/%uT | %ux%.0f MB L3 | %u KB L1D",
                info.physical_cores, info.logical_threads,
                info.l3_slices, l3_slice_mb, info.l1d_kb);
        } else {
            std::snprintf(topo_buf, sizeof(topo_buf),
                "Symmetric %uC/%uT | %.0f MB L3 | %u KB L1D",
                info.physical_cores, info.logical_threads,
                l3_slice_mb, info.l1d_kb);
        }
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

#else
#include "core/cpu_topology.h"
#include "contracts/accel_types.h"
#include "guard/verify_guard.h"
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <map>
#include <set>
#include <string>
#include <thread>
#include <unistd.h>
#include <utility>
#include <vector>

#if defined(__linux__) || defined(__ANDROID__)
#include <dirent.h>
#include <sys/auxv.h>
#endif
#if defined(__x86_64__)
#include <cpuid.h>
#endif
#if defined(__ANDROID__)
#include <sys/system_properties.h>
#endif
#if defined(__APPLE__)
#include <mach/mach.h>
#include <mach/mach_host.h>
#include <sys/sysctl.h>
#endif

namespace zapt {
namespace {

std::string trim_ws(const std::string& s) {
    size_t a = 0;
    while (a < s.size() && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n' || s[a] == '\0')) ++a;
    size_t b = s.size();
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r' || s[b - 1] == '\n' || s[b - 1] == '\0')) --b;
    return s.substr(a, b - a);
}

#if defined(__linux__) || defined(__ANDROID__)
std::string read_first_line(const std::string& path) {
    std::ifstream ifs(path);
    std::string line;
    if (std::getline(ifs, line)) return trim_ws(line);
    return "";
}

#if defined(__aarch64__) && defined(__linux__) && !defined(__ANDROID__)
std::string read_dt_string(const char* path) {
    std::ifstream ifs(path, std::ios::binary);
    if (!ifs) return "";
    std::string raw((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
    for (char& ch : raw) {
        if (ch == '\0') ch = ' ';
    }
    return trim_ws(raw);
}
#endif

uint64_t parse_cache_size_bytes(const std::string& s) {
    if (s.empty()) return 0ull;
    char* endp = nullptr;
    const unsigned long long val = std::strtoull(s.c_str(), &endp, 10);
    if (endp == s.c_str()) return 0ull;
    if (*endp == 'K' || *endp == 'k') return static_cast<uint64_t>(val) * 1024ull;
    if (*endp == 'M' || *endp == 'm') return static_cast<uint64_t>(val) * 1024ull * 1024ull;
    if (*endp == 'G' || *endp == 'g') return static_cast<uint64_t>(val) * 1024ull * 1024ull * 1024ull;
    return static_cast<uint64_t>(val);
}

std::vector<uint32_t> parse_cpu_list(const std::string& s) {
    std::vector<uint32_t> out;
    const char* p = s.c_str();
    while (*p != '\0') {
        while (*p == ' ' || *p == '\t' || *p == ',' || *p == '\r' || *p == '\n') ++p;
        if (*p == '\0') break;
        if (!std::isdigit(static_cast<unsigned char>(*p))) {
            while (*p != '\0' && *p != ',') ++p;
            continue;
        }
        char* end1 = nullptr;
        unsigned long a = std::strtoul(p, &end1, 10);
        p = end1;
        unsigned long b = a;
        if (*p == '-') {
            ++p;
            char* end2 = nullptr;
            b = std::strtoul(p, &end2, 10);
            if (end2 == p) b = a;
            p = end2;
        }
        if (b < a) std::swap(a, b);
        const unsigned long capped_b = std::min<unsigned long>(b, a + 65536ul);
        for (unsigned long id = a; id <= capped_b; ++id) {
            out.push_back(static_cast<uint32_t>(id));
        }
    }
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}

uint8_t read_cpu_numa_node(uint32_t cpu_id) {
    char dir_path[128]{};
    std::snprintf(dir_path, sizeof(dir_path), "/sys/devices/system/cpu/cpu%u", cpu_id);
    DIR* dir = opendir(dir_path);
    if (dir == nullptr) return 0u;
    uint8_t found_node = 0u;
    struct dirent* ent = nullptr;
    while ((ent = readdir(dir)) != nullptr) {
        if (std::strncmp(ent->d_name, "node", 4u) == 0 &&
            std::isdigit(static_cast<unsigned char>(ent->d_name[4]))) {
            char* endp = nullptr;
            const unsigned long n = std::strtoul(ent->d_name + 4, &endp, 10);
            if (endp != ent->d_name + 4 && *endp == '\0' && n < 256ul) {
                found_node = static_cast<uint8_t>(n);
                break;
            }
        }
    }
    closedir(dir);
    return found_node;
}
#endif

#if defined(__x86_64__)
inline uint64_t read_xcr0_x86() {
    uint32_t lo = 0u, hi = 0u;
    asm volatile("xgetbv" : "=a"(lo), "=d"(hi) : "c"(0u));
    return (static_cast<uint64_t>(hi) << 32u) | static_cast<uint64_t>(lo);
}

std::string read_x86_cpuid_brand() {
    unsigned int eax = 0u, ebx = 0u, ecx = 0u, edx = 0u;
    if (__get_cpuid(0x80000000u, &eax, &ebx, &ecx, &edx) == 0 || eax < 0x80000004u) {
        return "";
    }
    char brand[49]{};
    for (unsigned int i = 0u; i < 3u; ++i) {
        unsigned int r[4]{};
        __cpuid(0x80000002u + i, r[0], r[1], r[2], r[3]);
        std::memcpy(brand + i * 16u, r, 16u);
    }
    brand[48] = '\0';
    return trim_ws(std::string(brand));
}
#endif

#if defined(__ANDROID__)
std::string read_android_prop(const char* key) {
    const prop_info* pi = __system_property_find(key);
    if (pi == nullptr) return "";
    std::string out;
    __system_property_read_callback(
        pi,
        [](void* cookie, const char*, const char* value, uint32_t) {
            if (value != nullptr) {
                *static_cast<std::string*>(cookie) = value;
            }
        },
        &out);
    return trim_ws(out);
}
#endif

#if defined(__APPLE__)
bool sysctl_u64(const char* name, uint64_t& out) {
    uint8_t raw[8]{};
    size_t sz = sizeof(raw);
    if (sysctlbyname(name, raw, &sz, nullptr, 0) != 0) {
        return false;
    }
    if (sz == 8u) {
        uint64_t v = 0ull;
        std::memcpy(&v, raw, sizeof(v));
        out = v;
        return true;
    }
    if (sz == 4u) {
        uint32_t v = 0u;
        std::memcpy(&v, raw, sizeof(v));
        out = static_cast<uint64_t>(v);
        return true;
    }
    return false;
}
bool sysctl_u32(const char* name, uint32_t& out) {
    uint64_t v = 0ull;
    if (!sysctl_u64(name, v)) {
        return false;
    }
    out = static_cast<uint32_t>(std::min<uint64_t>(v, 0xFFFFFFFFull));
    return true;
}
#endif

std::string read_posix_cpu_brand() {
#if defined(__APPLE__)
    char buf[256]{};
    size_t sz = sizeof(buf);
    if (sysctlbyname("machdep.cpu.brand_string", buf, &sz, nullptr, 0) == 0 && buf[0] != '\0') {
        return trim_ws(buf);
    }
    return "Apple Silicon ARM64";
#else
#if defined(__ANDROID__)
    // Universal Android SoC + device model detection (Android 10..16+, Qualcomm/MediaTek/Exynos/Tensor/etc.)
    const std::string soc_mfg   = read_android_prop("ro.soc.manufacturer");
    const std::string soc_model = read_android_prop("ro.soc.model");
    const std::string board_plt = read_android_prop("ro.board.platform");
    const std::string dev_model = read_android_prop("ro.product.model");
    std::string chip;
    if (!soc_model.empty()) {
        if (!soc_mfg.empty() && soc_model.find(soc_mfg) == std::string::npos) {
            chip = soc_mfg + " " + soc_model;
        } else {
            chip = soc_model;
        }
    } else if (!board_plt.empty()) {
        chip = board_plt;
    }
    if (!chip.empty() && !dev_model.empty()) {
        return chip + " (" + dev_model + ")";
    }
    if (!chip.empty()) return chip;
    if (!dev_model.empty()) return "Android ARM64 (" + dev_model + ")";
#endif
#if defined(__x86_64__)
    const std::string cpuid_brand = read_x86_cpuid_brand();
    if (!cpuid_brand.empty()) return cpuid_brand;
#endif
    std::ifstream ifs("/proc/cpuinfo");
    std::string line, hw, model;
    while (std::getline(ifs, line)) {
        if (model.empty() && line.rfind("model name", 0) == 0) {
            const size_t c = line.find(':');
            if (c != std::string::npos) model = trim_ws(line.substr(c + 1));
        } else if (hw.empty() && line.rfind("Hardware", 0) == 0) {
            const size_t c = line.find(':');
            if (c != std::string::npos) hw = trim_ws(line.substr(c + 1));
        }
    }
    if (!model.empty() && model != "unknown") return model;
    if (!hw.empty()) return hw;
#if defined(__aarch64__) && defined(__linux__) && !defined(__ANDROID__)
    const std::string dt_model = read_dt_string("/proc/device-tree/model");
    if (!dt_model.empty()) return dt_model;
    const std::string soc_mach = read_first_line("/sys/devices/soc0/machine");
    if (!soc_mach.empty()) return soc_mach;
    const std::string soc_fam  = read_first_line("/sys/devices/soc0/family");
    const std::string soc_id   = read_first_line("/sys/devices/soc0/soc_id");
    if (!soc_fam.empty() && !soc_id.empty()) return soc_fam + " " + soc_id;
    if (!soc_id.empty()) return soc_id;
    const std::string dmi_prod = read_first_line("/sys/class/dmi/id/product_name");
    if (!dmi_prod.empty()) return dmi_prod;
#endif
#if defined(__ANDROID__)
    return "Android ARM64 SoC";
#elif defined(__aarch64__)
    return "ARM64 Processor";
#else
    return "Linux x86-64 Processor";
#endif
#endif
}

} // namespace

bool disable_process_power_throttling() {
    return false;
}

CpuInfo query_cpu_info() {
    CpuInfo info{};
    info.power_throttling_disabled = disable_process_power_throttling();
    info.guard = query_verify_guard_env();
    info.brand = read_posix_cpu_brand();

#if defined(__aarch64__)
    // ARMv8-A / ARMv9-A mandatory AdvSIMD (NEON)
    info.has_neon = true;
#if defined(__linux__) || defined(__ANDROID__)
    const unsigned long hwcap = getauxval(AT_HWCAP);
#ifndef HWCAP_ASIMD
    constexpr unsigned long HWCAP_ASIMD = (1ul << 1);
#endif
#ifndef HWCAP_SVE
    constexpr unsigned long HWCAP_SVE = (1ul << 22);
#endif
    info.has_neon = ((hwcap & HWCAP_ASIMD) != 0ul);
    info.has_sve  = ((hwcap & HWCAP_SVE) != 0ul);
#if defined(ZAPT_ENABLE_SVE)
    if (info.has_sve) {
        // Safe to query SVE VL inside isolated +sve TU only after HWCAP_SVE is confirmed
        info.sve_vl_bytes = query_sve_vl_bytes_sve();
    }
#else
    info.has_sve = false;
    info.sve_vl_bytes = 0u;
#endif
#endif
#if !defined(ZAPT_ENABLE_NEON)
    info.has_neon = false;
#endif
    if (info.has_sve)       info.best_isa = IsaPath::SVE;
    else if (info.has_neon) info.best_isa = IsaPath::NEON;
    else                    info.best_isa = IsaPath::Scalar;
#elif defined(__x86_64__)
#if defined(ZAPT_ENABLE_X86_SIMD)
    unsigned int eax0 = 0u, ebx0 = 0u, ecx0 = 0u, edx0 = 0u;
    if (__get_cpuid(0u, &eax0, &ebx0, &ecx0, &edx0) != 0 && eax0 >= 1u) {
        unsigned int eax1 = 0u, ebx1 = 0u, ecx1 = 0u, edx1 = 0u;
        __cpuid(1u, eax1, ebx1, ecx1, edx1);
        info.has_sse42 = (ecx1 & (1u << 20u)) != 0u;
        const bool has_osxsave = (ecx1 & (1u << 27u)) != 0u;
        const bool has_avx     = (ecx1 & (1u << 28u)) != 0u;
        if (has_osxsave && has_avx && eax0 >= 7u) {
            const uint64_t xcr0 = read_xcr0_x86();
            const bool os_avx    = (xcr0 & 0x6ull) == 0x6ull;
            const bool os_avx512 = (xcr0 & 0xE6ull) == 0xE6ull;
            unsigned int eax7 = 0u, ebx7 = 0u, ecx7 = 0u, edx7 = 0u;
            __cpuid_count(7u, 0u, eax7, ebx7, ecx7, edx7);
            info.has_avx2 = os_avx && ((ebx7 & (1u << 5u)) != 0u);
            // Match Windows master exact AVX-512 feature mask: F | DQ | CD | BW | VL
            constexpr uint32_t kAvx512Mask =
                (1u << 16u) | (1u << 17u) | (1u << 28u) | (1u << 30u) | (1u << 31u);
            info.has_avx512 = os_avx512 && ((ebx7 & kAvx512Mask) == kAvx512Mask);
        }
    }
#endif
    if (info.has_avx512)     info.best_isa = IsaPath::AVX512;
    else if (info.has_avx2)  info.best_isa = IsaPath::AVX2;
    else if (info.has_sse42) info.best_isa = IsaPath::SSE42;
    else                     info.best_isa = IsaPath::Scalar;
#endif

    // Discover online CPUs (prefer sysfs online list on Linux; fallback to hardware_concurrency)
    std::vector<uint32_t> online_cpus;
#if defined(__linux__) || defined(__ANDROID__)
    const std::string online_str = read_first_line("/sys/devices/system/cpu/online");
    if (!online_str.empty()) {
        online_cpus = parse_cpu_list(online_str);
    }
#endif
    if (online_cpus.empty()) {
        const uint32_t n_online = std::max(1u, static_cast<uint32_t>(std::thread::hardware_concurrency()));
        online_cpus.reserve(n_online);
        for (uint32_t c = 0u; c < n_online; ++c) online_cpus.push_back(c);
    }
    uint32_t min_l1d_kb = 0xFFFFFFFFu;
    uint32_t min_l2_kb  = 0xFFFFFFFFu;
    uint32_t max_l2_kb  = 0u;
    uint64_t max_l3_slice = 0ull;
    uint64_t sum_l3_bytes = 0ull;
    uint32_t l3_slices = 0u;

    std::map<uint32_t, uint64_t> cpu_freq;
    std::map<uint32_t, uint8_t> cpu_numa;
    std::map<uint32_t, uint64_t> cpu_l3_bytes;
    std::set<uint64_t> distinct_freqs;
    uint32_t max_numa_node = 0u;
    uint32_t max_cpu_id = 0u;

#if defined(__linux__) || defined(__ANDROID__)
    const std::set<uint32_t> online_set(online_cpus.begin(), online_cpus.end());
    std::set<std::pair<uint64_t, std::vector<uint32_t>>> seen_l3_slices;
    bool all_cpufreq_ok = !online_cpus.empty();

    for (uint32_t c : online_cpus) {
        if (c > max_cpu_id) max_cpu_id = c;
        char pbuf[192]{};
        std::snprintf(pbuf, sizeof(pbuf), "/sys/devices/system/cpu/cpu%u/cpufreq/cpuinfo_max_freq", c);
        const std::string fstr = read_first_line(pbuf);
        uint64_t freq_key = 0ull;
        if (!fstr.empty()) {
            freq_key = static_cast<uint64_t>(std::strtoull(fstr.c_str(), nullptr, 10));
        }
        if (freq_key == 0ull) {
            all_cpufreq_ok = false;
        }
        cpu_freq[c] = freq_key;

        const uint8_t numa = read_cpu_numa_node(c);
        cpu_numa[c] = numa;
        if (static_cast<uint32_t>(numa) > max_numa_node) max_numa_node = static_cast<uint32_t>(numa);

        // Probe L1D / L2 / L3 cache sizes & shared L3 slices if exposed by sysfs
        for (uint32_t idx = 0u; idx < 8u; ++idx) {
            std::snprintf(pbuf, sizeof(pbuf), "/sys/devices/system/cpu/cpu%u/cache/index%u/level", c, idx);
            const std::string lvl_s = read_first_line(pbuf);
            if (lvl_s.empty()) break;
            const int lvl = std::atoi(lvl_s.c_str());
            std::snprintf(pbuf, sizeof(pbuf), "/sys/devices/system/cpu/cpu%u/cache/index%u/type", c, idx);
            const std::string typ = read_first_line(pbuf);
            std::snprintf(pbuf, sizeof(pbuf), "/sys/devices/system/cpu/cpu%u/cache/index%u/size", c, idx);
            const uint64_t sz = parse_cache_size_bytes(read_first_line(pbuf));
            if (lvl == 1 && (typ == "Data" || typ == "Unified") && sz > 0ull) {
                const uint32_t kb = static_cast<uint32_t>(sz / 1024ull);
                if (kb > 0u && kb < min_l1d_kb) min_l1d_kb = kb;
            } else if (lvl == 2 && sz > 0ull) {
                const uint32_t kb = static_cast<uint32_t>(sz / 1024ull);
                if (kb > 0u && kb < min_l2_kb) min_l2_kb = kb;
                if (kb > max_l2_kb) max_l2_kb = kb;
            } else if (lvl == 3 && sz > 0ull) {
                if (sz > cpu_l3_bytes[c]) cpu_l3_bytes[c] = sz;
                std::snprintf(pbuf, sizeof(pbuf), "/sys/devices/system/cpu/cpu%u/cache/index%u/shared_cpu_list", c, idx);
                std::vector<uint32_t> shared = parse_cpu_list(read_first_line(pbuf));
                if (shared.empty()) shared.push_back(0u);
                const auto slice_key = std::make_pair(sz, shared);
                if (seen_l3_slices.insert(slice_key).second) {
                    ++l3_slices;
                    sum_l3_bytes += sz;
                    if (sz > max_l3_slice) max_l3_slice = sz;
                }
            }
        }
    }
    // Keep tier keys strictly within one comparable key space (never mix kHz with MIDR_EL1 part IDs)
    if (!all_cpufreq_ok) {
        std::map<uint32_t, uint64_t> cpu_midr;
        uint32_t midr_ok_count = 0u;
        uint32_t freq_ok_count = 0u;
        for (uint32_t c : online_cpus) {
            if (cpu_freq[c] > 0ull) ++freq_ok_count;
            char mbuf[192]{};
            std::snprintf(mbuf, sizeof(mbuf), "/sys/devices/system/cpu/cpu%u/regs/identification/midr_el1", c);
            const std::string mstr = read_first_line(mbuf);
            if (!mstr.empty()) {
                const uint64_t midr = static_cast<uint64_t>(std::strtoull(mstr.c_str(), nullptr, 0));
                const uint32_t part = static_cast<uint32_t>((midr >> 4u) & 0xFFFu);
                if (part > 0u) {
                    // ARM Cortex part numbers ascend monotonically with tier (A510=0xD46 < A710=0xD47 < X2=0xD48)
                    cpu_midr[c] = static_cast<uint64_t>(part);
                    ++midr_ok_count;
                }
            }
        }
        if (midr_ok_count == static_cast<uint32_t>(online_cpus.size()) ||
            (freq_ok_count == 0u && midr_ok_count > 0u)) {
            cpu_freq.clear();
            for (uint32_t c : online_cpus) {
                cpu_freq[c] = cpu_midr[c];
            }
        }
    }
    for (uint32_t c : online_cpus) {
        if (cpu_freq[c] > 0ull) distinct_freqs.insert(cpu_freq[c]);
    }
#else
    for (uint32_t c : online_cpus) {
        if (c > max_cpu_id) max_cpu_id = c;
        cpu_freq[c] = 0ull;
        cpu_numa[c] = 0u;
    }
#endif

    if (min_l1d_kb != 0xFFFFFFFFu) info.l1d_kb = min_l1d_kb;
    info.l2_kb = max_l2_kb;
    info.l2_min_kb = (min_l2_kb != 0xFFFFFFFFu) ? min_l2_kb : max_l2_kb;
    info.l3_slices = l3_slices;
    info.l3_slice_bytes = max_l3_slice;
    info.l3_total_bytes = sum_l3_bytes;
    info.numa_nodes = max_numa_node + 1u;
    info.processor_groups = std::max(1u, (max_cpu_id / 64u) + 1u);

    const bool have_l3_map = !cpu_l3_bytes.empty();

    std::map<uint64_t, uint8_t> freq_to_tier;
    uint8_t tier_id = 0u;
    for (uint64_t f : distinct_freqs) freq_to_tier[f] = tier_id++;

    // Group SMT siblings into PhysicalCore records (matches Windows RelationProcessorCore semantics)
    std::vector<std::vector<uint32_t>> core_groups;
#if defined(__linux__) || defined(__ANDROID__)
    std::set<uint32_t> assigned;
    std::map<std::pair<int, int>, std::vector<uint32_t>> pkg_core_fallback;
    for (uint32_t c : online_cpus) {
        if (assigned.count(c) != 0u) continue;
        char pbuf[192]{};
        std::snprintf(pbuf, sizeof(pbuf), "/sys/devices/system/cpu/cpu%u/topology/core_cpus_list", c);
        std::string sib_str = read_first_line(pbuf);
        if (sib_str.empty()) {
            std::snprintf(pbuf, sizeof(pbuf), "/sys/devices/system/cpu/cpu%u/topology/thread_siblings_list", c);
            sib_str = read_first_line(pbuf);
        }
        std::vector<uint32_t> raw_sibs = parse_cpu_list(sib_str);
        std::vector<uint32_t> valid_sibs;
        for (uint32_t s : raw_sibs) {
            if (online_set.count(s) != 0u && assigned.count(s) == 0u) valid_sibs.push_back(s);
        }
        if (!valid_sibs.empty()) {
            if (std::find(valid_sibs.begin(), valid_sibs.end(), c) == valid_sibs.end()) {
                valid_sibs.push_back(c);
                std::sort(valid_sibs.begin(), valid_sibs.end());
            }
            for (uint32_t s : valid_sibs) assigned.insert(s);
            core_groups.push_back(std::move(valid_sibs));
        } else {
            std::snprintf(pbuf, sizeof(pbuf), "/sys/devices/system/cpu/cpu%u/topology/physical_package_id", c);
            const std::string pkg_s = read_first_line(pbuf);
            std::snprintf(pbuf, sizeof(pbuf), "/sys/devices/system/cpu/cpu%u/topology/core_id", c);
            const std::string cid_s = read_first_line(pbuf);
            if (!pkg_s.empty() && !cid_s.empty()) {
                const int pkg_id = std::atoi(pkg_s.c_str());
                const int core_id = std::atoi(cid_s.c_str());
                if (pkg_id >= 0 && core_id >= 0) {
                    pkg_core_fallback[{pkg_id, core_id}].push_back(c);
                    assigned.insert(c);
                    continue;
                }
            }
            assigned.insert(c);
            core_groups.push_back({c});
        }
    }
    for (auto& kv : pkg_core_fallback) {
        std::sort(kv.second.begin(), kv.second.end());
        core_groups.push_back(std::move(kv.second));
    }
#else
    for (uint32_t c : online_cpus) core_groups.push_back({c});
#endif

    for (const std::vector<uint32_t>& sibs : core_groups) {
        if (sibs.empty()) continue;
        PhysicalCore pc{};
        pc.efficiency_class = 0u;
        pc.scheduling_class = 0u;
        pc.numa_node = cpu_numa[sibs[0]];
        // Preserve mobile/container safety: if sysfs omits L3 entirely across all CPUs, keep has_l3=true
        // so classify_cache_advisory reports "No L3 Reported" rather than falsely flagging L3-less LP-E.
        pc.has_l3 = !have_l3_map;
        pc.l3_bytes = 0ull;
        for (uint32_t c : sibs) {
            const uint64_t fk = cpu_freq[c];
            if (fk > 0ull) {
                const uint8_t t = freq_to_tier[fk];
                if (t > pc.efficiency_class) pc.efficiency_class = t;
            }
            const uint8_t sn = cpu_numa[c];
            pc.numa_node = sn;
            pc.slots.push_back({static_cast<uint16_t>(c / 64u), static_cast<uint8_t>(c % 64u), sn});
            const auto lit = cpu_l3_bytes.find(c);
            if (lit != cpu_l3_bytes.end() && lit->second > 0ull) {
                pc.has_l3 = true;
                if (lit->second > pc.l3_bytes) pc.l3_bytes = lit->second;
            }
        }
        pc.scheduling_class = pc.efficiency_class;
        info.cores.push_back(std::move(pc));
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

    // Rank highest-performance cores first (L3-backed -> Prime/P -> SMT -> E -> LP-E), matching Windows master
    std::sort(info.cores.begin(), info.cores.end(), [](const PhysicalCore& a, const PhysicalCore& b) {
        if (a.has_l3 != b.has_l3) return a.has_l3 && !b.has_l3;
        if (a.efficiency_class != b.efficiency_class) return a.efficiency_class > b.efficiency_class;
        if (a.scheduling_class != b.scheduling_class) return a.scheduling_class > b.scheduling_class;
        if (a.slots.size() != b.slots.size()) return a.slots.size() > b.slots.size();
        if (a.slots[0].group != b.slots[0].group) return a.slots[0].group < b.slots[0].group;
        return a.slots[0].number < b.slots[0].number;
    });
    for (uint32_t i = 0u; i < info.cores.size(); ++i) {
        info.cores[i].core_index = i;
        for (const ThreadSlot& sl : info.cores[i].slots) info.all_slots.push_back(sl);
    }
    info.physical_cores = static_cast<uint32_t>(info.cores.size());
    info.logical_threads = static_cast<uint32_t>(info.all_slots.size());
    info.single_core_threads = static_cast<uint32_t>(info.cores[0].slots.size());

    char topo_buf[192]{};
    const double l3_mb = static_cast<double>(info.l3_slice_bytes) / (1024.0 * 1024.0);
    if (info.is_hybrid) {
        if (info.l3_less_cores > 0u) {
            std::snprintf(topo_buf, sizeof(topo_buf),
                "Hybrid %uC/%uT (%u tiers, %u L3-less) | %ux%.0f MB L3 | %u KB L1D",
                info.physical_cores, info.logical_threads, info.core_tiers, info.l3_less_cores,
                info.l3_slices, l3_mb, info.l1d_kb);
        } else if (info.l3_slices > 0u) {
            std::snprintf(topo_buf, sizeof(topo_buf),
                "Hybrid %uC/%uT (%u tiers) | %ux%.0f MB L3 | %u KB L1D",
                info.physical_cores, info.logical_threads, info.core_tiers,
                info.l3_slices, l3_mb, info.l1d_kb);
        } else {
            std::snprintf(topo_buf, sizeof(topo_buf),
                "Hybrid %uC/%uT (%u tiers) | %.0f MB L3 | %u KB L1D",
                info.physical_cores, info.logical_threads, info.core_tiers, l3_mb, info.l1d_kb);
        }
    } else {
        if (info.l3_slices > 0u) {
            std::snprintf(topo_buf, sizeof(topo_buf),
                "Symmetric %uC/%uT | %ux%.0f MB L3 | %u KB L1D",
                info.physical_cores, info.logical_threads,
                info.l3_slices, l3_mb, info.l1d_kb);
        } else {
            std::snprintf(topo_buf, sizeof(topo_buf),
                "Symmetric %uC/%uT | %.0f MB L3 | %u KB L1D",
                info.physical_cores, info.logical_threads, l3_mb, info.l1d_kb);
        }
    }
    info.topology_summary = topo_buf;

#if defined(__APPLE__)
    uint64_t mem_bytes = 0ull;
    if (sysctl_u64("hw.memsize", mem_bytes)) {
        info.ram_mb = mem_bytes / (1024ull * 1024ull);
        info.avail_ram_mb = info.ram_mb;
        mach_port_t host_port = mach_host_self();
        vm_size_t page_sz = 0;
        vm_statistics64_data_t vm_stat{};
        mach_msg_type_number_t count = HOST_VM_INFO64_COUNT;
        if (host_page_size(host_port, &page_sz) == KERN_SUCCESS && page_sz > 0u &&
            host_statistics64(host_port, HOST_VM_INFO64,
                              reinterpret_cast<host_info64_t>(&vm_stat), &count) == KERN_SUCCESS) {
            const uint64_t avail_pages =
                static_cast<uint64_t>(vm_stat.free_count) +
                static_cast<uint64_t>(vm_stat.inactive_count) +
                static_cast<uint64_t>(vm_stat.purgeable_count);
            const uint64_t avail_bytes = std::min(mem_bytes, avail_pages * static_cast<uint64_t>(page_sz));
            if (avail_bytes > 0ull) {
                info.avail_ram_mb = avail_bytes / (1024ull * 1024ull);
            }
        }
        (void)mach_port_deallocate(mach_task_self(), host_port);
    }
    uint32_t n_perflevels = 1u;
    if (!sysctl_u32("hw.nperflevels", n_perflevels) || n_perflevels == 0u) {
        n_perflevels = 1u;
    }
    const uint32_t clamped_levels = std::min(n_perflevels, 8u);
    uint32_t a_min_l1d = 0xFFFFFFFFu;
    uint32_t a_min_l2  = 0xFFFFFFFFu;
    uint32_t a_max_l2  = 0u;
    uint64_t a_max_l3  = 0ull;
    std::vector<uint32_t> level_cpus(clamped_levels, 0u);
    uint32_t total_level_cpus = 0u;

    for (uint32_t lv = 0u; lv < clamped_levels; ++lv) {
        char key[64]{};
        uint64_t v = 0ull;
        uint32_t c_lv = 0u;
        std::snprintf(key, sizeof(key), "hw.perflevel%u.physicalcpu", lv);
        if (sysctl_u32(key, c_lv) && c_lv > 0u) {
            level_cpus[lv] = c_lv;
            total_level_cpus += c_lv;
        }
        std::snprintf(key, sizeof(key), "hw.perflevel%u.l1dcachesize", lv);
        if (sysctl_u64(key, v) && v > 0ull) {
            const uint32_t kb = static_cast<uint32_t>(v / 1024ull);
            if (kb > 0u && kb < a_min_l1d) a_min_l1d = kb;
        }
        std::snprintf(key, sizeof(key), "hw.perflevel%u.l2cachesize", lv);
        if (sysctl_u64(key, v) && v > 0ull) {
            const uint32_t kb = static_cast<uint32_t>(v / 1024ull);
            if (kb > 0u && kb < a_min_l2) a_min_l2 = kb;
            if (kb > a_max_l2) a_max_l2 = kb;
        }
        std::snprintf(key, sizeof(key), "hw.perflevel%u.l3cachesize", lv);
        if (sysctl_u64(key, v) && v > a_max_l3) {
            a_max_l3 = v;
        }
    }
    uint64_t fb_val = 0ull;
    if (a_min_l1d == 0xFFFFFFFFu && sysctl_u64("hw.l1dcachesize", fb_val) && fb_val > 0ull) {
        a_min_l1d = static_cast<uint32_t>(fb_val / 1024ull);
    }
    if (a_max_l2 == 0u && sysctl_u64("hw.l2cachesize", fb_val) && fb_val > 0ull) {
        a_max_l2 = static_cast<uint32_t>(fb_val / 1024ull);
        a_min_l2 = a_max_l2;
    }
    if (a_max_l3 == 0ull && sysctl_u64("hw.l3cachesize", fb_val) && fb_val > 0ull) {
        a_max_l3 = fb_val;
    }

    if (a_min_l1d != 0xFFFFFFFFu) info.l1d_kb = a_min_l1d;
    if (a_max_l2 > 0u) {
        info.l2_kb = a_max_l2;
        info.l2_min_kb = (a_min_l2 != 0xFFFFFFFFu) ? a_min_l2 : a_max_l2;
    }
    if (a_max_l3 > 0ull) {
        info.l3_slices = 1u;
        info.l3_slice_bytes = a_max_l3;
        info.l3_total_bytes = a_max_l3;
        for (PhysicalCore& pc : info.cores) {
            pc.has_l3 = true;
            pc.l3_bytes = a_max_l3;
        }
    }

    const bool have_l3_apple = (a_max_l3 > 0ull);
    const double apple_cache_mb = have_l3_apple
        ? (static_cast<double>(a_max_l3) / (1024.0 * 1024.0))
        : (static_cast<double>(info.l2_kb) / 1024.0);
    const char* apple_cache_lbl = have_l3_apple ? "L3" : "L2";

    if (clamped_levels > 1u && total_level_cpus > 0u) {
        info.core_tiers = clamped_levels;
        info.is_hybrid = true;
        uint32_t cursor = 0u;
        for (uint32_t lv = 0u; lv < clamped_levels; ++lv) {
            const uint8_t eff = static_cast<uint8_t>((clamped_levels - 1u) - lv);
            const uint32_t end_c = std::min<uint32_t>(static_cast<uint32_t>(info.cores.size()), cursor + level_cpus[lv]);
            for (uint32_t i = cursor; i < end_c; ++i) {
                info.cores[i].efficiency_class = eff;
                info.cores[i].scheduling_class = eff;
            }
            cursor = end_c;
        }
        if (clamped_levels == 2u && level_cpus[0] > 0u && level_cpus[1] > 0u) {
            std::snprintf(topo_buf, sizeof(topo_buf),
                "Hybrid %uC/%uT (%uP+%uE) | %.0f MB %s | %u KB L1D",
                info.physical_cores, info.logical_threads, level_cpus[0], level_cpus[1],
                apple_cache_mb, apple_cache_lbl, info.l1d_kb);
        } else {
            std::snprintf(topo_buf, sizeof(topo_buf),
                "Hybrid %uC/%uT (%u tiers) | %.0f MB %s | %u KB L1D",
                info.physical_cores, info.logical_threads, clamped_levels,
                apple_cache_mb, apple_cache_lbl, info.l1d_kb);
        }
        info.topology_summary = topo_buf;
    } else if (info.l2_kb > 0u || info.l1d_kb > 0u || have_l3_apple) {
        std::snprintf(topo_buf, sizeof(topo_buf),
            "Symmetric %uC/%uT | %.0f MB %s | %u KB L1D",
            info.physical_cores, info.logical_threads,
            apple_cache_mb, apple_cache_lbl, info.l1d_kb);
        info.topology_summary = topo_buf;
    }
#elif defined(__linux__) || defined(__ANDROID__)
    std::ifstream mifs("/proc/meminfo");
    std::string mline;
    while (std::getline(mifs, mline)) {
        if (mline.rfind("MemTotal:", 0) == 0) {
            const uint64_t kb = static_cast<uint64_t>(std::strtoull(mline.c_str() + 9, nullptr, 10));
            info.ram_mb = kb / 1024ull;
        } else if (mline.rfind("MemAvailable:", 0) == 0) {
            const uint64_t kb = static_cast<uint64_t>(std::strtoull(mline.c_str() + 13, nullptr, 10));
            info.avail_ram_mb = kb / 1024ull;
        }
    }
#endif
    return info;
}

#endif // _WIN32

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
        // PinMode::Threads - exact user-selected logical slots in cpu.all_slots[]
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
