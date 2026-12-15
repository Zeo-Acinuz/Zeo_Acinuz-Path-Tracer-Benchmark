#!/usr/bin/env bash
set -euo pipefail

# ==============================================================================
#  Zeo_Acinuz Path Tracer Benchmark V2.01 - Master 12-Gate POSIX Validator
#  Supports: Linux x86-64 (4-ISA), Linux ARM64 (Scalar/NEON/SVE),
#            and macOS Apple Silicon (Scalar/NEON).
#
#  Gates:
#    Gate  1 : CLI Help (--help & -h) & Binary Identity
#    Gate  2 : Cross-ISA 0-Byte Parity (CLASSIC-1080P, Golden SHA) + --isa check
#    Gate  3 : Soft-Start/Stop Ramp Parity (--ramp-ms 0/160/320 + --ramp alias)
#    Gate  4 : Bucket Sweep (auto, 8..256 SHA-locked) + D1 & D3 Cache Checks
#    Gate  5 : Strict-LCD Detail Ladder Cross-ISA Parity (D1..D4 @ 1080p 1spp)
#    Gate  6 : Resolution Ladder (1080p..32K, 2048x1152, odd 1921x1081 ISA) &
#              Full Bounce Ladder (1b, 6b, 8b, 10b, 16b)
#    Gate  7 : Topology & Manual Pinning Matrix (All, 1C/SMT, 1C/1T, No-SMT,
#              --cores/--threads, --pin-cores, range/dedup, --pin-threads, SHA-locked)
#    Gate  8 : 5s Persistent Zero-Spike Soak (--duration & --loop alias) +
#              Deep JSON Field & 24-bit BMP ("BM" magic + exact size) Verification
#    Gate  9 : Comprehensive Negative CLI Rejection Suite (24 invalid commands)
#    Gate 10 : Full Interactive Menu Walkthrough (all submenus 6/7/8/o/r/h/9/0)
#              + Built-In C++ Validator (--self-test-quick)
#    Gate 11 : Interactive Parity Sweep (Menu Option 4) + Read-Only Dir Fallback
#    Gate 12 : Official Locked XTREME-4K (4K 512spp D2 8b) [skipped w/ --quick]
#
#  Usage:
#    tools/validate_linux_v20.sh [--bin <path>] [--quick] [--no-32k] [--no-heavy]
# ==============================================================================

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
if [[ -f "${SCRIPT_DIR}/zapt_v20_linux_x64" || -f "${SCRIPT_DIR}/zapt_v20_linux_arm64" || -f "${SCRIPT_DIR}/zapt_v20_macos_arm64" ]]; then
    TOOLS_DIR="$SCRIPT_DIR"
    REPO_DIR="$SCRIPT_DIR"
else
    TOOLS_DIR="$SCRIPT_DIR"
    REPO_DIR="$(cd "${SCRIPT_DIR}/.." && pwd)"
fi
cd "$REPO_DIR"

BIN=""
QUICK=0
NO32K=0
NOHEAVY=0

while [[ $# -gt 0 ]]; do
    case "$1" in
        --bin)
            shift
            if [[ $# -eq 0 ]]; then
                echo "[ERROR] --bin requires a path argument."
                exit 1
            fi
            BIN="$1"
            ;;
        --quick)    QUICK=1 ;;
        --no-32k)   NO32K=1 ;;
        --no-heavy) NOHEAVY=1 ;;
        -h|--help)
            sed -n '4,29p' "$0"
            exit 0
            ;;
        *)
            echo "[WARN] Ignoring unrecognized option: $1"
            ;;
    esac
    shift
done

