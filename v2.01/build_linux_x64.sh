#!/usr/bin/env bash
set -euo pipefail

# ==============================================================================
#  Zeo_Acinuz Path Tracer Benchmark V2.01 - Universal Linux x86-64 Build
#  Target: All 64-bit x86-64 Linux distros (Ubuntu/Lubuntu, Debian, Fedora,
#          Arch, Alpine, SteamOS, RHEL/Rocky, WSL2, headless servers)
#  Runtime ISA dispatch: Scalar -> SSE4.2 -> AVX2 -> AVX-512 (F/DQ/CD/BW/VL)
#
#  Usage:
#    ./build_linux_x64.sh              Portable glibc build (-static-libstdc++)
#    ./build_linux_x64.sh --static     Zero-dependency static musl build
#                                      (uses musl-g++ or zig c++ automatically)
#    ./build_linux_x64.sh --werror     Treat compiler warnings as errors
#    ./build_linux_x64.sh clean        Remove build_linux_x64/ directory
# ==============================================================================

cd "$(dirname "$0")"

STATIC_MUSL=0
WERROR=0
CLEAN=0

for arg in "$@"; do
    case "$arg" in
        --static) STATIC_MUSL=1 ;;
        --werror) WERROR=1 ;;
        clean|--clean) CLEAN=1 ;;
        -h|--help)
            sed -n '4,16p' "$0"
            exit 0
            ;;
        *)
            echo "[WARN] Ignoring unrecognized option: $arg"
            ;;
    esac
done

if [[ "$CLEAN" -eq 1 ]]; then
    rm -rf build_linux_x64
    echo "[CLEAN] Removed build_linux_x64/ directory."
    exit 0
fi

CXX_CMD=()
if [[ -n "${CXX:-}" ]]; then
    if [[ -x "$CXX" ]]; then
        CXX_CMD=("$CXX")
    else
        read -r -a CXX_CMD <<< "$CXX"
    fi
elif [[ "$STATIC_MUSL" -eq 1 ]]; then
    if command -v musl-g++ >/dev/null 2>&1; then
        CXX_CMD=(musl-g++)
    elif command -v x86_64-linux-musl-g++ >/dev/null 2>&1; then
        CXX_CMD=(x86_64-linux-musl-g++)
    elif command -v zig >/dev/null 2>&1; then
        CXX_CMD=(zig c++ -target x86_64-linux-musl)
    elif command -v g++ >/dev/null 2>&1 && [[ -f "$(g++ -print-file-name=libc.a 2>/dev/null)" ]]; then
        CXX_CMD=(g++)
    else
        echo "[ERROR] --static requested, but no static toolchain (musl-g++, zig, or g++ with libc.a) was found."
        echo "        Install Zig, musl-g++, or glibc-static/libc6-dev, or run without --static."
        exit 1
    fi
else
    if command -v g++ >/dev/null 2>&1; then
        CXX_CMD=(g++)
    elif command -v clang++ >/dev/null 2>&1; then
        CXX_CMD=(clang++)
    else
        echo "[ERROR] No C++20 compiler found (install g++ or clang++)."
        exit 1
    fi
fi

IS_CLANG=0
if "${CXX_CMD[@]}" --version 2>&1 | grep -qiE "clang|zig"; then
    IS_CLANG=1
fi

if [[ "$STATIC_MUSL" -eq 1 ]]; then
    OUT_DIR="build_linux_x64/static"
    OBJ_DIR="build_linux_x64/obj_static"
    OUT_BIN="build_linux_x64/zapt_v20_linux_x64_static"
else
    OUT_DIR="build_linux_x64"
    OBJ_DIR="build_linux_x64/obj"
    OUT_BIN="build_linux_x64/zapt_v20_linux_x64"
fi
mkdir -p "$OUT_DIR" "$OBJ_DIR"

