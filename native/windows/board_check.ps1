param([switch]$Window)
. "$PSScriptRoot\..\..\scripts\env.ps1"
$dir=(New-Item -ItemType Directory -Force "$root\out\board-check").FullName
$flags=@()
if($Window){$flags+='-DWINDOW_TEST'}
clang @flags --target=x86_64-linux-gnu -O2 -ffreestanding -fno-stack-protector -fno-pic -c "$PSScriptRoot\board_guest.c" -o "$dir\probe.o"
if ($LASTEXITCODE) { throw 'Compile failed' }
ld.lld -static -e _start "$dir\probe.o" -o "$dir\probe"
if ($LASTEXITCODE) { throw 'Link failed' }
node "$root\guest\pack.js" $dir m4 pci-test
if ($LASTEXITCODE) { throw 'Guest build failed' }
$run=(New-Item -ItemType Directory "$dir\$([guid]::NewGuid())").FullName
Copy-Item "$dir\m4.kernel","$dir\m4.initrd" $run
@"
ram_mib=512
kernel=m4.kernel
initrd=m4.initrd
cpus=2
timeout_s=12
display=1280x720
window=$([int]$Window.IsPresent)
cmdline=console=ttyS0,115200 earlyprintk=serial,ttyS0,115200 no_timer_check i8042.noaux i8042.nokbd loglevel=7 panic=0 fbcon=nodefer
serial_input=1
console=0c,kernel.log
console=0d,shell.log
console=0e,logcat.log
console=1e,@sensors-control
console=1f,@sensors-data
"@ | Set-Content "$run\machine.cfg" -Encoding ascii
Write-Host "Logs $run"
node "$PSScriptRoot\board_check.js" $run
if ($LASTEXITCODE) { throw 'Board check failed' }


