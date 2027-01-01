#!/bin/sh
# usage: android-gpu-start.sh [MINUTES]   Starts out/cf17-gpu with the graphics card build in a window and waits for the launcher.
cd "$(dirname "$0")/.."
tasklist | grep -q machine.exe && { echo "a virtual machine is already running"; exit 1; }
sed -i "s/^timeout_s=.*/timeout_s=$((${1:-30}*60))/; s/^window=.*/window=1/" out/cf17-gpu/machine.cfg
: > out/cf17-gpu/logcat.log; t=$(date +%s)
powershell.exe -NoProfile -Command "Start-Process cmd.exe -WorkingDirectory '$(cygpath -w "$PWD")' -WindowStyle Hidden -ArgumentList '/d','/c','start \"\" /b out\app\machine.exe out/cf17-gpu > out\cf17-gpu\stdout-game.log 2> out\cf17-gpu\host-game.log'"
for i in $(seq 200); do grep -q 'action (sys.boot_completed=1)' out/cf17-gpu/logcat.log && break; sleep 0.3; done; echo "boot $(($(date +%s)-t)) s"
A=".tools/platform-tools/adb.exe -P 5047"; for i in $(seq 20); do $A connect 127.0.0.1:6556 >/dev/null 2>&1; $A -s 127.0.0.1:6556 shell true 2>/dev/null && break; $A disconnect >/dev/null 2>&1; sleep 0.5; done
