#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-only
# Turns a Raspberry Pi 4 with Raspberry Pi OS Lite (64-bit) into the GamePad bridge. Run on the Pi:
#   sudo PC=ADDRESS bash install.sh [check|packages|driver|firmware|hostapd|bridge|services|status|undo]
# PC is the address of the gaming PC, needed the first time. Without a step: every step in order. Each can be repeated.
#
# No packaged file is changed. The patched driver and firmware go into the kernel's override folders
# (/lib/modules/<version>/updates and /lib/firmware/updates), so 'undo' only has to delete them.
set -euo pipefail
export PATH=/usr/sbin:/sbin:$PATH LC_ALL=C

here=$(cd "$(dirname "$0")/.." && pwd)          # pi/
vendor=$here/../vendor
build=/var/cache/padbridge
library=/usr/local/lib/padbridge
kernel=$(uname -r)
series=$(cut -d. -f1,2 <<<"$kernel")
modules=/lib/modules/$kernel/updates/padbridge
firmware=/lib/firmware/updates/brcm
# The driver source for the image we use, in case the package list has moved on to a newer kernel
source_version=1:6.12.75-1+rpt1
source_url=https://archive.raspberrypi.com/debian/pool/main/l/linux/linux-source-6.12_6.12.75-1+rpt1_all.deb
source_sha=ee21968f7dcfa3692fc28b7d59a3ff1ba735b0af3fbc0b18fbda50c183cffd4f
firmware_sha=d608f866582519c0a28d86db43040f4f1b98dd1d153e72e9752586546b4a36c3  # Cypress 7.45.265
pc=${PC:-$(sed -n 's/^PC=//p' /etc/padbridge.conf 2>/dev/null || true)}

say() { printf '\n== %s\n' "$*"; }
die() { printf 'STOP: %s\n' "$*" >&2; exit 1; }

# Names under which the driver may ask for the firmware, if the file behind them is the known version.
firmware_names() {
    local file
    for file in /lib/firmware/brcm/brcmfmac43455-sdio*.bin; do
        [ -e "$file" ] && [ "$(sha256sum <"$file" | cut -d' ' -f1)" = "$firmware_sha" ] && basename "$file"
    done
    return 0
}

check() {
    say "Checking this Pi"
    [ "$series" = 6.12 ] || die "the Wi-Fi patches are for kernel 6.12, but this is $kernel. Use the image from 2026-04-21"
    grep -q "Raspberry Pi 4" /proc/device-tree/model || die "this is not a Raspberry Pi 4"
    [ "$(dpkg --print-architecture)" = arm64 ] || die "this is not the 64-bit system"
    [ -n "$(firmware_names)" ] || die "the Wi-Fi firmware is not version 7.45.265, the only one the patch knows"
    [ -n "$(ls -A /sys/class/net/wlan0/phy80211 2>/dev/null)" ] || echo "note: wlan0 is not there right now"
    need_pc
    # The GamePad only knows this network, so the wired one has to be another
    ! ip -o -4 address show dev "$(lan_device)" | grep -q 'inet 192\.168\.1\.' ||
        die "your network uses 192.168.1.x, which the GamePad needs for itself. Give your router another range"
    echo "kernel $kernel, firmware ok, PC $pc through $(lan_device)"
}

need_pc() {
    [ -n "$pc" ] || die "which PC may connect? Start this with PC=ADDRESS"
    ip -o route get "$pc" >/dev/null || die "no route to the PC at $pc"
}

lan_device() { ip -o route get "$pc" | sed -n 's/.* dev \([^ ]*\).*/\1/p'; }

# The installed packages that must keep their version
held_packages() {
    dpkg-query -W -f '${db:Status-Status} ${Package}\n' 'linux-image-*' 'linux-headers-*' firmware-brcm80211 |
        sed -n 's/^installed //p'
}

