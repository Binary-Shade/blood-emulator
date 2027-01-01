# Development notes

History and low-level tests. Start with the [README](../README.md).

This workspace boots a small x86 serial fixture and Linux guests on Windows Hypervisor Platform. The M4 probe runs Android Toybox from a read-only system image. Android framework startup, APK support and the desktop UI are pending.

## Run Android 17

Needs the Release build, Node.js and .tools/cf16/aosp_cf_x86_64_only_phone-img-17174557.zip (1.4 GB, link from scripts/ci-url.sh). The first run needs about 4 GB on D: and 3 GB of free RAM.

~~~powershell
powershell.exe -NoProfile -ExecutionPolicy RemoteSigned -File .\scripts\android-run.ps1
~~~

Drag up to unlock. A right click is Back. Close the window to stop. Add -Reset for a clean Android, which deletes installed apps and their data.

Install an app while Android is running. ARM64 apps need the translator first: with Android running, run node scripts/android-arm.js once, then restart Android. Repeat it after -Reset. 32-bit apps do not work:

~~~powershell
.\.tools\platform-tools\adb.exe -P 5047 connect 127.0.0.1:6555
.\.tools\platform-tools\adb.exe -P 5047 -s 127.0.0.1:6555 install C:\path\app.apk
~~~

Checks: scripts/android-smoke-build.sh builds the test app, node scripts/android-smoke.js first|again tests it before and after a restart, scripts/android-window-check.ps1 sends input to the window, and scripts/android-boot-time.sh LABEL [-Headless] times a start.
 The image uses insecure test keys. Do not add real accounts or passwords.

## M4 Android userspace probe

After the Release build below, run these from the project root with Node.js 22 and Windows tar available.

~~~powershell
powershell.exe -NoProfile -ExecutionPolicy RemoteSigned -File .\scripts\m4-fetch.ps1
powershell.exe -NoProfile -ExecutionPolicy RemoteSigned -File .\scripts\m4.ps1
node scripts/m4.js
~~~

The fetch script resumes downloads under .tools/m4. Allow about 3 GB for the archives and extracted system image. The probe uses separate files under out/m4 and writes serial output to logs/M4-*.txt. Successful runs remove their temporary disks. Failed runs retain their working directory for diagnosis.

This diagnostic uses Alpine LTS 6.12.123 and the Waydroid LineageOS 20 x86_64 vanilla system image dated 2026-09-27. The guest mounts binderfs, checks Binder protocol 8, mounts the system disk read-only and checks the init ELF header. A child enters the mounted root and invokes the Android bootstrap linker with an explicit library path to run Toybox uname -m. Success requires x86_64 output, exit code zero, unmount and power-off. A missing generated linker configuration warning is expected before Android init runs. This kernel lacks SELinux. Use only the pinned diagnostic artifacts.

## Build on x64 Windows

Install Visual Studio 2022 Build Tools with MSVC x64, the Windows SDK, C++ CMake tools and LLVM (Clang 16+ and lld-link). Enable Windows Hypervisor Platform for the hardware suite. See [the host lock](../build.lock.json) for tested versions. In PowerShell at the project root, run setup once to verify and unpack Blood. The scripts use a process-local developer environment. On hosts that restrict local scripts, use the command form below.

~~~powershell
powershell.exe -NoProfile -ExecutionPolicy RemoteSigned -File .\scripts\setup.ps1
powershell.exe -NoProfile -ExecutionPolicy RemoteSigned -File .\scripts\build.ps1 -Configuration Release
powershell.exe -NoProfile -ExecutionPolicy RemoteSigned -File .\scripts\test.ps1 -Suite Mock
powershell.exe -NoProfile -ExecutionPolicy RemoteSigned -File .\scripts\test.ps1 -Suite Abi
powershell.exe -NoProfile -ExecutionPolicy RemoteSigned -File .\scripts\test.ps1 -Suite WhpSmoke -Repeat 100
~~~

## Boot Linux (M2)

After building the CLI, run the following from the project root. The guest build uses Node.js (tested with 22.23.2), Clang and ld.lld on Windows. All downloads, guest images and logs stay in the workspace on D:. The developer environment redirects TEMP and TMP for these builds.

~~~powershell
powershell.exe -NoProfile -ExecutionPolicy RemoteSigned -File .\scripts\guest.ps1
.\out\Release\ctl.exe linux 4
powershell.exe -NoProfile -ExecutionPolicy RemoteSigned -File .\scripts\check-loader.ps1
powershell.exe -NoProfile -ExecutionPolicy RemoteSigned -File .\scripts\test.ps1 -Suite LinuxBoot -Repeat 20
~~~

The guest script verifies a cached Alpine 6.12.115-0-virt kernel against the build lock. Its upstream netboot URL can change. If the hash changes, restore the matching file at `.tools/kernel` or qualify a new kernel before updating the lock. This is a prebuilt test kernel. The production Android kernel and board configuration remain separate work.

The loader validates the x86 boot header and memory bounds, installs a flat GDT, E820 map and ACPI tables, and starts the bootstrap CPU in protected mode. WHP provides local APICs, secondary processor startup and timer interrupts. The board provides a minimal COM1 console, ACPI PM timer and S5 power control. External I/O APIC and PCI are disabled. The firmware and legacy ports are deliberately incomplete. Unsupported ports are recorded at shutdown.

