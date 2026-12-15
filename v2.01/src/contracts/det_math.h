#pragma once
#include <cmath>
#include <cstdint>
#include <cstring>

#if defined(_MSC_VER)
#pragma fp_contract(off)
#elif defined(__clang__)
#pragma STDC FP_CONTRACT OFF
#endif

namespace zapt {

// Self-contained IEEE-754 float32 sin/cos with zero CRT/UCRT runtime ISA dispatch.
// Guarantees 100% bit-identical math across all x86-64 CPUs and compilers.
inline void det_sincos(float x, float& out_s, float& out_c) {
    constexpr float kInvHalfPi = 0.63661977236758134308f;
    constexpr float kHalfPiHi  = 1.5703125f;            // exact in 11 bits
    constexpr float kHalfPiMid = 4.837512969970703e-4f; // exact in 12 bits
    constexpr float kHalfPiLo  = 7.549789948768648e-8f;

    const float kf = std::floor(x * kInvHalfPi + 0.5f);
    const int32_t q = static_cast<int32_t>(kf);
    const float r = ((x - kf * kHalfPiHi) - kf * kHalfPiMid) - kf * kHalfPiLo;
    const float r2 = r * r;

    const float s_poly = r + (r * r2) * (-1.66666667e-1f +
        r2 * (8.33333333e-3f + r2 * (-1.98412698e-4f + r2 * 2.75573192e-6f)));
    const float c_poly = 1.0f + r2 * (-0.5f +
        r2 * (4.16666667e-2f + r2 * (-1.38888889e-3f + r2 * 2.48015873e-5f)));

    switch (q & 3) {
        case 0:  out_s =  s_poly; out_c =  c_poly; break;
        case 1:  out_s =  c_poly; out_c = -s_poly; break;
        case 2:  out_s = -s_poly; out_c = -c_poly; break;
        default: out_s = -c_poly; out_c =  s_poly; break;
    }
}

inline float det_sinf(float x) {
    float s = 0.0f, c = 0.0f;
    det_sincos(x, s, c);
    return s;
}

inline float det_cosf(float x) {
    float s = 0.0f, c = 0.0f;
    det_sincos(x, s, c);
    return c;
}

// Self-contained IEEE-754 float32 log2(x) for x > 0 (max error < 1e-7).
inline float det_log2f(float x) {
    if (x <= 0.0f) {
        return -126.0f;
    }
    uint32_t bits = 0u;
    std::memcpy(&bits, &x, sizeof(bits));
    int32_t exp = static_cast<int32_t>((bits >> 23u) & 0xFFu) - 127;
    const uint32_t mant_bits = (bits & 0x007FFFFFu) | 0x3F800000u;
    float m = 1.0f;
    std::memcpy(&m, &mant_bits, sizeof(m));
    if (m > 1.41421356f) {
        m *= 0.5f;
        exp += 1;
    }
    const float y = (m - 1.0f) / (m + 1.0f);
    const float y2 = y * y;
    const float p = 1.0f + y2 * (0.33333333f + y2 * (0.20000000f + y2 * (0.14285714f + y2 * 0.11111111f)));
    const float ln_m = 2.0f * y * p;
    constexpr float kLog2E = 1.4426950408889634f;
    return static_cast<float>(exp) + ln_m * kLog2E;
}

// Self-contained IEEE-754 float32 exp2(x) (max relative error < 1e-7).
inline float det_exp2f(float x) {
    if (x < -126.0f) return 0.0f;
    if (x >  127.0f) return 1e38f;
    const float kf = std::floor(x + 0.5f);
    const int32_t k = static_cast<int32_t>(kf);
    const float f = x - kf;
    constexpr float kLn2 = 0.6931471805599453f;
    const float z = f * kLn2;
    const float ez = 1.0f + z * (1.0f + z * (0.5f + z * (0.16666667f +
        z * (4.16666667e-2f + z * (8.33333333e-3f + z * (1.38888889e-3f + z * 1.98412698e-4f))))));
    const uint32_t scale_bits = static_cast<uint32_t>(k + 127) << 23u;
    float scale = 1.0f;
    std::memcpy(&scale, &scale_bits, sizeof(scale));
    return ez * scale;
}

// Self-contained IEEE-754 float32 gamma encode: x^(1/2.2) for x in [0, 1].
inline float det_gamma_22(float x) {
    if (x <= 0.0f) return 0.0f;
    if (x >= 1.0f) return 1.0f;
    constexpr float kInvGamma = 1.0f / 2.2f;
    return det_exp2f(det_log2f(x) * kInvGamma);
}

// Exact IEEE-754 power-of-2 float constructor: 2^e for e in [-126, 127].
inline float exp2_i8(int8_t e) {
    const uint32_t bits = static_cast<uint32_t>(static_cast<int32_t>(e) + 127) << 23u;
    float f = 1.0f;
    std::memcpy(&f, &bits, sizeof(f));
    return f;
}

// Exact sign-bit XOR for deferred-division Moller-Trumbore (matches SIMD vxorps bit-for-bit).
inline float xor_sign_f32(float val, uint32_t sign_bit) {
    uint32_t b = 0u;
    std::memcpy(&b, &val, sizeof(b));
    b ^= sign_bit;
    float out = 0.0f;
    std::memcpy(&out, &b, sizeof(out));
    return out;
}

inline uint32_t sign_bit_f32(float val) {
    uint32_t b = 0u;
    std::memcpy(&b, &val, sizeof(b));
    return b & 0x80000000u;
}

} // namespace zapt
