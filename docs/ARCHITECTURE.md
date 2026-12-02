# Technical Architecture

## Monte Carlo Path-Tracing Workload
The benchmark generates a deterministic 3D gallery containing a metallic GGX torus knot, three brushed-metal rings, six refractive glass spheres (Schlick Fresnel reflection/refraction), six fluted stone columns, textured stone floor/back wall, and three emissive area lights. Paths are traced for up to 6 bounces (V1.21) or 8 bounces (V1.21X) with cosine-weighted hemisphere diffuse sampling, GGX specular importance sampling, ACES filmic tone mapping, and deterministic gamma encoding.

| Detail Level | Triangles | BVH2 Nodes | CWBVH8 Tree | Hot Working Set | ColdShade | Cache Behavior |
| :---: | :---: | :---: | :---: | :---: | :---: | :--- |
| **Detail 1** | 203,032 | 206,279 | 1.40 MB | 11.93 MB | 12.39 MB | L3-resident (compute-bound) |
| **Detail 2** | 981,016 | 1,028,383 | 6.84 MB | 57.08 MB | 59.88 MB | Hybrid L3 / DRAM bandwidth |
| **Detail 3** | 2,670,616 | ~2.8M | 18.06 MB | 156.61 MB | 163.0 MB | DRAM streaming |
| **Detail 4 (V1.21X)** | 4,481,048 | 4,822,093 | ~31.2 MB | ~261 MB | ~274 MB | Spills even 192 MB dual 3D V-Cache |

## Acceleration & SIMD Engine
* **3-Axis 12-Bin SAH BVH:** Deterministically built in `scene_bvh.cpp` with leaf-cost termination (`<= 4` tris/leaf).
* **16-Bit Compressed Wide BVH (`CWBVH4` / `CWBVH8`):** Exact IEEE-754 power-of-2 step exponents (`2^e`) with 65,535-level conservative child AABB quantization. `QBvh8Node` = 128 bytes (2 cache lines); `TriBlock8` = 320 bytes (5 cache lines); `ColdShade` = 64 bytes (1 cache line).
* **Deferred-Division Moller-Trumbore:** Skips floating-point vector division on ~85% of triangle misses using sign-bit XOR comparisons (`vxorps`).
* **AVX-512 Path (`isa_avx512.cpp`):** Native 16-ray 512-bit ZMM packets with a 11-op signed shared-origin slab test and 2-lane ZMM dual-ray silhouette fast path on Bounce 0, paired with a lean 32-register EVEX register-descent kernel on secondary bounces.
* **Deterministic Math (`det_math.h`):** Self-contained IEEE-754 float32 `det_sincos`, `det_log2f`, `det_exp2f`, and `det_gamma_22` eliminate OS/CRT runtime ISA dispatch differences across CPUs.

## Threading & Integrity Verification
* **Spiral-Out Tile Queue:** Front-loads heavy hero geometry while all threads are active and leaves light border tiles for the end to prevent tail stalls on hybrid CPUs.
* **Private Tile Buffers:** Each worker renders into an L1-resident scratchpad and flushes scanlines once per bucket to avoid false sharing.
* **V1.21X Guards (`verify_guard.cpp`):** Single-shot Win32 QPC timer + `GetTickCount64()` / `RDTSC` anti-skew check, per-tile completion audit, hardcoded 4-ISA Golden Sentinel, post-render 64-pixel independent Scalar Spot-Verify, VBS-safe bare-metal / Guest VM check (`CPUID 0x40000003 EBX[12]`), debugger check, and executable SHA-256 self-hashing.
