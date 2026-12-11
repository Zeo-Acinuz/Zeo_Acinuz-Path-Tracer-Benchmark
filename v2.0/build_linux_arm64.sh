#!/usr/bin/env bash
set -euo pipefail

# ==============================================================================
#  Zeo_Acinuz Path Tracer Benchmark V2.0 - Universal Linux ARM64 Build
#  Target: All 64-bit ARM Linux systems (Graviton3/4, NVIDIA Grace, Ampere Altra,
#          Raspberry Pi 5, ARM64 Linux laptops/SBCs)
#  Runtime ISA dispatch: Scalar -> NEON (baseline armv8-a) -> SVE (HWCAP_SVE)
# ==============================================================================

cd "$(dirname "$0")"

CXX="${CXX:-g++}"
mkdir -p build_linux_arm64/obj

COMMON="-march=armv8-a -std=c++20 -O3 -ffp-contract=off -fno-fast-math -fno-lto -Wall -pthread -Isrc -DZAPT_ENABLE_NEON -DZAPT_ENABLE_SVE"
SIMD_NEON="-march=armv8-a -std=c++20 -O3 -ffp-contract=off -fno-fast-math -fno-lto -Wall -Isrc"
SIMD_SVE="-march=armv8-a+sve -std=c++20 -O3 -ffp-contract=off -fno-fast-math -fno-lto -Wall -Isrc"

echo "[1/4] Compiling isolated ARM64 NEON kernel (baseline armv8-a, no-FMA, no-LTO)..."
"$CXX" $SIMD_NEON -c src/isa/isa_neon.cpp -o build_linux_arm64/obj/isa_neon.o

echo "[2/4] Compiling isolated ARM64 SVE kernel (universal VLA armv8-a+sve, no-FMA, no-LTO)..."
"$CXX" $SIMD_SVE -c src/isa/isa_sve.cpp -o build_linux_arm64/obj/isa_sve.o

echo "[3/4] Compiling Core + Guard + Scalar + Main (Linux ARM64)..."
SRCS=(
    src/core/scene_generator.cpp
    src/core/bvh_builder.cpp
    src/core/bvh_wide.cpp
    src/core/shader_bsdf.cpp
    src/core/cpu_topology.cpp
    src/core/bench_config.cpp
    src/core/thread_scheduler.cpp
    src/core/io_export.cpp
    src/guard/verify_guard.cpp
    src/guard/verify_parity.cpp
    src/isa/isa_scalar.cpp
    src/main.cpp
)
OBJS=(build_linux_arm64/obj/isa_neon.o build_linux_arm64/obj/isa_sve.o)
for f in "${SRCS[@]}"; do
    base="$(basename "$f" .cpp)"
    obj="build_linux_arm64/obj/${base}.o"
    "$CXX" $COMMON -c "$f" -o "$obj"
    OBJS+=("$obj")
done

echo "[4/4] Linking build_linux_arm64/zapt_v20_linux_arm64..."
"$CXX" -fno-lto -pthread "${OBJS[@]}" -o build_linux_arm64/zapt_v20_linux_arm64

echo "[OK] Build succeeded: build_linux_arm64/zapt_v20_linux_arm64"
echo "Run parity gate: ./build_linux_arm64/zapt_v20_linux_arm64 --cli --preset classic --verify-isa"
