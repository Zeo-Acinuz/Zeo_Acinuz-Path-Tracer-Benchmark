#pragma once
#include <cstdint>
#include <string>

namespace zapt {

// Pre-computed canonical SHA-256 hashes (verified 0-byte diff across Scalar, SSE4.2, AVX2, AVX-512 & Zen 3 / Zen 5)
constexpr const char* kGoldenSentinelSha256  = "98f23ef980e3ce053a5e9a61207cadc5bf0a25be32dad785c366af9f1c6f59be";
constexpr const char* kGoldenClassicD1Sha256 = "a650b4f3e7567c4b5336607171f5c79e74494d3d12cbe82a9dd90cbcf0ceac7c";
constexpr const char* kGoldenHighD2Sha256    = "6280ab0aee14fbdc8a10a905095e358b5e69ed80a4b9155796e6d37b8b5774ee";

constexpr uint64_t kExpectedGeomHash[4] = {
    0xce3beb1264c44ce2ull, // Detail 1 (203,032 tris)
    0xd91d6376789ab83aull, // Detail 2 (981,016 tris)
    0x82a6d73d693da9e2ull, // Detail 3 (2,670,616 tris)
    0xb932df290b7fac02ull  // Detail 4 Xtreme (4,481,048 tris)
};

struct GuardEnv {
    std::string exe_sha256;
    std::string hypervisor_vendor;
    std::string env_summary;
    std::string timer_source;
    uint64_t qpc_freq_hz = 0;
    bool invariant_tsc = false;
    bool hypervisor_present = false;
    bool bare_metal_vbs = false;
    bool guest_vm_detected = false;
    bool debugger_detected = false;
    bool high_priority_ok = false;
};

struct TripleClockSpan {
    int64_t qpc_freq = 0;
    int64_t qpc_start = 0;
    int64_t qpc_end = 0;
    uint64_t tick_start = 0;
    uint64_t tick_end = 0;
    uint64_t tsc_start = 0;
    uint64_t tsc_end = 0;

    double qpc_ms = 0.0;
    double tick64_ms = 0.0;
    uint64_t tsc_delta = 0;
    double timer_skew_pct = 0.0;
    bool timer_skew_flagged = false;

    void begin();
    void end();
};

GuardEnv query_verify_guard_env();
bool check_debugger_live();
std::string compute_self_exe_sha256();
const char* expected_full_frame_sha256(uint32_t w, uint32_t h, uint32_t spp, uint32_t bounces, uint32_t detail);

} // namespace zapt