OS_NAME="$(uname -s)"
ARCH="$(uname -m)"
if [[ -z "$BIN" ]]; then
    if [[ "$OS_NAME" == "Darwin" ]]; then
        if [[ -x "./zapt_v20_macos_arm64" ]]; then
            BIN="./zapt_v20_macos_arm64"
        elif [[ -x "build_macos_arm64/zapt_v20_macos_arm64" ]]; then
            BIN="build_macos_arm64/zapt_v20_macos_arm64"
        else
            echo "[ERROR] No macOS ARM64 binary found. Run ./build_macos_arm64.sh first."
            exit 1
        fi
    elif [[ "$ARCH" == "x86_64" || "$ARCH" == "amd64" ]]; then
        if [[ -x "./zapt_v20_linux_x64" ]]; then
            BIN="./zapt_v20_linux_x64"
        elif [[ -x "build_linux_x64/zapt_v20_linux_x64" ]]; then
            BIN="build_linux_x64/zapt_v20_linux_x64"
        elif [[ -x "build_linux_x64/zapt_v20_linux_x64_static" ]]; then
            BIN="build_linux_x64/zapt_v20_linux_x64_static"
        else
            echo "[ERROR] No Linux x86-64 binary found. Run ./build_linux_x64.sh first."
            exit 1
        fi
    elif [[ "$ARCH" == "aarch64" || "$ARCH" == "arm64" ]]; then
        if [[ -x "./zapt_v20_linux_arm64" ]]; then
            BIN="./zapt_v20_linux_arm64"
        elif [[ -x "build_linux_arm64/zapt_v20_linux_arm64" ]]; then
            BIN="build_linux_arm64/zapt_v20_linux_arm64"
        elif [[ -x "build_linux_arm64/zapt_v20_linux_arm64_static" ]]; then
            BIN="build_linux_arm64/zapt_v20_linux_arm64_static"
        else
            echo "[ERROR] No Linux ARM64 binary found. Run ./build_linux_arm64.sh first."
            exit 1
        fi
    else
        echo "[ERROR] Unsupported host ${OS_NAME}/${ARCH}. Pass --bin <path> explicitly."
        exit 1
    fi
fi

if [[ ! -x "$BIN" ]]; then
    echo "[ERROR] Binary not executable or not found: ${BIN}"
    exit 1
fi

MEM_MB=0
if [[ "$OS_NAME" == "Darwin" ]] && command -v sysctl >/dev/null 2>&1; then
    MEM_BYTES="$(sysctl -n hw.memsize 2>/dev/null || echo 0)"
    MEM_MB=$(( MEM_BYTES / 1048576 ))
elif [[ -r /proc/meminfo ]]; then
    MEM_KB="$(awk '/^MemTotal:/ {print $2; exit}' /proc/meminfo || echo 0)"
    MEM_MB=$(( MEM_KB / 1024 ))
fi
if [[ "$MEM_MB" -gt 0 && "$MEM_MB" -lt 3072 ]]; then
    if [[ "$NO32K" -eq 0 ]]; then
        echo "[INFO] Detected ${MEM_MB} MB RAM (<3 GB): auto-enabling --no-32k to avoid OOM."
        NO32K=1
    fi
    if [[ "$NOHEAVY" -eq 0 ]]; then
        echo "[INFO] Detected ${MEM_MB} MB RAM (<3 GB): auto-skipping D4 (4.48M tris) in Gate 5."
        NOHEAVY=1
    fi
fi

LOG="${TOOLS_DIR}/v20_linux_validation_log.txt"
SUMMARY="${TOOLS_DIR}/v20_linux_summary.txt"
STEP_TMP="${TOOLS_DIR}/_v20_linux_step.tmp"
RO_TMP_DIR=""
cleanup() {
    rm -f "$STEP_TMP"
    if [[ -n "$RO_TMP_DIR" && -d "$RO_TMP_DIR" ]]; then
        chmod 755 "$RO_TMP_DIR" 2>/dev/null || true
        rm -rf "$RO_TMP_DIR" 2>/dev/null || true
    fi
}
trap cleanup EXIT

{
    echo "========================================================================"
    echo " Zeo_Acinuz Path Tracer Benchmark V2.01 - Master 12-Gate Validation"
    echo " OS/Arch: ${OS_NAME} / ${ARCH}"
    echo " Binary : ${BIN}"
    echo " RAM MB : ${MEM_MB}"
    echo "========================================================================"
} > "$LOG"

echo "========================================================================"
echo " Zeo_Acinuz Path Tracer Benchmark V2.01 - Master 12-Gate Validation"
echo " Host   : ${OS_NAME}/${ARCH} | Binary: ${BIN}"
echo " Log    : ${LOG}"
echo "========================================================================"

run_ok() {
    echo ">>> $*" >> "$LOG"
    if ! "$@" > "$STEP_TMP" 2>&1; then
        cat "$STEP_TMP" >> "$LOG"
        echo "[FAIL] Command failed: $*"
        tail -n 30 "$STEP_TMP"
        exit 1
    fi
    cat "$STEP_TMP" >> "$LOG"
}