The static PID 1 in [guest/init.c](../guest/init.c) mounts proc and sysfs. It moves across the available CPUs, verifies monotonic time and a timerfd expiration under load on each, then sleeps for 200 ms. The host compares WHP per-CPU runtime to elapsed idle time. A CPU busy for half the interval fails the spin check. This short check does not measure the product idle CPU target. A pass requires a matching CPU count, guest marker, ACPI shutdown and successful teardown.

Each LinuxBoot run creates a directory under logs with file hashes, per-boot serial and JSON output, and summary.jsonl. Repeat applies per CPU profile. Elapsed time includes process launch and shutdown. Known local warnings include AMD MSR access, speculative return stack overflow and failed fast TSC calibration. Linux falls back to the PM timer for calibration. WHP retains default MSR behavior. Run only the supplied fixture.

## M3 virtual devices

Build the Release CLI first. Run these commands from D:\emulator to assemble the separate M3 bundle and exercise disposable disks. The test harness uses Node.js, Windows tar and the same LLVM tools as M2.

~~~powershell
powershell.exe -NoProfile -ExecutionPolicy RemoteSigned -File .\scripts\m3.ps1
powershell.exe -NoProfile -ExecutionPolicy RemoteSigned -File .\scripts\test.ps1 -Suite Devices -Repeat 20
~~~

The [M3 package lock](../guest/m3.lock.json) pins Alpine Linux 6.12.123-0-virt, matching modules and the ext4 formatting utility. Downloads live in .tools/m3. These Alpine package archives are Linux build inputs. If the repository rotates a package, recover its pinned copy or qualify a matching set before changing the lock. M2 retains its original kernel. Neither fixture includes Android.

### Persistent test volumes

The current workspace already contains slot A. On a fresh build, create each slot only once. The create command refuses to overwrite an existing disk. Verify mounts ext4 read-write, reads the probe file and exercises temporary writes. Compare the M3_FILE value with the one produced at creation. The automated suite performs this comparison for its own disposable volumes.

~~~powershell
.\out\Release\ctl.exe devices create a
.\out\Release\ctl.exe devices verify a
~~~

The two test slots A and B each own a 32 MiB raw disk with exclusive Windows access. Both see the same read-only 1 MiB base fixture. Files are under out\Release\instances. Keep personal files out of these development disks. The Devices suite uses a separate temporary directory, deliberately interrupts its own worker, checks journal recovery and preserves serial logs in logs\Devices-*. The repeat count applies to subsequent A boots. A lock refusal and an interrupted worker are expected test outcomes.

### Device contracts and limits

The Blood CLI selects the operation and slot. The [native bus](../native/windows/virtio.h) implements modern VirtIO MMIO, 128-entry split rings, a serialized worker and I/O APIC routes to WHP. Six devices occupy consecutive 4 KiB windows starting at 0xd0000000. Linux discovers them through the kernel command line.

| Device | IRQ | Test |
|---|---:|---|
| Data and base block devices | 5, 6 | ext4 persistence, flush through FlushFileBuffers, read-only rejection, guest ENOSPC |
| RNG | 7 | Linux reads 32 bytes backed by Windows BCryptGenRandom |
| Console | 10 | A single framed PING/PONG exchange over hvc0 |
| Input | 11 | Scripted key press/release, two contacts, drag and release through evdev |
| GPU | 12 | Linux writes fb0 and the host checks every pixel of a 640×480 two-color frame |

The guest unmounts the disk, detaches and rebinds all six drivers, and repeats the file and peripheral checks before power-off. The host stores the verified pixels as scanout.ppm in the test log folder. The GPU supports the fixture's 2D commands only. Live display, physical input routing, rotation, general guest messaging, acceleration, networking and audio remain future work. Run only the supplied guest. This development process has no production isolation.

## What each test proves

- **Mock** runs lifecycle transitions with the Blood interpreter. This suite needs only the unpacked Blood distribution.
- **Abi** exercises the Blood to C call boundary 10,000 times. It checks a 16-byte record, a negative HRESULT, values above 32 bits and handle lifetime.
- **WhpSmoke** starts a single worker with a fresh WHP partition per boot. It requires three warm-ups and the requested number of consecutive serial boots. The final three fixtures must reject a wrong byte, reject an early halt and cancel an infinite loop after two seconds. The acceptance limit is no handle growth and at most 4 MiB private commit growth above the post-warm-up sample.
- **Native diagnostic** runs `out\Release\native_test.exe` directly. This checks the DLL independently of Blood. Exit 77 means the hypervisor was unavailable. The test cannot qualify the Blood integration.

The Blood CLI owns command selection and the ABI probe. The C++ DLL owns the WHP execution loop, fixtures, watchdog and measurements. The mock is separate from the live backend. Use the test script for an outer timeout and timestamped JSON Lines logs. For a single interactive inspection use `out\Release\ctl.exe smoke 1`. Keep `emu.dll` beside the CLI.

## Reading a result

A PASS on a negative fixture means the expected failure was observed. Hardware rows report exit reason, HRESULT, final CS and RIP, handle count, private commit in bytes and elapsed milliseconds including setup and teardown. The initial register array contains CS, DS, ES, SS selectors, RSP, RFLAGS, RIP, CR0 and EFER in order. These timings measure a tiny fixture only. Preserve failed logs alongside successful ones.

Use only the compiled-in fixtures. The development worker has no isolation for arbitrary guest code.
