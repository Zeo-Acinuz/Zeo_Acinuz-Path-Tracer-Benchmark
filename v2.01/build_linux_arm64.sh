#!/bin/sh
set -eu

# ==============================================================================
#  Zeo_Acinuz Path Tracer Benchmark V2.01 - Universal Linux ARM64 Build
#  Target: All 64-bit ARM Linux systems (Graviton3/4, NVIDIA Grace, Ampere Altra,
#          Raspberry Pi 5, ARM64 Linux laptops/SBCs, Alpine/BusyBox)
#  Runtime ISA dispatch: Scalar -> NEON (baseline armv8-a) -> SVE (HWCAP_SVE)
#
#  Supports both native ARM64 Linux hosts and cross-compilation from x86-64
#  hosts (auto-detects aarch64-linux-musl-g++, aarch64-linux-gnu-g++, or zig).
#
#  Usage:
#    ./build_linux_arm64.sh            Portable glibc build (-static-libstdc++)
#    ./build_linux_arm64.sh --static   Zero-dependency static build
#                                      (uses aarch64-linux-musl-g++, musl-g++,
#                                       zig c++, or static g++/aarch64-g++)
#    ./build_linux_arm64.sh --werror   Treat compiler warnings as errors
#    ./build_linux_arm64.sh clean      Remove build_linux_arm64/ directory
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
            sed -n '4,19p' "$0"
            exit 0
            ;;
        *)
            echo "[WARN] Ignoring unrecognized option: $arg"
            ;;
    esac
done

if [ "$CLEAN" -eq 1 ]; then
    rm -rf build_linux_arm64
    echo "[CLEAN] Removed build_linux_arm64/ directory."
    exit 0
fi

HOST_ARCH="$(uname -m)"
IS_ARM64_HOST=0
case "$HOST_ARCH" in
    aarch64|arm64) IS_ARM64_HOST=1 ;;
esac

# Resolve compiler command safely (strict POSIX, handles whitespace CXX)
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

if [ "$CUSTOM_CXX" -eq 1 ]; then
    if ! command -v "$CXX_BIN" >/dev/null 2>&1; then
        echo "[ERROR] Specified CXX compiler '${CXX_BIN}' not found in PATH."
        exit 1
    fi
elif [ "$STATIC_MUSL" -eq 1 ]; then
    if command -v aarch64-linux-musl-g++ >/dev/null 2>&1; then
        CXX_BIN="aarch64-linux-musl-g++"
    elif [ "$IS_ARM64_HOST" -eq 1 ] && command -v musl-g++ >/dev/null 2>&1; then
        CXX_BIN="musl-g++"
    elif command -v zig >/dev/null 2>&1; then
        CXX_BIN="zig"
        CXX_EXTRA="c++ -target aarch64-linux-musl"
    elif [ "$IS_ARM64_HOST" -eq 1 ] && command -v g++ >/dev/null 2>&1 && [ -f "$(g++ -print-file-name=libc.a 2>/dev/null || true)" ]; then
        CXX_BIN="g++"
    elif [ "$IS_ARM64_HOST" -eq 0 ] && command -v aarch64-linux-gnu-g++ >/dev/null 2>&1 && [ -f "$(aarch64-linux-gnu-g++ -print-file-name=libc.a 2>/dev/null || true)" ]; then
        CXX_BIN="aarch64-linux-gnu-g++"
    else
        if [ "$IS_ARM64_HOST" -eq 1 ]; then
            echo "[ERROR] --static requested, but no ARM64 static toolchain (aarch64-linux-musl-g++, musl-g++, zig, or g++ with libc.a) was found."
            echo "        Install Zig, musl-g++, or libc6-dev, or run without --static."
        else
            echo "[ERROR] --static cross-build on host '${HOST_ARCH}' requires aarch64-linux-musl-g++, zig, or aarch64-linux-gnu-g++ with libc.a."
            echo "        Install Zig (recommended) or an aarch64 cross-toolchain, or set CXX=..."
        fi
        exit 1
    fi
else
    if [ "$IS_ARM64_HOST" -eq 1 ]; then
        if command -v g++ >/dev/null 2>&1; then
            CXX_BIN="g++"
        elif command -v clang++ >/dev/null 2>&1; then
            CXX_BIN="clang++"
        else
            echo "[ERROR] No C++20 compiler found (install g++ or clang++)."
            exit 1
        fi
    else
        if command -v aarch64-linux-gnu-g++ >/dev/null 2>&1; then
            CXX_BIN="aarch64-linux-gnu-g++"
        elif command -v aarch64-linux-musl-g++ >/dev/null 2>&1; then
            CXX_BIN="aarch64-linux-musl-g++"
        elif command -v zig >/dev/null 2>&1; then
            CXX_BIN="zig"
            CXX_EXTRA="c++ -target aarch64-linux-gnu"
        else
            echo "[ERROR] Host architecture is '${HOST_ARCH}' (not ARM64) and no aarch64 cross-compiler was found."
            echo "        Install g++-aarch64-linux-gnu or Zig, or pass CXX='clang++ --target=aarch64-linux-gnu ...'."
            exit 1
        fi
    fi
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
    echo "[ERROR] Failed to execute compiler '${CXX_BIN} ${CXX_EXTRA}'."
    exit 1
fi

IS_CLANG=0
if printf '%s\n' "$CXX_VER" | grep -qiE "clang|zig"; then
    IS_CLANG=1