packages() {
    say "Freezing the kernel and Wi-Fi firmware versions, then installing build tools"
    local version source
    held_packages | xargs apt-mark hold >/dev/null
    version=$(dpkg-query -W -f '${Version}' "linux-image-$kernel") || die "the running kernel is not from a package"
    apt-get update -q
    apt-get install -yq --no-install-recommends "linux-headers-$kernel" build-essential pkg-config \
        libnl-3-dev libnl-genl-3-dev iw rfkill python3 xz-utils curl
    [ -d "/lib/modules/$kernel/build" ] || die "the kernel headers are missing"
    if ! apt-get install -yq --no-install-recommends "linux-source-$series=$version"; then
        [ "$version" = "$source_version" ] || die "no driver source for the running kernel $version"
        source=$build/linux-source.deb
        mkdir -p "$build"
        curl -sSfL -o "$source" "$source_url"
        echo "$source_sha  $source" | sha256sum -c --quiet || die "the driver source is damaged"
        apt-get install -yq --no-install-recommends "$source"
    fi
    held_packages | xargs apt-mark hold
}

driver() {
    say "Building the patched Wi-Fi driver for $kernel"
    local source=$build/driver
    rm -rf "$source" && mkdir -p "$source"
    tar -xf "/usr/src/linux-source-$series.tar.xz" --strip-components=6 -C "$source" \
        "linux-source-$series/drivers/net/wireless/broadcom/brcm80211"
    PYTHONDONTWRITEBYTECODE=1 PYTHONPATH=$vendor/drc-wifi-drivers/tools python3 -c '
import sys
from pathlib import Path
from patch_brcmfmac import apply_all_driver_patches
folder = Path(sys.argv[1])
apply_all_driver_patches(folder)
for name, text in (("cfg80211.c", "NINTENDO_OUI"), ("core.h", "tsf_lock"), ("core.c", "dev_attr_tsf")):
    assert text in (folder / name).read_text(errors="replace"), f"{name} was not patched"
' "$source/brcmfmac"
    make -C "/lib/modules/$kernel/build" M="$source" modules -j4 >"$build/driver.log" 2>&1 ||
        { tail -20 "$build/driver.log"; die "the driver did not build; see $build/driver.log"; }
    rm -rf "$modules" && mkdir -p "$modules"
    # All of them: they share data structures that the patch changes.
    find "$source" -name '*.ko' -exec install -m 644 -t "$modules" {} +
    [ -f "$modules/brcmfmac.ko" ] && [ -f "$modules/brcmfmac-wcc.ko" ] || die "the driver build is incomplete"
    depmod "$kernel"
    [ "$(realpath "$(modinfo -n brcmfmac)")" = "$(realpath "$modules/brcmfmac.ko")" ] || die "the kernel still prefers its own driver"
}

firmware() {
    say "Patching the Wi-Fi firmware"
    local names name
    names=$(firmware_names)
    [ -n "$names" ] || die "the Wi-Fi firmware is not version 7.45.265, the only one the patch knows"
    mkdir -p "$firmware"
    for name in $names; do
        PYTHONDONTWRITEBYTECODE=1 PYTHONPATH=$vendor/drc-wifi-drivers/tools python3 -c '
import sys
from pathlib import Path
from patch_firmware import apply_all_patches, load_and_verify_firmware
Path(sys.argv[2]).write_bytes(apply_all_patches(load_and_verify_firmware(Path(sys.argv[1]))))
' "/lib/firmware/brcm/$name" "$firmware/$name"
    done
    ls -l "$firmware"
    reload
}

reload() {
    say "Restarting Wi-Fi"
    systemctl stop padbridge-ap.service 2>/dev/null || true
    modprobe -r brcmfmac_wcc brcmfmac_cyw brcmfmac_bca brcmfmac brcmutil 2>/dev/null || true
    if grep -q '^brcmfmac ' /proc/modules; then die "the old Wi-Fi driver is still in use; reboot and check with 'status'"; fi
    modprobe brcmfmac
    for _ in $(seq 50); do [ -e /sys/class/net/wlan0 ] && break; sleep 0.2; done
    [ -e /sys/class/net/wlan0 ] || { dmesg | grep -i brcmfmac | tail -5; die "wlan0 did not come back"; }
    systemctl is-enabled -q padbridge-ap.service 2>/dev/null && systemctl start --no-block padbridge-ap.service || true
}

