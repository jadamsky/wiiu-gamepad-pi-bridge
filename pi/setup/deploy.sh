#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-only
# Copies the project to the Pi and runs install.sh there. Needs local.env (see local.env.example) and the
# upstream code (see docs/VENDOR.md). From Git Bash, Linux or macOS:
#   pi/setup/deploy.sh [step]        the steps are listed in install.sh
set -euo pipefail
cd "$(dirname "$0")/../.."
[ ! -f local.env ] || . ./local.env
host=${PI_HOST:?copy local.env.example to local.env and fill it in}
tar -cz --exclude=build --exclude=__pycache__ --exclude=.git pi/{ap,padbridge,setup,systemd} \
    vendor/drc-wifi-drivers/tools vendor/drc/drchost vendor/drc/third_party/drc-hostap |
    ssh "$host" 'rm -rf padbridge-src && mkdir padbridge-src && tar -xz -C padbridge-src'
ssh "$host" "sudo PC='${PC:-}' bash padbridge-src/pi/setup/install.sh ${1:-}"
