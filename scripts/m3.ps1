param([ValidateSet('Release','Debug')]$Configuration='Release')
. "$PSScriptRoot\env.ps1"
$dir=(New-Item -ItemType Directory -Force "$root\out\$Configuration").FullName
clang --target=x86_64-linux-gnu -O2 -ffreestanding -fno-stack-protector -fno-pic -c "$root\guest\devices.c" -o "$dir\devices.o"
if ($LASTEXITCODE) { throw 'Compile failed' }
ld.lld -static -e _start "$dir\devices.o" -o "$dir\devices"
if ($LASTEXITCODE) { throw 'Link failed' }
node "$root\guest\pack.js" $dir m3
if ($LASTEXITCODE) { throw 'M3 bundle failed' }
$instances=New-Item -ItemType Directory -Force "$dir\instances"
if (!(Test-Path "$instances\system.raw")) {
    $data=New-Object byte[] 1048576
    [Text.Encoding]::ASCII.GetBytes('BASE').CopyTo($data,0)
    [IO.File]::WriteAllBytes("$instances\system.raw",$data)
}
