#!/bin/sh
set -eu

# ==============================================================================
#  Zeo_Acinuz Path Tracer Benchmark V2.01 - Universal macOS Apple Silicon Build
#  Target: All Apple Silicon Macs (M1, M2, M3, M4, M5+ arm64)
#  Runtime ISA dispatch: Scalar -> NEON (AdvSIMD)
#
#  Usage:
#    ./build_macos_arm64.sh            Build build_macos_arm64/zapt_v20_macos_arm64
#    ./build_macos_arm64.sh --werror   Treat compiler warnings as errors
#    ./build_macos_arm64.sh clean      Remove build_macos_arm64/ directory
# ==============================================================================

cd "$(dirname "$0")"

WERROR=0
CLEAN=0

for arg in "$@"; do
    case "$arg" in
        --werror) WERROR=1 ;;
        clean|--clean) CLEAN=1 ;;
        -h|--help)
            sed -n '4,13p' "$0"
            exit 0
            ;;
        *)
            echo "[WARN] Ignoring unrecognized option: $arg"
            ;;
    esac
done

if [ "$CLEAN" -eq 1 ]; then
    rm -rf build_macos_arm64
    echo "[CLEAN] Removed build_macos_arm64/ directory."
    exit 0
fi

OS_NAME="$(uname -s)"
CXX_BIN=""
CXX_EXTRA=""
CUSTOM_CXX=0
if [ -n "${CXX:-}" ]; then
    if [ -x "$CXX" ]; then
        CXX_BIN="$CXX"
        CXX_EXTRA=""
        CUSTOM_CXX=1
    else
        # shellcheck disable=SC2086
        set -- $CXX
        if [ $# -gt 0 ]; then
            CXX_BIN="$1"
            shift
            CXX_EXTRA="$*"
            CUSTOM_CXX=1
        fi
    fi
fi

if [ "$OS_NAME" != "Darwin" ] && [ "$CUSTOM_CXX" -eq 0 ]; then
    echo "[ERROR] build_macos_arm64.sh must be run on macOS (detected '${OS_NAME}')."
    echo "        For cross-toolchains, pass CXX=... explicitly."
    exit 1
fi

if [ "$CUSTOM_CXX" -eq 0 ]; then
    CXX_BIN="clang++"
    if [ "$OS_NAME" = "Darwin" ] && command -v xcode-select >/dev/null 2>&1; then
        if ! xcode-select -p >/dev/null 2>&1; then
            echo "[ERROR] Xcode Command Line Tools are not installed (macOS /usr/bin/clang++ is only a stub)."
            echo "        Run: xcode-select --install"
            exit 1
        fi
    fi
fi

if ! command -v "$CXX_BIN" >/dev/null 2>&1; then
    echo "[ERROR] Compiler '${CXX_BIN}' not found. Install Xcode Command Line Tools (xcode-select --install)."
    exit 1
fi

run_cxx() {
    if [ -n "$CXX_EXTRA" ]; then
        # shellcheck disable=SC2086
        "$CXX_BIN" $CXX_EXTRA "$@"
    else
        "$CXX_BIN" "$@"
    fi
}

CXX_VER="$(run_cxx --version 2>&1 || true)"
if [ -z "$CXX_VER" ]; then
    echo "[ERROR] Compiler '${CXX_BIN}' failed to run. Install or repair Xcode Command Line Tools (xcode-select --install)."
    exit 1
fi

# Apple Clang / LLVM Clang accepts -arch arm64; Homebrew GNU GCC rejects -arch and uses -march=armv8-a
ARCH_FLAGS="-arch arm64"
LINK_ARCH_FLAGS="-arch arm64"
if ! printf '%s\n' "$CXX_VER" | grep -qi "clang"; then
    ARCH_FLAGS="-march=armv8-a"
    LINK_ARCH_FLAGS=""
fi

OBJ_DIR="build_macos_arm64/obj"
OUT_BIN="build_macos_arm64/zapt_v20_macos_arm64"
mkdir -p "$OBJ_DIR"

WARN_FLAGS="-Wall -Wextra"
if [ "$WERROR" -eq 1 ]; then
    WARN_FLAGS="-Wall -Wextra -Werror"
fi

echo "Compiler : ${CXX_BIN} ${CXX_EXTRA} (os=${OS_NAME}, arch_flags='${ARCH_FLAGS}')"
echo "[1/3] Compiling isolated ARM64 NEON kernel (Apple Silicon, no-FMA, no-LTO)..."
# shellcheck disable=SC2086
run_cxx $ARCH_FLAGS -std=c++20 -O3 -ffp-contract=off -fno-fast-math -fno-lto $WARN_FLAGS -Isrc \
    -c src/isa/isa_neon.cpp -o "${OBJ_DIR}/isa_neon.o"

echo "[2/3] Compiling Core + Guard + Scalar + Main (macOS arm64)..."
SRCS="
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
"
OBJ_LIST="${OBJ_DIR}/isa_neon.o"
for f in $SRCS; do
    base="$(basename "$f" .cpp)"
    obj="${OBJ_DIR}/${base}.o"
    # shellcheck disable=SC2086
    run_cxx $ARCH_FLAGS -std=c++20 -O3 -ffp-contract=off -fno-fast-math -fno-lto $WARN_FLAGS \
        -pthread -Isrc -DZAPT_ENABLE_NEON -c "$f" -o "$obj"
    OBJ_LIST="${OBJ_LIST} ${obj}"
done

echo "[3/3] Linking ${OUT_BIN}..."
# shellcheck disable=SC2086
run_cxx $LINK_ARCH_FLAGS -fno-lto -pthread $OBJ_LIST -o "$OUT_BIN"

echo "[OK] Build succeeded: ${OUT_BIN}"
if command -v shasum >/dev/null 2>&1; then
    shasum -a 256 "$OUT_BIN"
elif command -v sha256sum >/dev/null 2>&1; then
    sha256sum "$OUT_BIN"
fi
echo "Launch interactive menu: ./${OUT_BIN}"
echo "Built-in 10-gate check : ./${OUT_BIN} --self-test-quick"
echo "Run parity gate        : ./${OUT_BIN} --cli --preset classic --verify-isa"