run_vm_official() {
    echo ">>> $*" >> "$LOG"
    local rc=0
    "$@" > "$STEP_TMP" 2>&1 || rc=$?
    cat "$STEP_TMP" >> "$LOG"
    if [[ "$IS_GUEST_VM" -eq 1 ]]; then
        if [[ "$rc" -ne 0 && "$rc" -ne 1 ]]; then
            echo "[FAIL] Guest VM official command exited with unexpected code ${rc}: $*"
            tail -n 30 "$STEP_TMP"
            exit 1
        fi
    else
        if [[ "$rc" -ne 0 ]]; then
            echo "[FAIL] Command failed (exit ${rc}): $*"
            tail -n 30 "$STEP_TMP"
            exit 1
        fi
    fi
}

grab_sha() {
    awk '/^FRAME_SHA256[[:space:]]*:/ {print $3; exit}' "$STEP_TMP"
}

neg_test() {
    echo "      [NEG-TEST] $*" >> "$LOG"
    if "$BIN" "$@" >> "$LOG" 2>&1; then
        echo "[FAIL] Expected non-zero exit for invalid CLI args: $*"
        exit 1
    fi
    echo "      [NEG-OK] Rejected as expected: $*" >> "$LOG"
}

check_bmp_valid() {
    local bmp_file="$1"
    local expected_sz="$2"
    if [[ ! -s "$bmp_file" ]]; then
        echo "[FAIL] BMP missing or empty: ${bmp_file}"
        exit 1
    fi
    local sz
    sz="$(wc -c < "$bmp_file" | tr -d ' ')"
    if [[ "$sz" -ne "$expected_sz" ]]; then
        echo "[FAIL] Unexpected BMP size (${sz} bytes, expected ${expected_sz}) for ${bmp_file}"
        exit 1
    fi
    local magic
    magic="$(dd if="$bmp_file" bs=2 count=1 2>/dev/null || true)"
    if [[ "$magic" != "BM" ]]; then
        echo "[FAIL] Invalid BMP magic header ('${magic}', expected 'BM') in ${bmp_file}"
        exit 1
    fi
}

check_json_valid() {
    local json_file="$1"
    local expected_sha="$2"
    local is_official="${3:-0}"
    if [[ ! -s "$json_file" ]]; then
        echo "[FAIL] JSON missing or empty: ${json_file}"
        exit 1
    fi
    if [[ "$is_official" -eq 1 && "$IS_GUEST_VM" -eq 1 ]]; then
        if ! grep -Fq '"valid_score": false' "$json_file"; then
            echo "[FAIL] Guest VM Official JSON expected '"valid_score": false' in ${json_file}"
            exit 1
        fi
        if ! grep -Fq '"official_status": "INVALID RUN (REJECTED)"' "$json_file"; then
            echo "[FAIL] Guest VM Official JSON expected INVALID RUN (REJECTED) status in ${json_file}"
            exit 1
        fi
        if ! grep -Fq 'GUEST VM DETECTED' "$json_file"; then
            echo "[FAIL] Guest VM Official JSON missing GUEST VM DETECTED reason in ${json_file}"
            exit 1
        fi
    else
        if ! grep -Fq '"valid_score": true' "$json_file"; then
            echo "[FAIL] JSON missing expected field '"valid_score": true' in ${json_file}"
            exit 1
        fi
    fi
    for token in \
        '"geom_hash_ok": true' \
        '"tiles_complete_ok": true' \
        '"sentinel_ok": true' \
        '63c85c40ff78d8fbcaef60031a402e3a6a602502c70ad3b50c109b6b8fc210ec' \
        '"spot_verify_ok": true' \
        '"sha_mismatches": 0'; do
        if ! grep -Fq "$token" "$json_file"; then
            echo "[FAIL] JSON missing expected field '${token}' in ${json_file}"
            exit 1
        fi
    done
    if [[ -n "$expected_sha" ]] && ! grep -Fq "$expected_sha" "$json_file"; then
        echo "[FAIL] JSON missing expected frame SHA '${expected_sha}' in ${json_file}"
        exit 1
    fi
}

# ==============================================================================
# Gate 1: CLI Help (--help & -h) & Binary Identity
# ==============================================================================
echo "[Gate  1/12] CLI Help (--help & -h) & Binary Identity..."
run_ok "$BIN" --help
SYS_CPU="$(sed -n 's/^CPU  : //p' "$STEP_TMP" | head -n 1)"
SYS_TOPO="$(sed -n 's/^Topo : //p' "$STEP_TMP" | head -n 1)"
SYS_GUARD="$(sed -n 's/^Guard: //p' "$STEP_TMP" | head -n 1)"
SYS_ISA="$(sed -n 's/^ISA  : //p' "$STEP_TMP" | head -n 1)"
SYS_EXE_SHA="$(sed -n 's/^EXE  : SHA-256 //p' "$STEP_TMP" | head -n 1)"
IS_GUEST_VM=0
if [[ "$SYS_GUARD" == *"GUEST VM"* ]]; then IS_GUEST_VM=1; fi
run_ok "$BIN" -h
if ! grep -Fq "Official Locked Presets" "$STEP_TMP"; then
    echo "[FAIL] Gate 1: -h help output missing expected usage text!"
    exit 1
