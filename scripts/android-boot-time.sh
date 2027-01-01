#!/bin/sh
# usage: android-boot-time.sh LABEL [android-run.ps1 options]   Prints boot times, then shuts Android down cleanly.
cd "$(dirname "$0")/.."; label=$1; shift
A=".tools/platform-tools/adb.exe -P 5047"
: > out/cf17/logcat.log; t=$(date +%s%N)
powershell.exe -NoProfile -ExecutionPolicy RemoteSigned -File scripts/android-run.ps1 -Minutes 3 "$@" > out/cf17/run.log 2>&1 &
el() { echo $((($(date +%s%N)-t)/1000000)); }
v=; for i in $(seq 400); do [ -z "$v" ] && tasklist //FI "IMAGENAME eq machine.exe" | grep -q machine.exe && v=$(el); grep -q 'action (sys.boot_completed=1)' out/cf17/logcat.log && break; sleep 0.2; done
b=$(el); k=$(grep -aoE '^\[ *[0-9.]+\].*init: init second stage started' out/cf17/serial.log | grep -oE '[0-9]+\.[0-9]+' | head -1)
echo "$label: machine started ${v} ms, boot completed ${b} ms, kernel clock at second stage ${k} s"
$A connect 127.0.0.1:6555 >/dev/null 2>&1; $A -s 127.0.0.1:6555 shell reboot -p >/dev/null 2>&1; $A kill-server; wait
