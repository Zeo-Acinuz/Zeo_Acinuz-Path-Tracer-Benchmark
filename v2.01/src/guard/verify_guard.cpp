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
#if defined(_M_ARM64) && !defined(ARM64_CNTVCT)
#define ARM64_CNTVCT ARM64_SYSREG(3, 3, 14, 0, 2)
#endif
#else
#include <time.h>
#include <unistd.h>
#if defined(__x86_64__)
#include <cpuid.h>
#endif
#if defined(__ANDROID__)
#include <sys/system_properties.h>
#endif
#if defined(ZAPT_ANDROID_JNI)
#include <dlfcn.h>
#endif
#if defined(__APPLE__)
#include <mach-o/dyld.h>
#include <sys/sysctl.h>
#endif
#endif

#include "guard/verify_guard.h"
#include "contracts/sha256.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

namespace zapt {

#if !defined(_WIN32)
namespace {

inline uint64_t read_hw_counter() {
#if defined(__aarch64__)
    uint64_t v = 0ull;
    asm volatile("mrs %0, cntvct_el0" : "=r"(v));
    return v;
#elif defined(__x86_64__) || defined(__i386__)
    uint32_t lo = 0u, hi = 0u;
    asm volatile("rdtsc" : "=a"(lo), "=d"(hi));
    return (static_cast<uint64_t>(hi) << 32u) | static_cast<uint64_t>(lo);
#else
    struct timespec ts{};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<uint64_t>(ts.tv_sec) * 1000000000ull + static_cast<uint64_t>(ts.tv_nsec);
#endif
}

inline uint64_t read_hw_counter_freq() {
#if defined(__aarch64__)
    uint64_t f = 0ull;
    asm volatile("mrs %0, cntfrq_el0" : "=r"(f));
    return f;
#else
    return 1000000000ull;
#endif
}

inline uint64_t clock_ns(clockid_t cid) {
    struct timespec ts{};
    if (clock_gettime(cid, &ts) != 0) return 0ull;
    return static_cast<uint64_t>(ts.tv_sec) * 1000000000ull + static_cast<uint64_t>(ts.tv_nsec);
}

} // namespace

void TripleClockSpan::begin() {
    qpc_freq = 1000000000ll;
#ifdef CLOCK_MONOTONIC_RAW
    tick_start = clock_ns(CLOCK_MONOTONIC_RAW);
#else
    tick_start = clock_ns(CLOCK_MONOTONIC);
#endif
    tsc_start = read_hw_counter();
    qpc_start = static_cast<int64_t>(clock_ns(CLOCK_MONOTONIC));
}

void TripleClockSpan::end() {
    qpc_end = static_cast<int64_t>(clock_ns(CLOCK_MONOTONIC));
    tsc_end = read_hw_counter();
#ifdef CLOCK_MONOTONIC_RAW
    tick_end = clock_ns(CLOCK_MONOTONIC_RAW);
#else
    tick_end = clock_ns(CLOCK_MONOTONIC);
#endif

    if (qpc_freq > 0 && qpc_end >= qpc_start) {
        qpc_ms = static_cast<double>(qpc_end - qpc_start) / 1.0e6;
    } else {
        qpc_ms = 0.0;
    }
    tick64_ms = (tick_end >= tick_start) ? (static_cast<double>(tick_end - tick_start) / 1.0e6) : 0.0;
    tsc_delta = (tsc_end >= tsc_start) ? (tsc_end - tsc_start) : 0ull;

    const double diff_ms = std::fabs(qpc_ms - tick64_ms);
    const double denom = std::max(qpc_ms, 1000.0);
    timer_skew_pct = (diff_ms / denom) * 100.0;

    if (qpc_freq <= 0 || qpc_end < qpc_start) {
        timer_skew_flagged = true;
    } else if (qpc_ms >= 2000.0) {
        const double limit_ms = std::max(85.0, qpc_ms * 0.025);
        timer_skew_flagged = (diff_ms > limit_ms);
    } else {
        timer_skew_flagged = false;
    }
}

bool check_debugger_live() {
#if defined(__linux__) || defined(__ANDROID__)
    std::ifstream ifs("/proc/self/status");
    std::string line;
    while (std::getline(ifs, line)) {
        if (line.rfind("TracerPid:", 0) == 0) {
            const char* p = line.c_str() + 10;
            while (*p == ' ' || *p == '\t') ++p;
            return (std::atoi(p) != 0);
        }
    }
#elif defined(__APPLE__)
    int mib[4] = {CTL_KERN, KERN_PROC, KERN_PROC_PID, getpid()};
    struct kinfo_proc kinfo{};
    size_t sz = sizeof(kinfo);
    if (sysctl(mib, 4u, &kinfo, &sz, nullptr, 0) == 0) {
        return ((kinfo.kp_proc.p_flag & P_TRACED) != 0);
    }
#endif
    return false;
}

std::string compute_self_exe_sha256() {
    std::string path;
#if defined(ZAPT_ANDROID_JNI)
    Dl_info dli{};
    if (dladdr(reinterpret_cast<const void*>(&compute_self_exe_sha256), &dli) != 0 &&
        dli.dli_fname != nullptr && dli.dli_fname[0] != '\0') {
        path = dli.dli_fname;
        const size_t bang = path.find("!/");
        if (bang != std::string::npos) {
            path = path.substr(0u, bang);
        }
    }
#elif defined(__linux__) || defined(__ANDROID__)
    char buf[4096]{};
    const ssize_t n = readlink("/proc/self/exe", buf, sizeof(buf) - 1u);
    if (n > 0) {
        buf[n] = '\0';
        path = buf;
    }
#elif defined(__APPLE__)
    uint32_t sz = 0u;
    _NSGetExecutablePath(nullptr, &sz);
    if (sz > 0u && sz < 4096u) {
        std::string tmp(sz, '\0');
        if (_NSGetExecutablePath(tmp.data(), &sz) == 0) {
            path = tmp.c_str();
        }
    }
#endif
    if (path.empty()) return "UNAVAILABLE";
    std::ifstream ifs(path, std::ios::binary | std::ios::ate);
    if (!ifs) return "UNAVAILABLE";
    const std::streamoff fsz = ifs.tellg();
    if (fsz <= 0 || fsz > 64 * 1024 * 1024) return "UNAVAILABLE";
    ifs.seekg(0, std::ios::beg);
    std::vector<uint8_t> bytes(static_cast<size_t>(fsz), 0u);
    if (!ifs.read(reinterpret_cast<char*>(bytes.data()), fsz)) return "UNAVAILABLE";
    return sha256_hex(bytes);
}

#if defined(__linux__) && !defined(__ANDROID__)
namespace {
std::string detect_linux_dmi_vm() {
    static const char* kDmiPaths[] = {
        "/sys/class/dmi/id/sys_vendor",
        "/sys/class/dmi/id/product_name",
        "/sys/class/dmi/id/board_vendor"
    };
    static const char* kVmTokens[] = {
        "QEMU", "KVM", "VMware", "VirtualBox", "innotek",
        "Xen", "Bochs", "Parallels", "BHYVE", "Microsoft Corporation",
        "Google Compute Engine", "Amazon EC2", "OpenStack"
    };
    for (const char* path : kDmiPaths) {
        std::ifstream ifs(path);
        std::string line;
        if (!std::getline(ifs, line)) continue;
        for (const char* tok : kVmTokens) {
            if (line.find(tok) != std::string::npos) {
                if (std::strcmp(tok, "Microsoft Corporation") == 0) {
                    std::ifstream pifs("/sys/class/dmi/id/product_name");
                    std::string prod;
                    if (!std::getline(pifs, prod) || prod.find("Virtual Machine") == std::string::npos) {
                        continue;
                    }
                    return "Hyper-V DMI";
                }
                return std::string(tok);
            }
        }
    }
    // Device-tree fallback for non-DMI ARM64 QEMU/KVM/Xen guests
    static const char* kDtPaths[] = {
        "/proc/device-tree/hypervisor/compatible",
        "/proc/device-tree/compatible"
    };
    static const char* kDtTokens[] = {
        "linux,dummy-virt", "qemu", "kvm", "xen", "vmware", "hyper-v"
    };
    for (const char* path : kDtPaths) {
        std::ifstream ifs(path, std::ios::binary);
        if (!ifs) continue;
        std::string raw((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
        for (char& ch : raw) {
            if (ch == '\0') ch = ' ';
            else if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch - 'A' + 'a');
        }
        for (const char* tok : kDtTokens) {
            if (raw.find(tok) != std::string::npos) {
                return std::string(tok);
            }
        }
    }
    return "";
}
} // namespace
#endif

#if defined(__ANDROID__)
namespace {
std::string read_android_guard_prop(const char* key) {
    char val[PROP_VALUE_MAX + 1]{};
    const int n = __system_property_get(key, val);
    if (n <= 0) return "";
    return std::string(val, static_cast<size_t>(n));
}

std::string to_lower_ascii(std::string s) {
    for (char& ch : s) {
        if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch - 'A' + 'a');
    }
    return s;
}

void detect_android_virtualization(GuardEnv& env, bool is_apk) {
    const std::string qemu = read_android_guard_prop("ro.kernel.qemu");
    const std::string vdev = read_android_guard_prop("ro.hardware.virtual_device");
    const std::string hw   = to_lower_ascii(read_android_guard_prop("ro.hardware"));
    const std::string ch   = to_lower_ascii(read_android_guard_prop("ro.build.characteristics"));
    const std::string mdl  = to_lower_ascii(read_android_guard_prop("ro.product.model"));
    const std::string dev  = to_lower_ascii(read_android_guard_prop("ro.product.device"));
    const std::string joined = hw + " " + mdl + " " + dev;

    std::string hit;
    if (qemu == "1") {
        hit = "QEMU";
    } else if (vdev == "1" || joined.find("cutf_cvm") != std::string::npos || joined.find("vsoc") != std::string::npos) {
        hit = "Cuttlefish";
    } else if (joined.find("ranchu") != std::string::npos) {
        hit = "Ranchu";
    } else if (joined.find("goldfish") != std::string::npos) {
        hit = "Goldfish";
    } else if (joined.find("vbox86") != std::string::npos || joined.find("genymotion") != std::string::npos) {
        hit = "VirtualBox";
    } else if (ch.find("emulator") != std::string::npos || joined.find("sdk_gphone") != std::string::npos) {
        hit = "Android Emulator";
    }

    if (!hit.empty()) {
        env.hypervisor_present = true;
        env.hypervisor_vendor = hit;
        env.guest_vm_detected = true;
        env.env_summary = std::string("GUEST VM (Android Emulator: ") + hit + (is_apk ? ", APK)" : ")");
    } else {
        env.env_summary = is_apk ? "Bare-Metal Android ARM64 (APK)" : "Bare-Metal Android ARM64";
    }
}
} // namespace
#endif

#if defined(__APPLE__)
namespace {
void detect_macos_virtualization(GuardEnv& env) {
    int hv_present = 0;
    size_t sz = sizeof(hv_present);
    if (sysctlbyname("kern.hv_vmm_present", &hv_present, &sz, nullptr, 0) == 0 && hv_present == 1) {
        env.hypervisor_present = true;
        env.hypervisor_vendor = "Apple HV";
        env.guest_vm_detected = true;
        env.env_summary = "GUEST VM (macOS Hypervisor)";
        return;
    }
    int translated = 0;
    sz = sizeof(translated);
    if (sysctlbyname("sysctl.proc_translated", &translated, &sz, nullptr, 0) == 0 && translated == 1) {
        env.env_summary = "macOS (Rosetta 2 Emulation)";
        return;
    }
    env.env_summary = "Bare-Metal macOS";
}
} // namespace
#endif

GuardEnv query_verify_guard_env() {
    GuardEnv env{};
    env.telemetry_safe_priority_ok = true;
    env.priority_label = "POSIX_DEFAULT";
    env.debugger_detected = check_debugger_live();
    env.exe_sha256 = compute_self_exe_sha256();
    env.qpc_freq_hz = 1000000000ull;

    char tbuf[128]{};
#if defined(__x86_64__)
    unsigned int eax_ext0 = 0u, ebx_ext0 = 0u, ecx_ext0 = 0u, edx_ext0 = 0u;
    if (__get_cpuid(0x80000000u, &eax_ext0, &ebx_ext0, &ecx_ext0, &edx_ext0) != 0 &&
        eax_ext0 >= 0x80000007u) {
        unsigned int eax7 = 0u, ebx7 = 0u, ecx7 = 0u, edx7 = 0u;
        __cpuid(0x80000007u, eax7, ebx7, ecx7, edx7);
        env.invariant_tsc = (edx7 & (1u << 8u)) != 0u;
    }
    std::snprintf(tbuf, sizeof(tbuf), "CLOCK_MONOTONIC + RAW (1000.000 MHz%s)",
                  env.invariant_tsc ? ", Invariant TSC" : "");
    env.timer_source = tbuf;

    unsigned int eax1 = 0u, ebx1 = 0u, ecx1 = 0u, edx1 = 0u;
    if (__get_cpuid(1u, &eax1, &ebx1, &ecx1, &edx1) != 0) {
        env.hypervisor_present = (ecx1 & (1u << 31u)) != 0u;
    }
    if (env.hypervisor_present) {
        unsigned int hv_eax = 0u, hv_ebx = 0u, hv_ecx = 0u, hv_edx = 0u;
        __cpuid(0x40000000u, hv_eax, hv_ebx, hv_ecx, hv_edx);
        char vendor[13]{};
        std::memcpy(vendor + 0, &hv_ebx, 4);
        std::memcpy(vendor + 4, &hv_ecx, 4);
        std::memcpy(vendor + 8, &hv_edx, 4);
        vendor[12] = '\0';
        env.hypervisor_vendor = vendor;

        if (env.hypervisor_vendor == "Microsoft Hv") {
            unsigned int hv3_eax = 0u, hv3_ebx = 0u, hv3_ecx = 0u, hv3_edx = 0u;
            __cpuid(0x40000003u, hv3_eax, hv3_ebx, hv3_ecx, hv3_edx);
            const bool is_root_partition = (hv3_ebx & (1u << 12u)) != 0u;
            if (is_root_partition) {
                env.bare_metal_vbs = true;
                env.guest_vm_detected = false;
                env.env_summary = "Bare-Metal (Hyper-V Root Partition)";
            } else {
                env.guest_vm_detected = true;
                env.env_summary = "GUEST VM (Microsoft Hv)";
            }
        } else {
            env.guest_vm_detected = true;
            env.env_summary = std::string("GUEST VM (") +
                (env.hypervisor_vendor.empty() ? "Unknown Hypervisor" : env.hypervisor_vendor) + ")";
        }
    } else {
#if defined(__linux__) && !defined(__ANDROID__)
        const std::string dmi_vm = detect_linux_dmi_vm();
        if (!dmi_vm.empty()) {
            env.hypervisor_present = true;
            env.hypervisor_vendor = dmi_vm;
            env.guest_vm_detected = true;
            env.env_summary = std::string("GUEST VM (") + dmi_vm + ")";
        } else {
            env.env_summary = "Bare-Metal Native";
        }
#elif defined(__APPLE__)
        detect_macos_virtualization(env);
#else
        env.env_summary = "Bare-Metal Native";
#endif
    }
#elif defined(__aarch64__)
    env.invariant_tsc = true;
    const double cnt_mhz = static_cast<double>(read_hw_counter_freq()) / 1.0e6;
    std::snprintf(tbuf, sizeof(tbuf), "CLOCK_MONOTONIC + CNTVCT_EL0 (%.3f MHz)", cnt_mhz);
    env.timer_source = tbuf;
#if defined(__ANDROID__) && defined(ZAPT_ANDROID_JNI)
    detect_android_virtualization(env, true);
#elif defined(__ANDROID__)
    detect_android_virtualization(env, false);
#elif defined(__APPLE__)
    detect_macos_virtualization(env);
#elif defined(__linux__)
    const std::string dmi_vm = detect_linux_dmi_vm();
    if (!dmi_vm.empty()) {
        env.hypervisor_present = true;
        env.hypervisor_vendor = dmi_vm;
        env.guest_vm_detected = true;
        env.env_summary = std::string("GUEST VM (") + dmi_vm + ")";
    } else {
        env.env_summary = "Bare-Metal Linux ARM64";
    }
#else
    env.env_summary = "Linux Native";
#endif
#else
    env.invariant_tsc = true;
    std::snprintf(tbuf, sizeof(tbuf), "CLOCK_MONOTONIC + RAW (1000.000 MHz)");
    env.timer_source = tbuf;
    env.env_summary = "Linux Native";
#endif
    return env;
}

#else // _WIN32
void TripleClockSpan::begin() {
    LARGE_INTEGER freq{}, now{};
    QueryPerformanceFrequency(&freq);
    qpc_freq = freq.QuadPart;
    tick_start = static_cast<uint64_t>(GetTickCount64());
#if defined(_M_X64) || defined(__x86_64__)
    tsc_start = static_cast<uint64_t>(__rdtsc());
#elif defined(_M_ARM64)
    tsc_start = static_cast<uint64_t>(_ReadStatusReg(ARM64_CNTVCT));
#else
    tsc_start = 0ull;
#endif
    QueryPerformanceCounter(&now);
    qpc_start = now.QuadPart;
}

void TripleClockSpan::end() {
    LARGE_INTEGER now{};
    QueryPerformanceCounter(&now);
    qpc_end = now.QuadPart;
#if defined(_M_X64) || defined(__x86_64__)
    tsc_end = static_cast<uint64_t>(__rdtsc());
#elif defined(_M_ARM64)
    tsc_end = static_cast<uint64_t>(_ReadStatusReg(ARM64_CNTVCT));
#else
    tsc_end = 0ull;
#endif
    tick_end = static_cast<uint64_t>(GetTickCount64());

    if (qpc_freq > 0 && qpc_end >= qpc_start) {
        qpc_ms = (static_cast<double>(qpc_end - qpc_start) * 1000.0) / static_cast<double>(qpc_freq);
    } else {
        qpc_ms = 0.0;
    }
    tick64_ms = (tick_end >= tick_start) ? static_cast<double>(tick_end - tick_start) : 0.0;
    tsc_delta = (tsc_end >= tsc_start) ? (tsc_end - tsc_start) : 0ull;

    const double diff_ms = std::fabs(qpc_ms - tick64_ms);
    const double denom = std::max(qpc_ms, 1000.0);
    timer_skew_pct = (diff_ms / denom) * 100.0;

    // Anti-skew rule: ignore GetTickCount64's 15.6 ms tick granularity on sub-2s runs;
    // on >=2s runs flag if QPC and Tick64 diverge by more than max(85 ms, 2.5% of QPC).
    if (qpc_freq <= 0 || qpc_end < qpc_start) {
        timer_skew_flagged = true;
    } else if (qpc_ms >= 2000.0) {
        const double limit_ms = std::max(85.0, qpc_ms * 0.025);
        timer_skew_flagged = (diff_ms > limit_ms);
    } else {
        timer_skew_flagged = false;
    }
}

bool check_debugger_live() {
    if (IsDebuggerPresent() != FALSE) {
        return true;
    }
    BOOL remote = FALSE;
    if (CheckRemoteDebuggerPresent(GetCurrentProcess(), &remote) != FALSE && remote != FALSE) {
        return true;
    }
    return false;
}

std::string compute_self_exe_sha256() {
    std::string exe_path(MAX_PATH, '\0');
    while (true) {
        const DWORD cap = static_cast<DWORD>(exe_path.size());
        const DWORD len = GetModuleFileNameA(nullptr, exe_path.data(), cap);
        if (len == 0u) {
            return "UNAVAILABLE";
        }
        if (len < cap) {
            exe_path.resize(static_cast<size_t>(len));
            break;
        }
        if (exe_path.size() >= 32768u) {
            return "UNAVAILABLE";
        }
        exe_path.resize(exe_path.size() * 2u, '\0');
    }
    std::ifstream ifs(exe_path, std::ios::binary | std::ios::ate);
    if (!ifs) {
        return "UNAVAILABLE";
    }
    const std::streamoff sz = ifs.tellg();
    if (sz <= 0 || sz > 64 * 1024 * 1024) {
        return "UNAVAILABLE";
    }
    ifs.seekg(0, std::ios::beg);
    std::vector<uint8_t> bytes(static_cast<size_t>(sz), 0u);
    if (!ifs.read(reinterpret_cast<char*>(bytes.data()), sz)) {
        return "UNAVAILABLE";
    }
    return sha256_hex(bytes);
}

GuardEnv query_verify_guard_env() {
    GuardEnv env{};
    // Telemetry-safe priority model: keep process in NORMAL_PRIORITY_CLASS while render
    // workers run at THREAD_PRIORITY_BELOW_NORMAL (with OS power-throttling opt-out active).
    // Delivers 100.0% core saturation on an idle rig with zero sensor-poll stalls and instant GUI Cancel.
    env.telemetry_safe_priority_ok = (SetPriorityClass(GetCurrentProcess(), NORMAL_PRIORITY_CLASS) != FALSE);
    env.priority_label = env.telemetry_safe_priority_ok ? "NORMAL/BELOW_NORMAL (Telemetry-Safe)" : "OS_DEFAULT";
    env.debugger_detected = check_debugger_live();
    env.exe_sha256 = compute_self_exe_sha256();

    LARGE_INTEGER freq{};
    if (QueryPerformanceFrequency(&freq) && freq.QuadPart > 0) {
        env.qpc_freq_hz = static_cast<uint64_t>(freq.QuadPart);
    }

#if defined(_M_X64) || defined(__x86_64__)
    int regs_ext0[4]{};
    __cpuid(regs_ext0, static_cast<int>(0x80000000u));
    if (static_cast<uint32_t>(regs_ext0[0]) >= 0x80000007u) {
        int regs_ext7[4]{};
        __cpuid(regs_ext7, static_cast<int>(0x80000007u));
        env.invariant_tsc = (static_cast<uint32_t>(regs_ext7[3]) & (1u << 8u)) != 0u;
    }

    char tbuf[128]{};
    std::snprintf(tbuf, sizeof(tbuf), "Win32 QPC (%.3f MHz%s)",
                  static_cast<double>(env.qpc_freq_hz) / 1.0e6,
                  env.invariant_tsc ? ", Invariant TSC" : "");
    env.timer_source = tbuf;

    int regs1[4]{};
    __cpuid(regs1, 1);
    env.hypervisor_present = (static_cast<uint32_t>(regs1[2]) & (1u << 31u)) != 0u;

    if (env.hypervisor_present) {
        int hv0[4]{};
        __cpuid(hv0, static_cast<int>(0x40000000u));
        char vendor[13]{};
        std::memcpy(vendor + 0, &hv0[1], 4);
        std::memcpy(vendor + 4, &hv0[2], 4);
        std::memcpy(vendor + 8, &hv0[3], 4);
        vendor[12] = '\0';
        env.hypervisor_vendor = vendor;

        if (env.hypervisor_vendor == "Microsoft Hv") {
            int hv3[4]{};
            __cpuid(hv3, static_cast<int>(0x40000003u));
            const bool is_root_partition = (static_cast<uint32_t>(hv3[1]) & (1u << 12u)) != 0u;
            if (is_root_partition) {
                env.bare_metal_vbs = true;
                env.guest_vm_detected = false;
                env.env_summary = "Bare-Metal (Win11 VBS/HVCI Root)";
            } else {
                env.guest_vm_detected = true;
                env.env_summary = "GUEST VM (Hypervisor Partition)";
            }
        } else {
            env.guest_vm_detected = true;
            env.env_summary = std::string("GUEST VM (") +
                (env.hypervisor_vendor.empty() ? "Unknown Hypervisor" : env.hypervisor_vendor) + ")";
        }
    } else {
        env.env_summary = "Bare-Metal Native";
    }
#else
    env.invariant_tsc = true;
    char tbuf[128]{};
    std::snprintf(tbuf, sizeof(tbuf), "Win32 QPC + CNTVCT_EL0 (%.3f MHz)",
                  static_cast<double>(env.qpc_freq_hz) / 1.0e6);
    env.timer_source = tbuf;

    // Probe BIOS registry metadata for ARM64 hypervisors (Parallels, VMware, QEMU, Hyper-V, etc.)
    char mfg[128]{};
    char prod[128]{};
    DWORD cb_mfg = sizeof(mfg) - 1u;
    DWORD cb_prod = sizeof(prod) - 1u;
    (void)RegGetValueA(HKEY_LOCAL_MACHINE, "HARDWARE\\DESCRIPTION\\System\\BIOS",
                       "SystemManufacturer", RRF_RT_REG_SZ, nullptr, mfg, &cb_mfg);
    (void)RegGetValueA(HKEY_LOCAL_MACHINE, "HARDWARE\\DESCRIPTION\\System\\BIOS",
                       "SystemProductName", RRF_RT_REG_SZ, nullptr, prod, &cb_prod);
    const std::string bios_str = std::string(mfg) + " " + std::string(prod);
    static const char* kArmVmTokens[] = {
        "Parallels", "VMware", "QEMU", "KVM", "VirtualBox", "innotek", "Xen", "Bochs"
    };
    std::string vm_hit;
    for (const char* tok : kArmVmTokens) {
        if (bios_str.find(tok) != std::string::npos) {
            vm_hit = tok;
            break;
        }
    }
    if (vm_hit.empty() &&
        std::string(mfg).find("Microsoft Corporation") != std::string::npos &&
        std::string(prod).find("Virtual Machine") != std::string::npos) {
        vm_hit = "Hyper-V";
    }
    if (!vm_hit.empty()) {
        env.hypervisor_present = true;
        env.hypervisor_vendor = vm_hit;
        env.guest_vm_detected = true;
        env.env_summary = std::string("GUEST VM (") + vm_hit + ")";
    } else {
        env.env_summary = "Bare-Metal Windows ARM64";
    }
#endif
    return env;
}

#endif // !_WIN32

const char* expected_full_frame_sha256(uint32_t w, uint32_t h, uint32_t spp, uint32_t bounces, uint32_t detail) {
    if (w == 1920u && h == 1080u && spp == 16u && bounces == 6u && detail == 2u) {
        return kGoldenClassic1080pSha256;
    }
    if (w == 3840u && h == 2160u && spp == 512u && bounces == 8u && detail == 2u) {
        return kGoldenXtreme4kD2Sha256;
    }
    if (w == 3840u && h == 2160u && spp == 512u && bounces == 8u && detail == 4u) {
        return kGoldenXtreme4kD4Sha256;
    }
    // XTREME-8K..32K D2 tiers validate via Golden Sentinel + 64-px Scalar Spot-Verify + Tile Audit + QPC/Tick64 Anti-Skew.
    return nullptr;
}

} // namespace zapt
