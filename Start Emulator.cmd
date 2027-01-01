@echo off
rem Android 17 with graphics card, 1080p at 120 Hz and sound. F11 is full screen. Close the window to stop it.
cd /d "%~dp0"
tasklist /fi "imagename eq machine.exe" | "%SystemRoot%\System32\find.exe" /i "machine.exe" >nul && (echo The emulator is already running. & timeout /t 5 >nul & exit /b 1)
echo Starting Android. It takes about 15 seconds. Keep this black window open while you play.
type nul > out\cf17-gpu\logcat.log
out\app\machine.exe out/cf17-gpu > out\cf17-gpu\stdout-game.log 2> out\cf17-gpu\host-game.log
