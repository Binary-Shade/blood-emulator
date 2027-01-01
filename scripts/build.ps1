param([ValidateSet('Debug','Release')]$Configuration='Release')
. "$PSScriptRoot\env.ps1"
$dest = "$root\out\$Configuration"
cmake -S "$root\native\windows" -B $dest -G Ninja "-DCMAKE_BUILD_TYPE=$Configuration"
if ($LASTEXITCODE) { throw 'CMake failed' }
cmake --build $dest
if ($LASTEXITCODE) { throw 'Native build failed' }
Push-Location "$root\apps\ctl"
try {
    New-Item -ItemType Directory -Force vendor/lib | Out-Null
    Copy-Item "$dest\emu.lib" vendor/lib -Force
    blood check
    if ($LASTEXITCODE) { throw 'Blood check failed' }
    $mode = if ($Configuration -eq 'Release') { '--release' } else { '--dev' }
    blood build $mode -o "$dest\ctl.exe"
    if ($LASTEXITCODE) { throw 'Blood build failed' }
} finally { Pop-Location }
