#!/bin/bash
# Build and run the stand-alone LS060 panel model test (MSYS2 UCRT64 GCC + zlib).
# usage: sim/tests/build_test_panel.sh   (from Git Bash)
set -e
export PATH="${UCRT64_BIN:-/c/msys64/ucrt64/bin}:$PATH"
here="$(cd "$(dirname "$0")" && pwd)"
sim="$here/.."
out="$here/out_panel"
rm -rf "$out"
mkdir -p "$out"
gcc -std=gnu11 -O2 -Wall -Wextra -I"$sim/hal" -I"$sim/models" \
    -o "$here/test_panel.exe" "$here/test_panel.c" "$sim/models/panel_ls060.c" -lz
"$here/test_panel.exe" "$out"
