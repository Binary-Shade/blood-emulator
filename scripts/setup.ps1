# Run after installing VS Build Tools with C++, Windows SDK, CMake and LLVM.
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot
$lock = Get-Content "$root\build.lock.json" -Raw | ConvertFrom-Json
$tools = New-Item -ItemType Directory -Force "$root\.tools"
$zip = Join-Path $tools.FullName 'blood.zip'
if (!(Test-Path $zip)) {
    curl.exe -fLsS $lock.blood.url -o $zip
    if ($LASTEXITCODE) { throw 'Blood download failed' }
}
if ((Get-FileHash $zip).Hash -ne $lock.blood.sha256) { throw 'Unexpected Blood archive hash' }
tar.exe -xf $zip -C $tools.FullName
if ($LASTEXITCODE) { throw 'Blood extraction failed' }
& "$PSScriptRoot\doctor.ps1"
