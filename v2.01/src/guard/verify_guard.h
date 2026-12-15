#pragma once
#include "contracts/types.h"
#include <cstdint>
#include <string>

namespace zapt {

// V2.0 Strict-LCD Cache-Ladder Canonical SHA-256 Hashes (0-byte parity across Scalar, SSE4.2, AVX2, AVX-512)
// - Golden Sentinel: 64x36 @ 4 spp, D2 (582 tris, 128 KB L2), 8 bounces
// - CLASSIC-1080P  : 1920x1080 @ 16 spp, D2 (582 tris, 128 KB L2), 6 bounces
// - XTREME-4K (D2) : 3840x2160 @ 512 spp, D2 (582 tris, 128 KB L2), 8 bounces (Official Locked)
// - XTREME-4K (D4) : 3840x2160 @ 512 spp, D4 (4.48M tris, DRAM), 8 bounces (unchanged from V1.27X)
constexpr const char* kGoldenSentinelSha256     = "63c85c40ff78d8fbcaef60031a402e3a6a602502c70ad3b50c109b6b8fc210ec";
constexpr const char* kGoldenClassic1080pSha256 = "5e341cbdd52efdbfb39b552038ca001548af0e91e7bb04c8c64a9e8947a85191";
constexpr const char* kGoldenXtreme4kD2Sha256   = "591f16e3fe12a3c133309fb99f5cf7434554b536a335d56e376847c495616a4a";
constexpr const char* kGoldenXtreme4kD4Sha256   = "680ff5a5df97abec7304d48ebb8dcb3482ba7ba3bffc9e9439a64346a6ad33a9";

constexpr uint64_t kExpectedGeomHash[4] = {
    0x87a322b2b9a38fe5ull, // Detail 1 (118 tris, 32 KB L1D LCD, 0 textures)
    0xa13a711672c510e8ull, // Detail 2 (582 tris, 128 KB L2 LCD, 32x32 textures) [Official]
    0x266d04f74562e7ceull, // Detail 3 (21,592 tris, 4 MB L3 LCD, 256x256 textures)
    0xb932df290b7fac02ull  // Detail 4 (4,481,048 tris, >512 MB DRAM spill, 4096x4096 textures)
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

// Queries VBS-safe bare-metal vs. Guest VM state, live debugger, self EXE SHA-256,
// QPC/Invariant TSC source, and configures telemetry-safe process priority (NORMAL class + BELOW_NORMAL workers).
GuardEnv query_verify_guard_env();

// Live check for attached local or remote debuggers.
bool check_debugger_live();

// Computes SHA-256 digest of the running executable on disk.
std::string compute_self_exe_sha256();

// Returns canonical full-frame SHA-256 for locked canonical configurations, or nullptr.
const char* expected_full_frame_sha256(uint32_t w, uint32_t h, uint32_t spp, uint32_t bounces, uint32_t detail);

} // namespace zapt