fi

# ==============================================================================
# Gate 2: Cross-ISA 0-Byte Parity (CLASSIC-1080P) + Explicit --isa scalar/auto
# ==============================================================================
echo "[Gate  2/12] Cross-ISA 0-Byte Parity (CLASSIC-1080P) & --isa scalar/auto..."
run_ok "$BIN" --cli --preset classic --verify-isa
CANONICAL_CLASSIC="5e341cbdd52efdbfb39b552038ca001548af0e91e7bb04c8c64a9e8947a85191"
if ! grep -Fq "$CANONICAL_CLASSIC" "$STEP_TMP" || ! grep -Fq "0xa13a711672c510e8" "$STEP_TMP"; then
    echo "[FAIL] Gate 2: Canonical CLASSIC-1080P SHA-256 or D2 GeomHash missing!"
    exit 1
fi
GATE2_TABLE="$(grep -E '^(Scalar|SSE4\.2|AVX2|AVX-512|NEON|SVE)[[:space:]]*\|' "$STEP_TMP" || true)"
GATE2_GEOM="$(sed -n 's/^Geom Hash[[:space:]]*: //p' "$STEP_TMP" | head -n 1)"

run_ok "$BIN" --cli --res 1080p --spp 1 --detail 2 --bounces 6 --isa scalar
ISA_SCALAR_SHA="$(grab_sha)"
run_ok "$BIN" --cli --res 1080p --spp 1 --detail 2 --bounces 6 --isa auto
ISA_AUTO_SHA="$(grab_sha)"
if [[ -z "$ISA_SCALAR_SHA" || "$ISA_SCALAR_SHA" != "$ISA_AUTO_SHA" ]]; then
    echo "[FAIL] Gate 2: --isa scalar (${ISA_SCALAR_SHA}) != --isa auto (${ISA_AUTO_SHA})!"
    exit 1
fi

# ==============================================================================
# Gate 3: Soft-Start/Stop Ramp Parity (--ramp-ms 0/160/320 + --ramp alias)
# ==============================================================================
echo "[Gate  3/12] Soft-Start/Stop Ramp Parity (--ramp-ms 0/160/320 + --ramp)..."
run_ok "$BIN" --cli --preset classic --spp 1 --ramp-ms 0
RAMP0_SHA="$(grab_sha)"
run_ok "$BIN" --cli --preset classic --spp 1 --ramp-ms 160
RAMP160_SHA="$(grab_sha)"
run_ok "$BIN" --cli --preset classic --spp 1 --ramp-ms 320
RAMP320_SHA="$(grab_sha)"
run_ok "$BIN" --cli --preset classic --spp 1 --ramp 80
RAMP80_SHA="$(grab_sha)"
if [[ -z "$RAMP0_SHA" || "$RAMP0_SHA" != "$RAMP160_SHA" || "$RAMP0_SHA" != "$RAMP320_SHA" || "$RAMP0_SHA" != "$RAMP80_SHA" ]]; then
    echo "[FAIL] Gate 3: Ramp SHA mismatch! 0=${RAMP0_SHA} 80=${RAMP80_SHA} 160=${RAMP160_SHA} 320=${RAMP320_SHA}"
    exit 1
fi

# ==============================================================================
# Gate 4: Bucket Sweep (auto, 8..256 SHA-locked) + D1 & D3 Cache Checks
# ==============================================================================
echo "[Gate  4/12] Bucket Sweep (auto, 8..256 SHA-locked) & D1/D3 Cache Checks..."
run_ok "$BIN" --cli --preset classic --spp 1 --bucket auto
BKT_REF_SHA="$(grab_sha)"
if [[ -z "$BKT_REF_SHA" ]]; then
    echo "[FAIL] Gate 4: Failed to capture auto-bucket SHA-256."
    exit 1
