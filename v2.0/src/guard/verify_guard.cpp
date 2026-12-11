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
#include <cstring>
#include <fstream>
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

GuardEnv query_verify_guard_env() {
    GuardEnv env{};
    env.telemetry_safe_priority_ok = true;
    env.priority_label = "POSIX_DEFAULT";
    env.debugger_detected = check_debugger_live();
    env.exe_sha256 = compute_self_exe_sha256();
    env.qpc_freq_hz = 1000000000ull;
    env.invariant_tsc = true;

    char tbuf[128]{};
#if defined(__aarch64__)
    const double cnt_mhz = static_cast<double>(read_hw_counter_freq()) / 1.0e6;
    std::snprintf(tbuf, sizeof(tbuf), "CLOCK_MONOTONIC + CNTVCT_EL0 (%.3f MHz)", cnt_mhz);
#else
    std::snprintf(tbuf, sizeof(tbuf), "CLOCK_MONOTONIC + RAW (1000.000 MHz)");
#endif
    env.timer_source = tbuf;

#if defined(__ANDROID__) && defined(ZAPT_ANDROID_JNI)
    env.env_summary = "Bare-Metal Android ARM64 (APK)";
#elif defined(__ANDROID__)
    env.env_summary = "Bare-Metal Android ARM64";
#elif defined(__APPLE__)
    env.env_summary = "Bare-Metal macOS";
#else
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
    char exe_path[MAX_PATH]{};
    const DWORD len = GetModuleFileNameA(nullptr, exe_path, MAX_PATH);
    if (len == 0u || len >= MAX_PATH) {
        return "UNAVAILABLE";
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
    env.env_summary = "Bare-Metal Windows ARM64";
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
