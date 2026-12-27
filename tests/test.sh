#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-only
# Builds padbridge and runs every test, on Ubuntu/WSL or on the Pi. From Windows:
#   wsl bash tests/test.sh STREAM.drh [test names...]
# STREAM.drh comes from make_stream.py. Takes about 30 seconds.
set -euo pipefail
here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
stream="$(realpath "$1")"; shift
work="${PADBRIDGE_WORK:-$HOME/.cache/padbridge-test}"   # /mnt/c is slow and has odd permissions
mkdir -p "$work"
rsync -a --delete --exclude build "$here/../pi/padbridge/" "$work/padbridge/" --exclude __pycache__
rsync -a --delete --exclude __pycache__ --exclude encoder "$here/" "$work/tests/"
make -s -C "$work/padbridge" -j"$(nproc)" build/padbridge build/tsf_test
"$work/padbridge/build/tsf_test"
cd "$work/tests"
status=0
python3 run_tests.py "$work/padbridge/build/padbridge" "$stream" "$@" 2>&1 | tee "$work/results.txt" || status=$?
video="$(sed -n 's/^ok .*video at //p' "$work/results.txt")"
if [ -n "$video" ]; then cp "$video" "$work/received.h264"; fi
for log in /tmp/padbridge-*/log; do { grep -h PC_VIDEO_STATS "$log" || true; } | tail -1; done > "$work/bridge-stats.txt"
rm -rf /tmp/padbridge-*/
exit "$status"