WARN_FLAGS=(-Wall -Wextra)
if [[ "$WERROR" -eq 1 ]]; then
    WARN_FLAGS+=(-Werror)
fi

AVX512_EXTRA=()
if [[ "$IS_CLANG" -eq 0 ]]; then
    # Suppress GCC 12 avx512fintrin.h _mm512_undefined_ps() false-positive (GCC PR105593)
    AVX512_EXTRA+=(-Wno-maybe-uninitialized)
fi

COMMON_FLAGS=(
    -march=x86-64 -std=c++20 -O3
    -ffp-contract=off -fno-fast-math -fno-lto
    "${WARN_FLAGS[@]}" -pthread -Isrc -DZAPT_ENABLE_X86_SIMD
)
SIMD_BASE=(
    -march=x86-64 -std=c++20 -O3
    -ffp-contract=off -fno-fast-math -fno-lto
    "${WARN_FLAGS[@]}" -Isrc
)

echo "Compiler : ${CXX_CMD[*]} (clang=${IS_CLANG}, static_musl=${STATIC_MUSL})"
echo "[1/5] Compiling isolated x86-64 SSE4.2 kernel (no-AVX, no-FMA, no-LTO)..."
"${CXX_CMD[@]}" "${SIMD_BASE[@]}" -msse4.2 -c src/isa/isa_sse42.cpp -o "${OBJ_DIR}/isa_sse42.o"

echo "[2/5] Compiling isolated x86-64 AVX2 kernel (no-FMA, no-LTO)..."
"${CXX_CMD[@]}" "${SIMD_BASE[@]}" -mavx2 -mno-fma -c src/isa/isa_avx2.cpp -o "${OBJ_DIR}/isa_avx2.o"

echo "[3/5] Compiling isolated x86-64 AVX-512 kernel (F/DQ/CD/BW/VL, no-FMA, no-LTO)..."
"${CXX_CMD[@]}" "${SIMD_BASE[@]}" -mavx512f -mavx512dq -mavx512cd -mavx512bw -mavx512vl -mno-fma \
    "${AVX512_EXTRA[@]}" -c src/isa/isa_avx512.cpp -o "${OBJ_DIR}/isa_avx512.o"

echo "[4/5] Compiling Core + Guard + Scalar + Main (baseline -march=x86-64)..."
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
OBJS=("${OBJ_DIR}/isa_sse42.o" "${OBJ_DIR}/isa_avx2.o" "${OBJ_DIR}/isa_avx512.o")
for f in "${SRCS[@]}"; do
    base="$(basename "$f" .cpp)"
    obj="${OBJ_DIR}/${base}.o"
    "${CXX_CMD[@]}" "${COMMON_FLAGS[@]}" -c "$f" -o "$obj"
    OBJS+=("$obj")
done

LINK_FLAGS=(-fno-lto -pthread)
if [[ "$STATIC_MUSL" -eq 1 ]]; then
    LINK_FLAGS+=(-static -Wl,-z,stack-size=2097152)
else
    if [[ "$IS_CLANG" -eq 0 ]]; then
        LINK_FLAGS+=(-static-libstdc++ -static-libgcc)
    else
        LINK_FLAGS+=(-static-libstdc++)
    fi
fi

echo "[5/5] Linking ${OUT_BIN}..."
"${CXX_CMD[@]}" "${LINK_FLAGS[@]}" "${OBJS[@]}" -o "$OUT_BIN"

if [[ "$STATIC_MUSL" -eq 1 ]] && command -v strip >/dev/null 2>&1; then
    strip --strip-unneeded "$OUT_BIN" || true
fi

echo "[OK] Build succeeded: ${OUT_BIN}"
if command -v sha256sum >/dev/null 2>&1; then
    sha256sum "$OUT_BIN"
fi
echo "Launch interactive menu: ./${OUT_BIN}"
echo "Run parity gate        : ./${OUT_BIN} --cli --preset classic --verify-isa"