fi
for b in 8 16 32 64 128 256; do
    run_ok "$BIN" --cli --preset classic --spp 1 --bucket "$b"
    BKT_SHA="$(grab_sha)"
    if [[ "$BKT_SHA" != "$BKT_REF_SHA" ]]; then
        echo "[FAIL] Gate 4: Bucket ${b} SHA mismatch (${BKT_SHA} vs ${BKT_REF_SHA})!"
        exit 1
    fi
done
run_ok "$BIN" --cli --preset classic --spp 1 --detail 1
grep -Fq "0x87a322b2b9a38fe5" "$STEP_TMP" || { echo "[FAIL] Gate 4: D1 GeomHash mismatch!"; exit 1; }
run_ok "$BIN" --cli --preset classic --spp 1 --detail 3
grep -Fq "0x266d04f74562e7ce" "$STEP_TMP" || { echo "[FAIL] Gate 4: D3 GeomHash mismatch!"; exit 1; }

# ==============================================================================
# Gate 5: Strict-LCD Detail Ladder Cross-ISA Parity (D1..D4 @ 1080p 1spp, 6b)
# ==============================================================================
echo "[Gate  5/12] Strict-LCD Detail Ladder Cross-ISA Parity (1080p @ 1spp, 6b)..."
if [[ "$NOHEAVY" -eq 1 ]]; then
    DETAIL_LIST=(1 2 3)
    G5_NOTE="D1..D3"
else
    DETAIL_LIST=(1 2 3 4)
    G5_NOTE="D1..D4"
fi
for d in "${DETAIL_LIST[@]}"; do
    run_ok "$BIN" --cli --res 1080p --spp 1 --detail "$d" --bounces 6 --verify-isa
done

# ==============================================================================
# Gate 6: Resolution Ladder (1080p..32K, 2048x1152, odd 1921x1081 ISA) &
#         Full Bounce Ladder (1b, 6b, 8b, 10b, 16b)
# ==============================================================================
echo "[Gate  6/12] Resolution Ladder (incl. odd 1921x1081 ISA) & Bounces (1..16)..."
RES_LIST=(1080p 2k 4k 8k)
if [[ "$NOHEAVY" -eq 0 ]]; then
    RES_LIST+=(16k)
fi
for r in "${RES_LIST[@]}"; do
    run_ok "$BIN" --cli --res "$r" --spp 1 --detail 2 --bounces 6
done
if [[ "$NO32K" -eq 0 ]]; then
    run_ok "$BIN" --cli --res 32k --spp 1 --detail 2 --bounces 6
fi
run_ok "$BIN" --cli --width 2048 --height 1152 --spp 1 --detail 2 --bounces 6
run_ok "$BIN" --cli --width 1921 --height 1081 --spp 1 --detail 2 --bounces 6 --verify-isa
for bnc in 1 6 8 10 16; do
    run_ok "$BIN" --cli --res 1080p --spp 1 --detail 2 --bounces "$bnc"
done

# ==============================================================================
# Gate 7: Topology & Manual Pinning Matrix (SHA-locked + JSON Pin Exports)
# ==============================================================================
echo "[Gate  7/12] Topology & Manual Pinning Matrix (All, 1C/SMT, 1C/1T, No-SMT, Pin)..."
run_ok "$BIN" --cli --res 1080p --spp 2 --detail 2 --bounces 6 --mode all
ALL_SHA="$(grab_sha)"
run_ok "$BIN" --cli --res 1080p --spp 2 --detail 2 --bounces 6 --mode single-core
SC_SHA="$(grab_sha)"
run_ok "$BIN" --cli --res 1080p --spp 2 --detail 2 --bounces 6 --mode single-thread
ST_SHA="$(grab_sha)"
run_ok "$BIN" --cli --res 1080p --spp 2 --detail 2 --bounces 6 --mode nosmt
NOSMT_SHA="$(grab_sha)"
run_ok "$BIN" --cli --res 1080p --spp 2 --detail 2 --bounces 6 --cores 1 --threads 1
CT11_SHA="$(grab_sha)"
rm -f "${TOOLS_DIR}/pin_core0_linux.json" "${TOOLS_DIR}/pin_thread0_linux.json"
run_ok "$BIN" --cli --res 1080p --spp 2 --detail 2 --bounces 6 --pin-cores 0 --json "${TOOLS_DIR}/pin_core0_linux.json"
PINC_SHA="$(grab_sha)"
run_ok "$BIN" --cli --res 1080p --spp 2 --detail 2 --bounces 6 --pin-cores 0-0,0
PINR_SHA="$(grab_sha)"
run_ok "$BIN" --cli --res 1080p --spp 2 --detail 2 --bounces 6 --pin-threads 0 --json "${TOOLS_DIR}/pin_thread0_linux.json"
PINT_SHA="$(grab_sha)"
if [[ -z "$ALL_SHA" || "$ALL_SHA" != "$SC_SHA" || "$ALL_SHA" != "$ST_SHA" || "$ALL_SHA" != "$NOSMT_SHA" || "$ALL_SHA" != "$CT11_SHA" || "$ALL_SHA" != "$PINC_SHA" || "$ALL_SHA" != "$PINR_SHA" || "$ALL_SHA" != "$PINT_SHA" ]]; then
    echo "[FAIL] Gate 7: Topology/Pinning SHA mismatch!"
    exit 1
