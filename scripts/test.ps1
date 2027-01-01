param(
    [ValidateSet('Abi','WhpSmoke','Mock','LinuxBoot','Devices')][string]$Suite='Mock',
    [ValidateRange(1,10000)][int]$Repeat=1,
    [ValidateSet('Debug','Release')]$Configuration='Release'
)
$ErrorActionPreference='Stop'
$root=Split-Path $PSScriptRoot
if ($Suite -eq 'Devices') {
    & "$root\out\$Configuration\device_test.exe"
    if ($LASTEXITCODE) { throw 'Device unit tests failed' }
    node "$PSScriptRoot\devices.js" $Configuration $Repeat
    if ($LASTEXITCODE) { throw 'M3 hardware tests failed' }
    return
}
if ($Suite -eq 'Mock') {
    $env:LOCALAPPDATA="$root\.tools"
    Push-Location "$root\apps\ctl"
    try {
        & "$root\.tools\bin\blood.exe" test --engine vm
        if ($LASTEXITCODE) { throw 'Mock tests failed' }
    } finally { Pop-Location }
    return
}
$exe="$root\out\$Configuration\ctl.exe"
$dir=New-Item -ItemType Directory -Force "$root\logs"
if ($Suite -eq 'LinuxBoot') {
    $folder = New-Item -ItemType Directory "$dir\LinuxBoot-$(Get-Date -Format yyyyMMdd-HHmmss-fff)"
    $dest = Split-Path $exe
    $kernel = (Get-Content "$root\build.lock.json" -Raw | ConvertFrom-Json).linuxFixture
    if ((Get-FileHash "$dest\bzImage").Hash -ne $kernel.sha256) { throw 'Kernel mismatch' }
    Get-FileHash "$dest\bzImage","$dest\initrd",$exe,"$dest\emu.dll" | ConvertTo-Json | Set-Content "$folder\images.json" -Encoding UTF8
    "Linux boot logs at $folder"
    $failures = 0
    foreach ($n in 1,2,4) {
        $passed = 0
        for ($i=1; $i -le $Repeat; $i++) {
            $file = "$folder\cpu$n-$i"
            $timer=[Diagnostics.Stopwatch]::StartNew()
            $p=Start-Process -FilePath $exe -ArgumentList "linux $n" -PassThru -WindowStyle Hidden -RedirectStandardOutput "$file.json" -RedirectStandardError "$file.serial"
            $null=$p.Handle
            if (!$p.WaitForExit(15000)) { $p.Kill() }
            $p.WaitForExit()
            $timer.Stop()
            $code=$p.ExitCode
            $p.Dispose()
            $row=$null
            try { $row=Get-Content "$file.json" -Raw | ConvertFrom-Json } catch { $row=$null }
            $serial=Get-Content "$file.serial" -Raw
            $ok=$code -eq 0 -and $row.backend -eq 'whp' -and $row.case -eq 'linux' -and $row.cpus -eq $n -and $row.status -eq 'PASS' -and $serial -match "M2_READY cpus=$n" -and $serial -match 'reboot: Power down'
            if ($ok) { $passed++ } else { $failures++; Write-Warning "Check $file.serial" }
            [ordered]@{cpus=$n;run=$i;passed=$ok;exitCode=$code;elapsedMs=$timer.ElapsedMilliseconds;idleMs=$row.idle_ms;maxBusyPct=$row.max_busy_pct} | ConvertTo-Json -Compress | Add-Content "$folder\summary.jsonl" -Encoding ascii
        }
        "$n vCPU passed $passed/$Repeat"
    }
    if ($failures) { throw "$failures Linux boots failed" }
    return
}
$log=Join-Path $dir.FullName "$Suite-$(Get-Date -Format yyyyMMdd-HHmmss-fff).jsonl"
$cli=if ($Suite -eq 'Abi') { 'abi' } else { "smoke $Repeat" }
"Blood CLI output at $log"
$info=[System.Diagnostics.ProcessStartInfo]::new($exe,$cli)
$info.UseShellExecute=$false
$info.CreateNoWindow=$true
$info.RedirectStandardOutput=$true
$info.RedirectStandardError=$true
$stream=[IO.File]::OpenWrite($log)
try {
    $process=[Diagnostics.Process]::Start($info)
    $copy=$process.StandardOutput.BaseStream.CopyToAsync($stream)
    $errors=$process.StandardError.ReadToEndAsync()
    $timeout = !$process.WaitForExit(15000+100*$Repeat)
    if ($timeout) { $process.Kill() }
    $process.WaitForExit()
    $copy.Wait()
    [IO.File]::WriteAllText("$log.stderr",$errors.Result)
    $code=$process.ExitCode
    if ($timeout) { throw 'Worker timeout' }
} finally {
    $stream.Dispose()
    if ($process) { $process.Dispose() }
}
$rows=@(Get-Content -LiteralPath $log | ForEach-Object { ConvertFrom-Json $_ })
if ($rows.status -contains 'SKIP') { throw 'SKIP: WHP is unavailable' }
if ($code -ne 0 -or !$rows.Count -or @($rows | Where-Object status -ne PASS).Count) {
    Get-Content "$log.stderr" -Tail 8
    throw "Worker failed ($code)"
}
if ($Suite -eq 'Abi') {
    if ($rows.Count -ne 1 -or $rows[0].backend -ne 'abi' -or $rows[0].cycles -ne 10000) { throw 'ABI record missing' }
    'PASS 10000 Blood to C ABI calls'
    return
}
$boots=@($rows | Where-Object case -eq serial)
if ($boots.Count -ne $Repeat -or $rows.Count -ne $Repeat+6) { throw 'Unexpected record count' }
foreach ($row in $rows) {
    if ($row.backend -ne 'whp' -or $row.hr -ne '00000000') { throw 'Invalid hardware result' }
}
for ($i=0; $i -lt $Repeat; $i++) {
    $boot=$boots[$i]
    if ($boot.marker -cne "OK`n" -or $boot.exit -ne 8 -or $boot.index -ne ($i+1)) { throw 'Invalid serial boot' }
}
if ($rows[-3].case -ne 'wrong' -or $rows[-2].case -ne 'early' -or $rows[-1].case -ne 'stall' -or $rows[-1].exit -ne 8193) { throw 'Missing negative or cancellation tests' }
"PASS $Repeat WHP cycles, wrong byte, early halt and cancellation"
$boots | Measure-Object -Property handles,commit,ms -Minimum -Maximum | Format-Table Property,Minimum,Maximum
