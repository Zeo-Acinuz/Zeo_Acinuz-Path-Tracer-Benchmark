# User & CLI Guide

## 1. Graphical Interface (GUI)

Double-click `ZeoAcinuzPathTracer_V121.exe` (Standard) or `ZeoAcinuzPathTracer_V121X.exe` (Extreme) to launch the native Win32 GUI.

### V1.21 (Standard Edition)
* **Resolution Preset:** `1080p` through `32K` (or custom width/height).
* **CPU Topology Mode:** `All-Core`, `Single-Core (SMT)`, `Single-Thread (1T)`, or custom core/thread counts.
* **SIMD ISA Path:** `Auto (Fastest)` or force `AVX-512`, `AVX2`, `SSE4.2`, or `Scalar`.
* **Run Mode:** Single Pass, Sustained 60s, or Sustained 10m thermal soak (checks Frame SHA-256 every pass).
* **Export:** Save rendered 24-bit BMP (`Save BMP...`) or signed JSON (`Export JSON...`).

### V1.21X (Hardened Extreme Edition)
* Compact screenshot-friendly window (`960x620`, min `820x560`) with a live color-coded top verification banner:
  * **Green:** `OFFICIAL [VERIFIED]` (Locked preset + all integrity checks passed)
  * **Amber:** `CUSTOM / DIAGNOSTIC (UNOFFICIAL)` (Computation verified, custom settings used)
  * **Red:** `INVALID RUN` (Failed Sentinel, 64-px Scalar Spot-Verify, Tile Audit, QPC/Tick64 Anti-Skew, VM, or Debugger gate)
* Launches locked to **XTREME-4K** (`3840x2160 @ 256 spp`, Detail 4 `4.48M` tris, 8 bounces).

---

## 2. Command-Line (CLI) Examples

### Standard Edition (`ZeoAcinuzPathTracer_V121.exe`)
```bat
:: Verify all supported ISAs match Scalar bit-for-bit
ZeoAcinuzPathTracer_V121.exe --cli --verify-isa --res 1080p --spp 16 --detail 1

:: Single-Thread (1C/1T), Single-Core (1C/SMT), and No-SMT
ZeoAcinuzPathTracer_V121.exe --cli --mode single-thread --res 1080p --spp 16 --detail 1
ZeoAcinuzPathTracer_V121.exe --cli --mode single-core --res 1080p --spp 16 --detail 1
ZeoAcinuzPathTracer_V121.exe --cli --mode nosmt --res 1080p --spp 16 --detail 1

:: 60-second sustained thermal + SHA stability soak
ZeoAcinuzPathTracer_V121.exe --cli --res 1080p --spp 16 --detail 1 --duration 60
```

### Extreme Edition (`ZeoAcinuzPathTracer_V121X.exe`)
```bat
:: Official Flagship XTREME-4K (4K, 256 spp, Detail 4, 8 bounces)
ZeoAcinuzPathTracer_V121X.exe --cli --preset xtreme4k --mode all --json v121x_4k.json

:: Official Fast / Single-Core XTREME-1080P (1080p, 128 spp, Detail 4, 8 bounces)
ZeoAcinuzPathTracer_V121X.exe --cli --preset xtreme1080p --mode all
ZeoAcinuzPathTracer_V121X.exe --cli --preset xtreme1080p --mode single-thread

:: Official Classic Golden-SHA Verification Check
ZeoAcinuzPathTracer_V121X.exe --cli --preset classic --verify-isa
```

---

## 3. Verifying Downloaded Executables

Open Command Prompt in the download folder and run:

```bat
certutil -hashfile ZeoAcinuzPathTracer_V121.exe SHA256
certutil -hashfile ZeoAcinuzPathTracer_V121X.exe SHA256
```

Compare the 64-character hash against the checksum published on the GitHub Releases page, or compile directly from source with `build.bat`.
