#!/usr/bin/env bash
set -euo pipefail

# ==============================================================================
#  Zeo_Acinuz Path Tracer Benchmark V2.0 - Universal macOS Apple Silicon Build
#  Target: All Apple Silicon Macs (M1, M2, M3, M4, M5+ arm64)
#  Runtime ISA dispatch: Scalar -> NEON (AdvSIMD)
# ==============================================================================

cd "$(dirname "$0")"

CXX="${CXX:-clang++}"
mkdir -p build_macos_arm64/obj

COMMON="-arch arm64 -std=c++20 -O3 -ffp-contract=off -fno-fast-math -fno-lto -Wall -pthread -Isrc -DZAPT_ENABLE_NEON"
SIMD_NEON="-arch arm64 -std=c++20 -O3 -ffp-contract=off -fno-fast-math -fno-lto -Wall -Isrc"

echo "[1/3] Compiling isolated ARM64 NEON kernel (Apple Silicon, no-FMA, no-LTO)..."
"$CXX" $SIMD_NEON -c src/isa/isa_neon.cpp -o build_macos_arm64/obj/isa_neon.o

echo "[2/3] Compiling Core + Guard + Scalar + Main (macOS arm64)..."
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
OBJS=(build_macos_arm64/obj/isa_neon.o)
for f in "${SRCS[@]}"; do
    base="$(basename "$f" .cpp)"
    obj="build_macos_arm64/obj/${base}.o"
    "$CXX" $COMMON -c "$f" -o "$obj"
    OBJS+=("$obj")
done

echo "[3/3] Linking build_macos_arm64/zapt_v20_macos_arm64..."
"$CXX" -arch arm64 -fno-lto -pthread "${OBJS[@]}" -o build_macos_arm64/zapt_v20_macos_arm64

echo "[OK] Build succeeded: build_macos_arm64/zapt_v20_macos_arm64"
echo "Run parity gate: ./build_macos_arm64/zapt_v20_macos_arm64 --cli --preset classic --verify-isa"