hostapd() {
    say "Building the access point program with the Wii U's changes"
    rm -rf "$build/hostap" && mkdir -p "$build"
    cp -r "$vendor/drc/third_party/drc-hostap" "$build/hostap"
    python3 "$vendor/drc/drchost/patch_hostap_drc.py" --hostap-dir "$build/hostap" >/dev/null
    make -C "$build/hostap/hostapd" -j4 hostapd >"$build/hostapd.log" 2>&1 ||
        { grep -m5 -E "error|undefined" "$build/hostapd.log"; die "hostapd did not build; see $build/hostapd.log"; }
    install -D -m 755 "$build/hostap/hostapd/hostapd" "$library/hostapd"
}

bridge() {
    say "Building padbridge"
    rm -rf "$build/padbridge" && mkdir -p "$build"
    cp -r "$here/padbridge" "$build/padbridge"
    rm -rf "$build/padbridge/build"
    make -s -C "$build/padbridge" -j4 build/padbridge build/tsf_test
    make -s -C "$build/padbridge" test install
}

services() {
    say "Installing the services"
    need_pc
    install -D -m 755 "$here/ap/padap.py" "$library/padap.py"
    printf '#!/bin/sh\nexec sudo %s/padap.py pair "$@"\n' "$library" >/usr/local/bin/padbridge-pair
    chmod 755 /usr/local/bin/padbridge-pair
    id padbridge >/dev/null 2>&1 || useradd --system --no-create-home --shell /usr/sbin/nologin padbridge
    if [ ! -f /etc/padbridge.conf ]; then
        sed -e "s/^PC=.*/PC=$pc/" -e "s/^LAN=.*/LAN=$(lan_device)/" "$here/setup/padbridge.conf" >/etc/padbridge.conf
    fi
    if [ -d /etc/NetworkManager/conf.d ]; then
        printf '# The GamePad bridge owns this radio.\n[keyfile]\nunmanaged-devices=interface-name:wlan0\n' \
            >/etc/NetworkManager/conf.d/90-padbridge.conf
        systemctl reload NetworkManager
        # Raspberry Pi OS keeps Wi-Fi off until it is set up, and would switch ours off at every start.
        nmcli radio wifi on
    fi
    install -m 644 -t /etc/systemd/system "$here"/systemd/*.service "$here"/systemd/*.path
    systemctl daemon-reload
    systemctl enable padbridge.service padbridge-ap.service padbridge-pair.path
    systemctl restart padbridge.service padbridge-pair.path
    systemctl restart --no-block padbridge-ap.service
}

status() {
    say "Status"
    echo "driver:   $(modinfo -n brcmfmac)"
    echo "clock:    $([ -e /sys/class/net/wlan0/tsf ] && echo readable || echo 'NOT there: the original driver is running')"
    echo "firmware: $(ls "$firmware" 2>/dev/null | tr '\n' ' ')"
    dmesg 2>/dev/null | grep -o 'brcmfmac.*Firmware: .*' | tail -1 || true
    echo "frozen:   $(apt-mark showhold | tr '\n' ' ')"
    [ -x "$library/padap.py" ] && "$library/padap.py" status
    systemctl --no-pager --lines=0 status padbridge.service padbridge-ap.service padbridge-pair.path 2>/dev/null |
        grep -E '^(●|○|×|\*)|Active:' || true
}

undo() {
    say "Putting everything back"
    systemctl disable --now padbridge.service padbridge-ap.service padbridge-pair.path 2>/dev/null || true
    rm -f /etc/systemd/system/padbridge{,-ap,-pair}.service /etc/systemd/system/padbridge-pair.path
    rm -f /etc/NetworkManager/conf.d/90-padbridge.conf /usr/local/bin/padbridge /usr/local/bin/padbridge-pair
    rm -rf "$library" "$build" /lib/modules/*/updates/padbridge "$firmware"
    systemctl daemon-reload
    systemctl reload NetworkManager 2>/dev/null || true
    depmod "$kernel"
    held_packages | xargs apt-mark unhold
    reload
    nmcli radio wifi off 2>/dev/null || true # as it was
    echo "Kept: /etc/padbridge.conf and the pairing in /var/lib/padbridge"
}

[ "$(id -u)" = 0 ] || die "run this with sudo"
case ${1:-all} in
    all) check; packages; driver; hostapd; bridge; firmware; services; status ;;
    check|packages|driver|firmware|hostapd|bridge|services|status|undo) "$1" ;;
    *) sed -n '3,6p' "$0"; exit 2 ;;
esac
