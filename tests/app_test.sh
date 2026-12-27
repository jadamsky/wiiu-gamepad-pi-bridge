#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-only
# The real PC app -> padbridge -> a fake GamePad, all on this Windows PC. From Git Bash:
#   tests/app_test.sh [seconds] [sound|drop=CHANCE|quiet [drop=CHANCE]]
# "quiet" streams the app's moving test picture and shows nothing on this PC. Without it,
# it shows a small plain red window and streams only that; checks that nothing else was in the picture.
# With "sound" it also plays a very quiet 440 Hz tone, which the GamePad must get as tone_hz 440; the app sends every
# sound this PC makes, and the fake GamePad only measures it.
# Run tests/test.sh once before, to build padbridge.
set -euo pipefail
cd "$(dirname "$0")/.."
seconds=${1:-15}
audio=--no-audio
drop=
quiet=
for option in "${@:2}"; do case $option in sound) audio= ;; drop=*) drop=$option ;; quiet) quiet=1 ;; esac; done
out=$(mktemp -d)
trap 'kill $(jobs -p) 2>/dev/null || true; rm -rf "$out"' EXIT
MSYS_NO_PATHCONV=1 wsl.exe -d Ubuntu --cd "$(cygpath -w "$PWD")" -- bash tests/app_rig.sh $((seconds + 5)) $([ -n "$quiet" ] || echo record) $drop >"$out/rig" 2>&1 &
rig=$!
for _ in $(seq 100); do grep -q ^tcp: "$out/rig" && break; sleep 0.1; done
port=$(grep -m1 ^tcp: "$out/rig" | tr -d '\r')
[ -n "$quiet" ] || ffplay -loglevel error -window_title padbridge-test -noborder -left 40 -top 40 \
    -f lavfi -i "color=red:s=864x480:r=60[a];color=0xb00000:s=60x60:r=60[b];[a][b]overlay=x=mod(n*7\,800):y=200" -t $((seconds + 6)) &
[ -n "$audio" ] || ffplay -loglevel error -nodisp -autoexit -f lavfi -i "sine=440:r=48000:d=$seconds,volume=0.05" &
TOFFEE_PACING_PROFILE=1 pc/toffee/dist/toffee-cli.exe stream --port "$port" $([ -n "$quiet" ] && echo --test-scene || echo --window padbridge-test) \
    $audio --seconds "$seconds" 2>&1 | tail -4
wait $rig || true
cat "$out/rig"
[ -z "$quiet" ] || { python tests/app_report.py; exit; }
video="//wsl.localhost/Ubuntu/home/$(MSYS_NO_PATHCONV=1 wsl.exe -d Ubuntu -- whoami | tr -d '\r')/.cache/padbridge-test/app.h264"
# Average colours of some received pictures: first the standby picture, then the red window
ffmpeg -v error -i "$video" -fps_mode passthrough -vf "select=eq(n\,30)+between(n\,550\,950)*not(mod(n\,50)),crop=600:400,scale=1:1" -f rawvideo -pix_fmt rgb24 - |
    od -An -tu1 -w3 -v | uniq -c
rm -f "$video"
python tests/app_report.py
