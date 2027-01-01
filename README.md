<p align="center"><img src="docs/images/icon.png" width="128" alt="Red folded ring"></p>
<h1 align="center">Blood Emulator</h1>
<p align="center">A small Android 17 emulator for Windows, built from scratch on the Windows Hypervisor Platform.<br>No QEMU. No VirtualBox. Its own virtual machine monitor in C++, with a control tool in <a href="https://github.com/anomalyco/blood">Blood</a>.</p>

![Start screen](docs/images/start.png)

> **Early developer preview.** It runs real games on the author's PC. It has been tested on one computer only, and there is no installer yet.

## What works
- Android 17 starts in about 10 to 17 seconds
- Games use the real graphics card through Vulkan, up to 1080p at 120 Hz
- ARM64 games run on a normal PC through a translator
- Sound, internet, touch, keyboard controls per game, full screen
- Drag an APK onto the window to install it
- Closing the window shuts Android down properly, so progress is kept
- Settings for resolution, refresh rate, processors, memory and sound

<p align="center"><img src="docs/images/settings.png" width="420" alt="Settings window"></p>

## Measured, not promised
Ryzen 5 5600H, GTX 1650 laptop, 14 GB RAM, Windows 11, 1920 x 1080, January 1, 2027. Single runs, not a benchmark.

| | Free Fire MAX, lobby |
|---|---|
| Frames per second | 60, steady |
| Processor | about 21 % of the whole PC |
| Graphics card | about 30 % |
| PC memory | 5.1 GB with a 4 GB Android |

A full match and a comparison with other emulators have not been measured yet. Results from other PCs are very welcome.

## What does not work yet
- 32-bit apps, and games that come in several files by drag and drop
- No Google Play. Install apps you already own
- Sound is about a third of a second late
- Only tested with one NVIDIA card
- The Android test image uses public test keys. **Do not sign in with accounts that matter to you**
- Online games may not accept an unknown emulator. This project does not hide that it is one and does not bypass anti-cheat

## How it works
| Part | Language | Folder |
|---|---|---|
| Virtual machine monitor: processors, memory, boot, ACPI | C++ | `native/windows` |
| Devices: disk, graphics, sound, network, input, vsock | C++ | `native/windows` |
| Graphics transport to gfxstream | C++ | `native/windows/gfxstream` |
| Control and test tool | Blood | `apps/ctl` |
| Android image preparation | JavaScript, Python, shell | `scripts`, `guest` |

More than 8,000 lines are C++ and about 100 are Blood today. Moving more of the control side to Blood is a goal.

## Build
You need Windows 11 x64, Visual Studio 2022 Build Tools, Node.js and the *Windows Hypervisor Platform* feature. The steps are in [docs/DEVELOPMENT.md](docs/DEVELOPMENT.md), and for graphics in [native/windows/gfxstream/README.md](native/windows/gfxstream/README.md). The Android image is downloaded from Google's public build server and is not part of this repository.

A build from a fresh copy on a second PC has not been tested yet. If a step fails for you, please open an issue.

## Help wanted
Testing on other graphics cards and processors, a simple installer, lower sound delay, and moving the control side to Blood. Please open an issue with your hardware and what you saw.

Credits and licences: [CREDITS.md](CREDITS.md)