fi
check_json_valid "${TOOLS_DIR}/pin_core0_linux.json" "$ALL_SHA"
check_json_valid "${TOOLS_DIR}/pin_thread0_linux.json" "$ALL_SHA"

# ==============================================================================
# Gate 8: 5s Persistent Zero-Spike Soak (--duration & --loop) + Deep JSON/BMP
# ==============================================================================
echo "[Gate  8/12] 5s Persistent Soak (--duration & --loop) + Deep JSON/BMP Checks..."
rm -f "${TOOLS_DIR}/soak_5s_linux.json" "${TOOLS_DIR}/classic_1080p_d2_linux.bmp"
run_ok "$BIN" --cli --res 1080p --spp 2 --detail 2 --bounces 6 --duration 5 \
    --json "${TOOLS_DIR}/soak_5s_linux.json" --bmp "${TOOLS_DIR}/classic_1080p_d2_linux.bmp"
SOAK_SHA="$(grab_sha)"
if [[ -z "$SOAK_SHA" || "$SOAK_SHA" != "$ALL_SHA" ]]; then
    echo "[FAIL] Gate 8: 5s soak FRAME_SHA256 missing or mismatched (${SOAK_SHA} vs ${ALL_SHA})!"
    exit 1
fi
SOAK_LINE="$(sed -n 's/^SUSTAINED_LOOP[[:space:]]*: //p' "$STEP_TMP" | head -n 1)"
check_json_valid "${TOOLS_DIR}/soak_5s_linux.json" "$SOAK_SHA"
check_bmp_valid "${TOOLS_DIR}/classic_1080p_d2_linux.bmp" 6220854
BMP_SIZE=6220854

# Verify --loop alias (2s soak)
run_ok "$BIN" --cli --res 1080p --spp 1 --detail 1 --bounces 6 --loop 2
if ! grep -Fq "SHA-Diff 0" "$STEP_TMP"; then
    echo "[FAIL] Gate 8: --loop alias soak did not report SHA-Diff 0!"
    exit 1
fi

# ==============================================================================
# Gate 9: Comprehensive Negative CLI Rejection Suite (24 invalid commands)
# ==============================================================================
echo "[Gate  9/12] Negative CLI Rejection Suite (24 invalid commands)..."
neg_test --cli --bucket 12
neg_test --cli --preset invalid_tier
neg_test --cli --isa avx999
neg_test --cli --res 999p
neg_test --cli --width 0
neg_test --cli --height abc
neg_test --cli --mode bogus_mode
neg_test --cli --cores 0
neg_test --cli --threads 0
neg_test --cli --spp 0
neg_test --cli --bounces 17
neg_test --cli --detail 5
neg_test --cli --duration 999999
neg_test --cli --pin-cores abc
neg_test --cli --pin-threads abc
neg_test --cli --pin-cores 999999
neg_test --cli --pin-cores 0 --pin-threads 0
neg_test --cli --ramp-ms 5000
neg_test --cli --ramp-ms abc
neg_test --cli --preset
neg_test --cli --bogus-flag
neg_test --gui
neg_test --gui-selftest
neg_test --gui-selftest-quick

# ==============================================================================
# Gate 10: Exhaustive Interactive Menu Walkthrough + Built-In --self-test-quick
# ==============================================================================
echo "[Gate 10/12] Full Interactive Menu Walkthrough (6/7/8/o/r/h/9/0) & --self-test-quick..."
MENU_JSON="${TOOLS_DIR}/menu_val_linux.json"
MENU_BMP="${TOOLS_DIR}/menu_val_linux.bmp"
rm -f "$MENU_JSON" "$MENU_BMP"

