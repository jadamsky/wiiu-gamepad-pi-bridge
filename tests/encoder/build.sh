#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-only
# Builds bench.exe (encoder timing) and pad_check.exe (virtual Xbox controller) into pc/toffee/build/quick.
# From Git Bash, after the app itself was built.
set -euo pipefail
cd "$(dirname "$0")/../../pc/toffee"
export PATH=/c/Qt/Tools/mingw1310_64/bin:$PATH
out=build/quick; mkdir -p "$out"
{ grep -E 'constexpr .* Video(Qp|Preset) =' src/stream/stream_state.h; sed -n '/^class PictureSizeControl/,/^};/p' src/stream/stream_state.h; } >"$out/picture_size.h"
g++ -std=c++20 -O2 -static -Isrc -I"$out" ../../tests/encoder/bench.cpp -o "$out/bench.exe" -lwinmm &
g++ -std=c++17 -O2 -static -Ithird_party/ViGEmClient/include ../../tests/encoder/pad_check.cpp -o "$out/pad_check.exe" \
    build/pc/libvigemclient.a -lsetupapi -lxinput1_4 &
wait -n; wait -n
