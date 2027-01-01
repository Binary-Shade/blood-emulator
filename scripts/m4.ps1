. "$PSScriptRoot\env.ps1"
$dir=(New-Item -ItemType Directory -Force "$root\out\m4").FullName
cmake --build "$root\out\Release" --target android_probe
if ($LASTEXITCODE) { throw 'Native build failed' }
Copy-Item "$root\out\Release\android_probe.exe","$root\out\Release\emu.dll" $dir -Force
clang --target=x86_64-linux-gnu -O2 -ffreestanding -fno-stack-protector -fno-pic -c "$root\guest\probe.c" -o "$dir\probe.o"
if ($LASTEXITCODE) { throw 'Compile failed' }
ld.lld -static -e _start "$dir\probe.o" -o "$dir\probe"
if ($LASTEXITCODE) { throw 'Link failed' }
node "$root\guest\pack.js" $dir m4
if ($LASTEXITCODE) { throw 'Probe bundle failed' }
