#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-only
# Builds the patched hostapd for this machine, without installing anything, and lets it read padap's
# configuration files. It cannot start an access point here; it only proves that every line is understood.
#   bash tests/hostapd_check.sh       (needs gcc, make, pkg-config and apt)
set -euo pipefail
repo=$(cd "$(dirname "$0")/.." && pwd)
work=~/.cache/padbridge-hostap
mkdir -p "$work/debs" "$work/root"
cd "$work"
if ! ls root/usr/lib/*/pkgconfig/libnl-genl-3.0.pc >/dev/null 2>&1; then
    (cd debs && apt-get download libnl-3-dev libnl-genl-3-dev 2>&1 | tail -1)
    for deb in debs/*.deb; do dpkg -x "$deb" root; done
fi
if [ ! -x src/hostapd/hostapd ]; then
    rm -rf src
    cp -r "$repo/vendor/drc/third_party/drc-hostap" src
    python3 "$repo/vendor/drc/drchost/patch_hostap_drc.py" --hostap-dir src
    # Use the unpacked headers and libraries instead of installed ones.
    sed -i "s|-I/usr/include/libnl3|-I$work/root/usr/include/libnl3|" src/hostapd/.config
    echo "LDFLAGS += -L$(dirname "$(find "$work/root" -name libnl-3.so | head -1)")" >>src/hostapd/.config
    make -C src/hostapd -j"$(nproc)" hostapd >build.log 2>&1 || { grep -m5 -E "error|undefined" build.log; exit 1; }
fi
src/hostapd/hostapd -v 2>&1 | head -1 || true
cd "$repo/pi/ap"
python3 -B - "$work" <<'PY'
import sys, padap
work = sys.argv[1]
net = padap.network("dc:a6:32:01:23:45", [0, 1, 2, 3])
open(f"{work}/credential", "wb").write(padap.credential(net, "ab" * 32))
open(f"{work}/pairing.conf", "w").write(padap.pairing_conf(net, "lo", 36, f"{work}/credential"))
open(f"{work}/normal.conf", "w").write(padap.normal_conf(net["ssid"], "ab" * 32, "lo", 36))
open(f"{work}/bad.conf", "w").write(padap.normal_conf(net["ssid"], "ab" * 32, "lo", 36) + "no_such_setting=1\n")
PY
cd "$work"
for name in pairing normal bad; do
    timeout 5 src/hostapd/hostapd -dd "$name.conf" >"$name.log" 2>&1 || true
    errors=$(grep -E "^Line [0-9]+|errors? found|Invalid|Failed to (read|parse)" "$name.log" || true)
    echo "$name: ${errors:-every setting understood}"
done
