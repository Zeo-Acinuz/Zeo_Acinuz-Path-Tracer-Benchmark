# Contributing to Zeo_Acinuz Path Tracer Benchmark

Contributions, hardware validation logs, and vendor-neutral optimizations are welcome!

## Rules for Code Changes

1. **Zero-Byte Parity Is Mandatory:** Any optimization to `isa_sse42.cpp`, `isa_avx2.cpp`, or `isa_avx512.cpp` must produce the exact same `Frame SHA-256` as the Scalar baseline (`--cli --verify-isa`).
2. **Strict ISA Isolation:**
   * `isa_sse42.cpp` must contain zero VEX/AVX/AVX2/AVX-512 instructions.
   * `isa_avx2.cpp` must contain zero AVX-512 instructions.
   * All traversal and shading translation units must preserve `#pragma fp_contract(off)`.
3. **Vendor-Neutral Design:** Do not hardcode CPU vendor strings or model-specific shortcuts. Keep scheduling and SIMD paths fair across all symmetric and hybrid x86-64 CPUs.
4. **Zero External Dependencies:** Keep both editions buildable with standard MSVC x64 C++20 and built-in Windows SDK libraries only.
5. **Keep Standard & Extreme Separated:** General engine changes belong in `standard-v1.21/` first before being frozen into a versioned `xtreme-v1.21x/` release.