# Exercise: invalid choice -> r reset -> h help -> 6 Topology (3=1T, 6=PinCore0, 0=Back)
# -> 7 ISA/Bucket (b -> 16, 0=Back) -> 8 Workload (1->1080p, 2->1, 3->6, 4->1, 5->0, 6->0, 0=Back)
# -> o Outputs (1->MENU_JSON, 2->MENU_BMP, 0=Back) -> 9 Run Current Config -> 0 Exit
MENU_FLOW="$(printf 'xyz\nr\nh\n6\n3\n6\n0\n0\n7\nb\n16\n0\n8\n1\n1080p\n2\n1\n3\n6\n4\n1\n5\n0\n6\n0\n0\no\n1\n%s\n2\n%s\n0\n9\n0\n' "$MENU_JSON" "$MENU_BMP")"
echo ">>> Interactive full menu flow (zero-arg)" >> "$LOG"
if ! printf '%s' "$MENU_FLOW" | "$BIN" > "$STEP_TMP" 2>&1; then
    cat "$STEP_TMP" >> "$LOG"
    echo "[FAIL] Gate 10: Interactive menu walkthrough returned non-zero!"
    exit 1
fi
cat "$STEP_TMP" >> "$LOG"
for tok in \
    "Unknown selection 'xyz'" \
    "Reset to Official XTREME-4K defaults" \
    "Official Locked Presets" \
    "[Updated: Pin Cores 0]" \
    "[Updated: Bucket = 16x16]" \
    "[Updated: Detail = D1]" \
    "Equivalent CLI:" \
    "FINAL BENCHMARK RESULT" \
    "JSON Export       : OK" \
    "BMP Output        : OK"; do
    if ! grep -Fq "$tok" "$STEP_TMP"; then
        echo "[FAIL] Gate 10: Interactive menu missing expected output '${tok}'!"
        exit 1
    fi
done
MENU_SHA="$(grab_sha)"
if [[ -z "$MENU_SHA" ]]; then
    echo "[FAIL] Gate 10: Failed to parse FRAME_SHA256 from interactive menu run!"
    exit 1
fi
check_json_valid "$MENU_JSON" "$MENU_SHA"
check_bmp_valid "$MENU_BMP" 6220854

# Verify --menu flag clean EOF exit
if ! printf '' | "$BIN" --menu > "$STEP_TMP" 2>&1; then
    echo "[FAIL] Gate 10: --menu EOF exit failed!"
    exit 1
fi

# Verify Built-In C++ Validator (--self-test-quick)
run_ok "$BIN" --self-test-quick
if ! grep -Fq "ALL 10 GATES PASSED (EXIT=0)" "$STEP_TMP"; then
    echo "[FAIL] Gate 10: --self-test-quick did not report ALL 10 GATES PASSED!"
    exit 1
fi

# ==============================================================================
# Gate 11: Interactive Menu Option 4 (Parity Sweep) + Read-Only Dir Fallback
# ==============================================================================
echo "[Gate 11/12] Interactive Menu Option 4 (Parity Sweep) & Read-Only Dir Fallback..."
echo ">>> Interactive Menu Option 4 (Cross-ISA Parity Sweep)" >> "$LOG"
if ! printf '4\n0\n' | "$BIN" > "$STEP_TMP" 2>&1; then
    cat "$STEP_TMP" >> "$LOG"
    echo "[FAIL] Gate 11: Interactive Menu Option 4 failed!"
    exit 1
fi
cat "$STEP_TMP" >> "$LOG"
if ! grep -Fq "CROSS-ISA PARITY : PASS" "$STEP_TMP" || ! grep -Fq "$CANONICAL_CLASSIC" "$STEP_TMP"; then
    echo "[FAIL] Gate 11: Menu Option 4 did not pass canonical CLASSIC-1080P parity!"
    exit 1
fi

# Read-only directory fallback test (verifies Gate 8 temp-dir fallback in non-writable install dirs)
TMP_BASE="${TMPDIR:-/tmp}"
RO_TMP_DIR="$(mktemp -d "${TMP_BASE%/}/zapt_ro_val.XXXXXX")"
cp "$BIN" "${RO_TMP_DIR}/zapt_ro_bin"
chmod 555 "${RO_TMP_DIR}/zapt_ro_bin"
chmod 555 "$RO_TMP_DIR"
if ! (cd "$RO_TMP_DIR" && ./zapt_ro_bin --self-test-quick) > "$STEP_TMP" 2>&1; then
    cat "$STEP_TMP" >> "$LOG"
    echo "[FAIL] Gate 11: Read-only directory --self-test-quick failed!"
    exit 1
