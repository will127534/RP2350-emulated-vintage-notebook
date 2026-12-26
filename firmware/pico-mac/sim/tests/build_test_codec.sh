#!/usr/bin/env bash
# Build and run the TLV320AIC3100 model unit test with MSYS2 UCRT64 GCC (from Git Bash).
# Output (WAVs, codec_regs.log, sim.log) goes to sim/tests/out_codec/.
set -euo pipefail
export PATH="${UCRT64_BIN:-/c/msys64/ucrt64/bin}:$PATH"
here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
cd "$here"
gcc -std=gnu11 -O2 -Wall -Wextra -o test_codec.exe test_codec.c ../models/codec_aic3100.c -lm
./test_codec.exe out_codec