fi

# Guard against accidentally invoking a non-ARM64 compiler on a non-ARM64 host
if [ "$IS_ARM64_HOST" -eq 0 ]; then
    HAS_ARM64_TARGET=0
    case "$CXX_EXTRA" in
        *aarch64*|*arm64*) HAS_ARM64_TARGET=1 ;;
    esac
    if [ "$HAS_ARM64_TARGET" -eq 0 ]; then
        DUMP_M="$(run_cxx -dumpmachine 2>/dev/null || true)"
        case "$DUMP_M" in
            aarch64*|arm64*) HAS_ARM64_TARGET=1 ;;
        esac
        if [ -n "$DUMP_M" ] && [ "$HAS_ARM64_TARGET" -eq 0 ]; then
            echo "[ERROR] Selected compiler '${CXX_BIN}' targets '${DUMP_M}', not ARM64 (aarch64)."
            echo "        Pass an ARM64 cross-compiler via CXX=aarch64-linux-gnu-g++ or install Zig."
            exit 1
        fi
    fi
fi

if [ "$STATIC_MUSL" -eq 1 ]; then
    OUT_DIR="build_linux_arm64/static"
    OBJ_DIR="build_linux_arm64/obj_static"
    OUT_BIN="build_linux_arm64/zapt_v20_linux_arm64_static"
else
    OUT_DIR="build_linux_arm64"
    OBJ_DIR="build_linux_arm64/obj"
    OUT_BIN="build_linux_arm64/zapt_v20_linux_arm64"
fi
mkdir -p "$OUT_DIR" "$OBJ_DIR"

WARN_FLAGS="-Wall -Wextra"
if [ "$WERROR" -eq 1 ]; then
    WARN_FLAGS="-Wall -Wextra -Werror"
fi

echo "Compiler : ${CXX_BIN} ${CXX_EXTRA} (host=${HOST_ARCH}, clang=${IS_CLANG}, static_musl=${STATIC_MUSL})"
echo "[1/4] Compiling isolated ARM64 NEON kernel (baseline armv8-a, no-FMA, no-LTO)..."
# shellcheck disable=SC2086
run_cxx -march=armv8-a -std=c++20 -O3 -ffp-contract=off -fno-fast-math -fno-lto $WARN_FLAGS -Isrc \
    -c src/isa/isa_neon.cpp -o "${OBJ_DIR}/isa_neon.o"

echo "[2/4] Compiling isolated ARM64 SVE kernel (universal VLA armv8-a+sve, no-FMA, no-LTO)..."
# shellcheck disable=SC2086
run_cxx -march=armv8-a+sve -std=c++20 -O3 -ffp-contract=off -fno-fast-math -fno-lto $WARN_FLAGS -Isrc \
    -c src/isa/isa_sve.cpp -o "${OBJ_DIR}/isa_sve.o"

echo "[3/4] Compiling Core + Guard + Scalar + Main (Linux ARM64)..."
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
OBJ_LIST="${OBJ_DIR}/isa_neon.o ${OBJ_DIR}/isa_sve.o"
for f in $SRCS; do
    base="$(basename "$f" .cpp)"
    obj="${OBJ_DIR}/${base}.o"
    # shellcheck disable=SC2086
    run_cxx -march=armv8-a -std=c++20 -O3 -ffp-contract=off -fno-fast-math -fno-lto $WARN_FLAGS \
        -pthread -Isrc -DZAPT_ENABLE_NEON -DZAPT_ENABLE_SVE -c "$f" -o "$obj"
    OBJ_LIST="${OBJ_LIST} ${obj}"
done

LINK_FLAGS="-fno-lto -pthread"
if [ "$STATIC_MUSL" -eq 1 ]; then
    LINK_FLAGS="${LINK_FLAGS} -static -Wl,-z,stack-size=2097152"
else
    if [ "$IS_CLANG" -eq 0 ]; then
        LINK_FLAGS="${LINK_FLAGS} -static-libstdc++ -static-libgcc"
    else
        LINK_FLAGS="${LINK_FLAGS} -static-libstdc++"
    fi
fi

echo "[4/4] Linking ${OUT_BIN}..."
# shellcheck disable=SC2086
run_cxx $LINK_FLAGS $OBJ_LIST -o "$OUT_BIN"

if [ "$STATIC_MUSL" -eq 1 ]; then
    STRIP_BIN=""
    if command -v aarch64-linux-musl-strip >/dev/null 2>&1; then
        STRIP_BIN="aarch64-linux-musl-strip"
    elif command -v aarch64-linux-gnu-strip >/dev/null 2>&1; then
        STRIP_BIN="aarch64-linux-gnu-strip"
    elif command -v llvm-strip >/dev/null 2>&1; then
        STRIP_BIN="llvm-strip"
    elif [ "$IS_ARM64_HOST" -eq 1 ] && command -v strip >/dev/null 2>&1; then
        STRIP_BIN="strip"
    fi
    if [ -n "$STRIP_BIN" ]; then
        "$STRIP_BIN" --strip-unneeded "$OUT_BIN" || true
    fi
fi

echo "[OK] Build succeeded: ${OUT_BIN}"
if command -v sha256sum >/dev/null 2>&1; then
    sha256sum "$OUT_BIN"
fi
echo "Launch interactive menu: ./${OUT_BIN}"
echo "Run parity gate        : ./${OUT_BIN} --cli --preset classic --verify-isa"
