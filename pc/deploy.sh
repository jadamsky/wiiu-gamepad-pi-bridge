#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-only
# Only for building on another computer: copies the built app to the gaming PC over ssh and runs install.ps1
# there. Needs PC_HOST in local.env. From Git Bash:
#   pc/deploy.sh [step]        the steps are listed in install.ps1
set -euo pipefail
cd "$(dirname "$0")"
[ ! -f ../local.env ] || . ../local.env
host=${PC_HOST:?set PC_HOST in local.env, or run pc/install.ps1 on the gaming PC itself}
folder=padbridge-setup
trap 'ssh -q "$host" "Remove-Item -Recurse -Force ./$folder" || true' EXIT
ssh -q "$host" "New-Item -ItemType Directory -Force ./$folder | Out-Null"
files=(install.ps1)
case ${1:-all} in all | app) files+=(toffee/dist/Toffee.exe toffee/dist/toffee-cli.exe) ;; esac
scp -q "${files[@]}" "$host:$folder/"
ssh -q "$host" "powershell -NoProfile -ExecutionPolicy Bypass -File ./$folder/install.ps1 ${1:-all} -Bridge '${PI_ADDRESS:-}'; exit \$LASTEXITCODE" | tr -d '\r'
