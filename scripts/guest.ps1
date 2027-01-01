param([ValidateSet('Release','Debug')]$Configuration='Release')
. "$PSScriptRoot\env.ps1"
$dir = (New-Item -ItemType Directory -Force "$root\out\$Configuration").FullName
$fixture = (Get-Content "$root\build.lock.json" -Raw | ConvertFrom-Json).linuxFixture
$image = "$root\.tools\kernel"
if (!(Test-Path $image)) {
    curl.exe -fLsS $fixture.url -o "$image.part"
    if ($LASTEXITCODE -or (Get-FileHash "$image.part").Hash -ne $fixture.sha256) { throw 'Pinned kernel unavailable' }
    Move-Item "$image.part" $image
}
if ((Get-FileHash $image).Hash -ne $fixture.sha256) { throw 'Kernel digest mismatch' }
Copy-Item $image "$dir\bzImage" -Force
clang --target=x86_64-linux-gnu -O2 -ffreestanding -fno-stack-protector -fno-pic -c "$root\guest\init.c" -o "$dir\init.o"
if ($LASTEXITCODE) { throw 'Compile init failed' }
ld.lld -static -e _start "$dir\init.o" -o "$dir\init"
if ($LASTEXITCODE) { throw 'Link init failed' }
node "$root\guest\pack.js" $dir
if ($LASTEXITCODE) { throw 'Archive failed' }
