#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-only
# Prints what every thread of a running program is doing: where_stuck.sh NAME.exe
name=$1; script=$(mktemp)
printf 'set pagination off\nthread apply all bt 24\ndetach\nquit\n' >"$script"
pid=$(MSYS_NO_PATHCONV=1 tasklist /FI "IMAGENAME eq $name" /FO CSV /NH | tr -d '"\r' | awk -F, 'NR==1{print $2}')
/c/Qt/Tools/mingw1310_64/bin/gdb.exe -batch -p "$pid" -x "$(cygpath -m "$script" | sed 's/ /\\ /g')" 2>&1
rm -f "$script"
