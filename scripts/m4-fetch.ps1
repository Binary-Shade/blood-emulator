$ErrorActionPreference = 'Stop'
$cache = (New-Item -ItemType Directory -Force "$PSScriptRoot\..\.tools\m4").FullName
$env:TEMP = $cache
$env:TMP = $cache
function Get-GuestArtifact($name, $url, $digest) {
    $path = Join-Path $cache $name
    if (!(Test-Path $path) -or (Get-FileHash $path).Hash -ne $digest) {
        curl.exe -fLsS --retry 3 -C - $url -o $path
        if ($LASTEXITCODE) { throw "Download failed for $name" }
        if ((Get-FileHash $path).Hash -ne $digest) { throw "Digest mismatch for $name" }
    }
}
Get-GuestArtifact 'system.zip' 'https://sourceforge.net/projects/waydroid/files/images/system/lineage/waydroid_x86_64/lineage-20.0-20260927-VANILLA-waydroid_x86_64-system.zip/download' '053552725bf4ae25e2d3f7e6f1947203294aa9d73dc17fe1f3abe646e5d3bd8a'
Get-GuestArtifact 'linux-lts.apk' 'https://dl-cdn.alpinelinux.org/alpine/v3.22/main/x86_64/linux-lts-6.12.123-r0.apk' '4d8c853938f32f29dbd102c1db74f38f3af6836776898fc1c3ebbaa5964eab9c'
