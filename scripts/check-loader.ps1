# Run malformed-image tests in an isolated copy. Never modify the boot bundle.
param([ValidateSet('Release','Debug')]$Configuration='Release')
$ErrorActionPreference='Stop'
$root=Split-Path $PSScriptRoot
$src="$root\out\$Configuration"
$dir=New-Item -ItemType Directory "$root\out\loader-$([guid]::NewGuid())"
foreach ($file in 'ctl.exe','emu.dll','initrd') { Copy-Item "$src\$file" $dir.FullName }
$tests=@(
    @(0x202,0,'bzImage format'),
    @(0x230,3,'kernel bounds'),
    @(0x260,1,'kernel bounds'),
    @(0x22c,4096,'initrd overlap'),
    @(0x238,1,'cmdline')
)
foreach ($test in $tests) {
    $bytes=[IO.File]::ReadAllBytes("$src\bzImage")
    [BitConverter]::GetBytes([int]$test[1]).CopyTo($bytes,$test[0])
    [IO.File]::WriteAllBytes("$dir\bzImage",$bytes)
    $p=Start-Process -FilePath "$dir\ctl.exe" -ArgumentList 'linux 1' -WindowStyle Hidden -PassThru -RedirectStandardError "$dir\$($test[0]).txt" -RedirectStandardOutput "$dir\$($test[0]).json"
    if (!$p.WaitForExit(15000)) { $p.Kill(); throw 'Loader timeout' }
    $p.WaitForExit()
    $row=Get-Content "$dir\$($test[0]).json" -Raw | ConvertFrom-Json
    if ($row.status -ne 'FAIL' -or (Get-Content "$dir\$($test[0]).txt" -TotalCount 1) -ne $test[2]) {
        throw "Unexpected loader result at $($test[0])"
    }
    "PASS rejected offset $($test[0]) ($($test[2]))"
}
Remove-Item -LiteralPath "$dir\bzImage"
