#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-only
# Gets the projects this one is built on, at the exact versions it was made with. From Git Bash, Linux or macOS:
#   ./get-upstream.sh [pi] [pc] [reference]     nothing = pi and pc
# pi: what the Raspberry Pi needs. pc: Toffee with our changes. reference: unchanged Toffee and Vanilla, to read.
set -euo pipefail
cd "$(dirname "$0")"

get() { # address, folder, commit
    if [ -d "$2" ]; then echo "$2 is already there"; return 1; fi
    git clone -q "https://github.com/$1" "$2"
    # Line endings as they are: the patches and the Pi's scripts depend on them
    git -C "$2" -c advice.detachedHead=false -c core.autocrlf=false checkout -q "$3"
    echo "$2 is ready"
}
export GIT_CONFIG_COUNT=1 GIT_CONFIG_KEY_0=core.autocrlf GIT_CONFIG_VALUE_0=false

toffee=c40fd9112cec1b5f525030b926c1054ae809d975
for part in ${@:-pi pc}; do
    case $part in
        pi)
            get ben4shot/drc vendor/drc aa62c886a3adfc3fa740479cfb610bdf0ac7f48e || true
            get ben4shot/drc-wifi-drivers vendor/drc-wifi-drivers 85d7e214b3605bc1b8a14c40674a55f38fad741d || true ;;
        pc)
            if get Gavwalsh15/toffee_wiiu pc/toffee $toffee; then
                git -C pc/toffee submodule --quiet update --init third_party/drc-x264 third_party/ViGEmClient
                git -C pc/toffee checkout -q -b padbridge
                git -C pc/toffee apply --whitespace=nowarn ../padbridge.patch
                echo "pc/toffee has our changes"
            fi ;;
        reference)
            get Gavwalsh15/toffee_wiiu vendor/toffee $toffee || true
            get vanilla-wiiu/vanilla vendor/vanilla 9f205694e2f940278ae335adb370c8b660aa7195 || true ;;
        *) sed -n '3,5p' "$0"; exit 2 ;;
    esac
done
