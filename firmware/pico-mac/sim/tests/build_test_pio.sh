#!/bin/sh
# Build and run the standalone PIO/DMA emulator test (Git Bash on Windows, MSYS2 UCRT64 GCC).
# Usage: sim/tests/build_test_pio.sh            (from anywhere)
set -e
HERE="$(cd "$(dirname "$0")" && pwd)"
SIM="$(cd "$HERE/.." && pwd)"
SDK_REGS="${SDK_REGS:-${PICO_SDK_PATH:?set PICO_SDK_PATH to the Pico SDK}/src/rp2350/hardware_regs/include}"
# Only the UCRT64 toolchain goes on PATH (never /c/msys64/usr/bin: its cygwin DLL clashes with Git Bash).
UCRT="${UCRT64_BIN:-/c/msys64/ucrt64/bin}"
case ":$PATH:" in
*:"$UCRT":*) ;;
*) PATH="$UCRT:$PATH" ;;
esac
export PATH
OUT="${OUT:-$HERE/out}"
mkdir -p "$OUT"
gcc -std=gnu11 -O2 -Wall -Wextra \
    -I "$SIM/include" -I "$SIM/hal" -I "$HERE/gen" -I "$SDK_REGS" -DPICO_RP2350A=0 \
    -o "$OUT/test_pio.exe" \
    "$HERE/test_pio.c" "$SIM/hal/sim_pio.c" "$SIM/hal/sim_dma.c"
"$OUT/test_pio.exe"
