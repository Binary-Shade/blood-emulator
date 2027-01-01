#!/bin/sh
# usage: android-game-fps.sh CPUS LABEL [WIDTHxHEIGHT]   Boots headless, starts Subway Surfers, measures without touching it, shuts down.
cd "$(dirname "$0")/.."; export MSYS_NO_PATHCONV=1
P=com.kiloo.subwaysurf; A=".tools/platform-tools/adb.exe -P 5047"; S="$A -s 127.0.0.1:6555"; O=out/games/$2; : > out/cf17/logcat.log
powershell.exe -NoProfile -ExecutionPolicy RemoteSigned -File scripts/android-run.ps1 -Minutes 4 -Headless -Cpus $1 ${3:+-Size $3} > out/cf17/run.log 2>&1 &
t=$(date +%s); for i in $(seq 200); do grep -q 'action (sys.boot_completed=1)' out/cf17/logcat.log && break; sleep 0.3; done; echo "cpus $1: boot $(($(date +%s)-t)) s"
for i in $(seq 20); do $A connect 127.0.0.1:6555 >/dev/null 2>&1; $S shell true 2>/dev/null && break; $A disconnect >/dev/null 2>&1; sleep 0.5; done
$S shell "nproc; input keyevent KEYCODE_WAKEUP; wm dismiss-keyguard; sleep 1; am start -W -n $P/com.sybogames.chili.multidex.ChiliMultidexSupportActivity | grep -E 'Status'"
sleep 35; $S push out/smoke/fps.sh /data/local/tmp/ >/dev/null; $S shell sh /data/local/tmp/fps.sh | grep -E 'frames|no data|layer' &
powershell.exe -NoProfile -Command "\$s=Get-Counter '\Hyper-V Hypervisor Logical Processor(_Total)\% Guest Run Time' -SampleInterval 1 -MaxSamples 8; 'guest load {0:n0}% of the PC' -f (\$s.CounterSamples|Measure-Object CookedValue -Average).Average"; wait %2
$S exec-out screencap -p > $O-and.png; sleep 1; python -I scripts/ppm2png.py out/cf17/logs/scanout.ppm $O-win.png
$S shell reboot -p >/dev/null 2>&1; $A kill-server; wait