fi
cat "$STEP_TMP" >> "$LOG"
if ! grep -Fq "G8:OK" "$STEP_TMP"; then
    echo "[FAIL] Gate 11: Read-only directory test did not pass G8!"
    exit 1
fi
chmod 755 "$RO_TMP_DIR"
rm -rf "$RO_TMP_DIR"
RO_TMP_DIR=""

# ==============================================================================
# Gate 12: Official Locked XTREME-4K (4K 512spp D2 8b) [skipped w/ --quick]
# ==============================================================================
G12_LINE="SKIPPED (--quick)"
if [[ "$QUICK" -eq 1 ]]; then
    echo "[Gate 12/12] Skipped full XTREME-4K (--quick mode)."
else
    echo "[Gate 12/12] Official Locked XTREME-4K (4K 512spp D2 8b, 128KB L2)..."
    rm -f "${TOOLS_DIR}/xtreme4k_d2_linux.json" "${TOOLS_DIR}/xtreme4k_d2_linux.bmp"
    run_vm_official "$BIN" --cli --preset xtreme4k \
        --json "${TOOLS_DIR}/xtreme4k_d2_linux.json" --bmp "${TOOLS_DIR}/xtreme4k_d2_linux.bmp"
    CANONICAL_4K="591f16e3fe12a3c133309fb99f5cf7434554b536a335d56e376847c495616a4a"
    if ! grep -Fq "$CANONICAL_4K" "$STEP_TMP"; then
        echo "[FAIL] Gate 12: Canonical XTREME-4K SHA-256 not found in output!"
        exit 1
    fi
    check_json_valid "${TOOLS_DIR}/xtreme4k_d2_linux.json" "$CANONICAL_4K" 1
    check_bmp_valid "${TOOLS_DIR}/xtreme4k_d2_linux.bmp" 24883254
    X4K_PTS="$(awk '/^SCORE_PTS/ {print $3; exit}' "$STEP_TMP")"
    X4K_MR="$(awk '/^PRIMARY_MRAYS_S/ {print $3; exit}' "$STEP_TMP")"
    X4K_MS="$(awk '/^RENDER_QPC_MS/ {print $3; exit}' "$STEP_TMP")"
    if [[ "$IS_GUEST_VM" -eq 1 ]]; then
        G12_LINE="PASS (VM Guard OK) | ${X4K_MR} MRays/s | ${X4K_MS} ms | SHA 591f16e3..a4a"
    else
        G12_LINE="PASS | ${X4K_PTS} pts | ${X4K_MR} MRays/s | ${X4K_MS} ms | SHA 591f16e3..a4a"
    fi
fi

if command -v sha256sum >/dev/null 2>&1; then
    { echo ""; sha256sum "$BIN"; } >> "$LOG"
elif command -v shasum >/dev/null 2>&1; then
    { echo ""; shasum -a 256 "$BIN"; } >> "$LOG"
fi

# Write compact 1-screen forensic summary card (fits on 480p / 1 phone photo!)
{
    echo "========================================================================"
    echo " ZAPT V2.01 MASTER VALIDATION SUMMARY - ALL 12 GATES PASSED (EXIT=0)"
    echo "========================================================================"
    echo " CPU   : ${SYS_CPU} (${MEM_MB} MB RAM, ${OS_NAME}/${ARCH})"
    echo " Topo  : ${SYS_TOPO}"
    echo " Guard : ${SYS_GUARD}"
    echo " ISA   : ${SYS_ISA}"
    echo " EXE   : ${SYS_EXE_SHA}"
    echo "------------------------------------------------------------------------"
    echo " G1..G4:OK | G5:OK(${G5_NOTE}) | G6..G9(24neg):OK | G10(Menu+Self):OK | G11:OK"
    echo " G12 XTREME-4K: ${G12_LINE}"
    echo "------------------------------------------------------------------------"
    echo " Gate 2 CLASSIC-1080P Parity (Geom ${GATE2_GEOM}, SHA 5e341cbd..a85191):"
    printf '%s\n' "$GATE2_TABLE"
    echo "------------------------------------------------------------------------"
    echo " Gate 8 Soak  : ${SOAK_LINE} | BMP ${BMP_SIZE}B (BM OK)"
    echo " Summary File : ${SUMMARY}"
    echo "========================================================================"
} > "$SUMMARY"

echo ""
cat "$SUMMARY"
