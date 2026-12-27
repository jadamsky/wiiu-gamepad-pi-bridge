#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-only
# For testing the real PC app without a Raspberry Pi or GamePad: runs padbridge and a fake GamePad in WSL.
#   wsl bash tests/app_rig.sh SECONDS [record] [pad-off=FROM-TO] [bridge-off=FROM-TO] [drop=CHANCE]
# Prints the address for the app, as tcp:ADDRESS. Afterwards prints what the GamePad received.
# Needs padbridge built by test.sh.
set -euo pipefail
work="${PADBRIDGE_WORK:-$HOME/.cache/padbridge-test}"
seconds=$1; shift
pad_options=(); bridge_off=
for option in "$@"; do
    case $option in
        record) pad_options+=(--video "$work/app.h264") ;;
        pad-off=*) pad_options+=(--off "${option#*=}") ;;
        drop=*) pad_options+=(--drop "${option#*=}") ;;
        bridge-off=*) bridge_off=${option#*=} ;;
    esac
done
run=$(mktemp -d)
windows=$(ip route show default | awk '{print $3}')
start_bridge() {
    exec "$work/padbridge/build/padbridge" --allow "$windows" --tsf fake --console 127.0.90.10 --pad 127.0.90.11 \
        --run-dir "$run" 2>>"$run/log"
}
start_bridge &
trap 'kill $(jobs -p) 2>/dev/null || true; rm -rf "$run"' EXIT
echo "tcp:$(hostname -I | awk '{print $1}')"
cd "$work/tests"
python3 fake_pad.py --console 127.0.90.10 --pad 127.0.90.11 --seconds "$seconds" --report "$run/pad.json" "${pad_options[@]}" >/dev/null &
pad=$!
if [ -n "$bridge_off" ]; then
    sleep "${bridge_off%-*}"; kill %1; echo "TEST: bridge stopped" >>"$run/log"
    sleep $((${bridge_off#*-} - ${bridge_off%-*})); start_bridge &
fi
wait $pad
python3 - "$run/pad.json" <<'PY'
import json, sys
r = json.load(open(sys.argv[1]))
print({k: r[k] for k in ("pictures", "idrs", "standby_formats", "formats", "broken", "sequence_gaps", "undecodable", "bad_packets", "idr_requests", "uvc_byte3_nonzero", "inputs", "audio", "audio_gaps", "loudest", "tone_hz", "stamp_error_us") if k in r})
PY
grep -E "^(link|TEST|gamepad: GamePad|video: (GamePad|PC stream|no pic))|STATS" "$run/log" | sed 's/clock_only.*early_avg/... early_avg/; s/submit_max.*//'
