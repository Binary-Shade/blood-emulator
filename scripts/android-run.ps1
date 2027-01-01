# Start Android 17 in a window. Close the window to stop it. Data in out\cf17\data.img is kept.
# usage: android-run.ps1 [-Minutes 600] [-Headless] [-Reset] [-Cpus 1-8] [-Size 960x540]
param([ValidateRange(1,1440)][int]$Minutes = 600, [switch]$Headless, [switch]$Reset, [ValidateRange(0,8)][int]$Cpus = 0, [ValidatePattern('^(\d{3,4}x\d{3,4})?$')][string]$Size = '')
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot
$bundle = Join-Path $root 'out\cf17'
if (Get-Process machine -ErrorAction SilentlyContinue) { throw 'A virtual machine is already running. Close it first.' }
$build = @('17'); if ($Reset) { $build += '--reset-data' }
# Keep the same layout at every size. Below 600 dp Android acts as a phone and turns games sideways.
if ($Size) { $build += "--density=$([math]::Round([int]($Size -split 'x')[1] * 160 / 720))" }
node (Join-Path $PSScriptRoot 'android-cf.js') @build | Out-Null
if ($LASTEXITCODE) { throw 'Could not prepare the Android bundle' }
$cfg = Join-Path $bundle 'machine.cfg'
$text = [IO.File]::ReadAllText($cfg) -replace '(?m)^window=.*$', "window=$([int](-not $Headless))" -replace '(?m)^timeout_s=.*$', "timeout_s=$($Minutes * 60)"
if ($Cpus) { $text = $text -replace '(?m)^cpus=.*$', "cpus=$Cpus" }
if ($Size) { $text = $text -replace '(?m)^display=.*$', "display=$Size" }
[IO.File]::WriteAllText($cfg, $text)   # UTF-8 without a byte order mark
foreach ($log in 'logcat.log', 'console.log', 'kernel.log') { [IO.File]::WriteAllText((Join-Path $bundle $log), '') }
Write-Host "Starting Android. It takes about 20 seconds. Swipe up to unlock. It stops after $Minutes minutes."
# cmd does the redirection: Start-Process redirection made the boot about three times slower,
# because the guest log is written one character at a time.
Push-Location $root
try { cmd.exe /d /c 'out\Release\machine.exe out\cf17 > out\cf17\stdout.log 2> out\cf17\serial.log' } finally { Pop-Location }
Write-Host 'Android stopped. Logs are in out\cf17.'
