# Android board diagnostic

Build with scripts/build.ps1 in Release mode. From the project root, run the following against a private copy of the boot bundle. Keep metadata and userdata together. Writable images change during boot.

~~~powershell
out\Release\machine.exe out\pci-android
~~~

The native launcher accepts a directory containing UTF-8 machine.cfg. Each line is a key=value pair or a comment beginning with #. File paths are relative to the directory. Use only trusted local diagnostic images. The development board has no production isolation.

~~~text
ram_mib=2048
cpus=2
timeout_s=120
display=1280x720
window=1
serial_input=0
kernel=kernel
initrd=initrd
disk=03,system.img,ro
disk=04,cache.img,rw
disk=05,userdata.img,rw
disk=06,metadata.img,rw
cmdline=console=ttyS0,115200 8250.nr_uarts=1 tsc_early_khz={tsc_khz} tsc=reliable no_timer_check
ready=init second stage started!
~~~

Use the bundle's complete cmdline for actual boots. The launcher substitutes the WHP processor clock in kHz for {tsc_khz}. RAM accepts 128 to 7168 MiB (default 4096), cpus accepts 1 to 8, and timeout_s accepts 1 to 86400. Use ram_mib=auto to choose 4096 down to 2048 MiB in 512 MiB steps while leaving 2 GiB of physical and commit headroom plus 768 MiB for gfxstream. An explicit size or the 2048 MiB fallback can start with a warning down to 1 GiB plus the renderer allowance. Other applications can still change available memory after launch. The first 3 GiB stay low. E820 and WHP place additional RAM at 4 GiB up to the ACPI GPU window at 8 GiB. Disks must already exist and have a positive multiple of 512 bytes. The board uses PCI slots 03 to 06 for disks, 08 for RNG, 0a for GPU and 0b for input. Use display=WIDTHxHEIGHT with each dimension from 64 to 4096. The default is 1280x720. The 2D GPU supports up to 128 resources with a combined 256 MiB pixel budget. It does not advertise virgl, EDID or blobs. The cursor queue is acknowledged without a hardware cursor overlay.

## Display and input

The default window shows the active guest scanout with aspect-preserving scaling. Left click and drag simulate a touch. Right click sends Android Back. Native Windows touch supplies up to ten contacts. Keyboard events go to the focused window using PC scan codes. Closing the window interrupts the guest. Set window=0 for headless runs. Both modes save a changed frame every two seconds and at exit to logs/scanout.ppm in the bundle. If no screen was activated, a previous run's image can still exist. Check its timestamp and the serial log's final scanout dimensions.

## Guest consoles

COM1 at 0x3f8 uses IRQ 4. Set serial_input=1 to read the launching terminal or piped stdin when the guest enables receive interrupts. The default leaves stdin alone. Each VirtIO console is a separate output-only PCI function. With no console lines, slots 09, 0c and 0d append to logs/hvc0.log through logs/hvc2.log. Explicit console entries replace the defaults. Use unique hex slots 0c through 1f, in the guest's desired order. The following Cuttlefish example sends hvc2 to logcat.log and discards hvc3 output.

~~~text
console=0c,kernel.log
console=0d,console.log
console=0e,logcat.log
console=0f,
~~~

Each output file is relative to the bundle and flushed on every transfer. An empty destination consumes output silently. Files contain whatever the guest sends. The host cannot initiate logcat. Final counters on stderr show transmitted bytes for each PCI slot.

Serial output and diagnostics go to stderr. An optional ready substring stops the VM immediately on a match, without guest shutdown. Use disposable disks for this test. Without ready, only guest power-off succeeds. Timeout and device errors return nonzero. Second-stage init alone does not establish Android boot completion.

Run out\Release\device_test.exe for queue and PCI register tests. For hardware verification check the serial log for the four disk capacities, policy load, second-stage init and the final MSI-X count.

## End-to-end board check

After the Release build and scripts/m4-fetch.ps1, run the following from the project root. This uses the cached Alpine LTS package and disposable files under out/board-check. Omit -Window for a headless test.

~~~powershell
powershell.exe -NoProfile -ExecutionPolicy RemoteSigned -File native/windows/board_check.ps1 -Window
~~~

The test verifies the 1280x720 pattern pixel by pixel, separate console output files and bidirectional serial communication. Window mode also posts a mouse click and a key press to the test process and requires the Linux input driver to report both.

## Cuttlefish sensor simulator

For the Android 17 bundle keep the preceding sixteen consoles at slots 0c through 1b and the next two at 1c and 1d so these endpoints become hvc18 and hvc19.

~~~text
console=1e,@sensors-control
console=1f,@sensors-data
~~~

The control port answers list-sensors with mask 503. The data port sends fixed acceleration, gyroscope, magnetic field, light and pressure values once a second. The values simulate a stationary device. The host assembles frames independently per port, limits payloads to 4096 bytes, and discards unsent bytes when receive descriptors run out. Resetting either port clears both streams and stops periodic reports until another list request. Unknown @ destinations are rejected.

The Alpine board check uses the same PCI slots with three earlier consoles, so its guest opens hvc3 and hvc4. It verifies the control response and all five reports.

## ADB over VirtIO vsock

Enable the development bridge in machine.cfg with both lines below.

~~~text
vsock=07,3
forward=127.0.0.1:6555,vsock:5555
~~~

PCI slot 07 provides a stream device with guest CID 3 and host CID 2. The forward is opt-in. Only the literal IPv4 address 127.0.0.1 and guest port 5555 are accepted. The listener is exclusive and closes with the machine. Other local processes can connect while it runs. The bridge relies on the guest's ADB authentication settings. Use a trusted development host and guest.

After adbd starts on the guest, run these commands from the project root.

~~~powershell
.tools\platform-tools\adb.exe connect 127.0.0.1:6555
.tools\platform-tools\adb.exe -s 127.0.0.1:6555 shell getprop sys.boot_completed
.tools\platform-tools\adb.exe disconnect 127.0.0.1:6555
~~~

The bridge accepts up to 16 simultaneous TCP connections, each with 256 KiB of guest-to-host buffering and independent credit counters. It rejects guest-initiated connections. The final serial diagnostics include connection counts and byte totals from the guest's perspective. The device test covers parser rejection, split headers, credit wraparound and resets.

## IPv4 user-mode networking

Use both lines for the Cuttlefish image that reserves eth0. They can be omitted together for offline tests. The ADB bridge is configured separately.

~~~text
net=01,none
net=02,user
~~~

| Slot | MAC | Behavior |
|---|---|---|
| 01 | 52:54:00:12:34:55 | Link down. Android renames this interface buried_eth0. |
| 02 | 52:54:00:12:34:56 | Ethernet with user-mode NAT. DHCP starts at 10.0.2.15/24, gateway 10.0.2.2, DNS 10.0.2.3. |

The backend uses IPv4 TCP and UDP through libslirp. It creates no inbound forwarding rules or Windows network adapters. Connections to the IPv4 loopback range and the gateway's host alias are blocked. The guest can still reach network destinations available to the Windows user, including LAN addresses. No IPv6, modem or Wi-Fi simulation is provided.

CMake runs net-setup.js at configure time. It checks the SHA-256 values in net.lock.json before unpacking MSYS2 UCRT64 packages under .tools/net. Keep the generated net directory (including its dependency licenses) beside machine.exe. The DLL is loaded only for net=02,user or the network tests. Runtime counters report frames from the guest's perspective.

## Optional virtio-snd playback

Set `audio=09` in a Cuttlefish bundle with explicit console slots starting
at 0c. The value is an unused hexadecimal PCI slot. Slot 08 belongs to the
RNG. Bundles without explicit consoles reserve 09 for the first console.
Omitting the key or setting `audio=none` leaves the sound device disabled.
The Android audio HAL must also have output enabled.

The board exposes one stereo playback stream at 48 kHz, signed 16-bit
little-endian. There is no capture stream or microphone access. The guest
sets the period and buffer sizes. A dedicated WASAPI thread submits audio
on render events. TX status reports latency in bytes based on endpoint
padding plus frames written up to that period. The board checks for a
changed default render endpoint once per second. If events stop, the guest
clock continues using elapsed time until rendering resumes. Samples consumed
during an outage are discarded.

Run the following host checks without starting a VM. The first test uses
a synthetic PCI guest and a memory sink. The second writes only silence to
the default render endpoint and measures its rate.

```powershell
cmake --build out/gpu-sound -j 3 --target sound_test
ctest --test-dir out/gpu-sound -R sound_memory -V
out\gpu-sound\sound_test.exe --wasapi
```

Look for `virtio-snd` in stderr for the negotiated period, WASAPI buffer
size, and shutdown frame, TX completion, underrun and fallback counts.

## Optional GPU memory probe

Run from the repository root in the MSVC environment provided by scripts/env.ps1.
Use a Vulkan-Headers include directory containing vulkan/vulkan_core.h. The local
default is .tools/gfx/Vulkan-Headers-1.4.312/include. For another location, add
`-DPROBE_HEADERS=<include-directory>` to the configure command.

```powershell
cmake -S native/windows -B out/gpu-probe -G Ninja -DCMAKE_CXX_COMPILER=cl -DCMAKE_BUILD_TYPE=Release -DEMU_GPU_PROBE=ON
cmake --build out/gpu-probe --target gpu_memory_test
ctest --test-dir out/gpu-probe -R '^gpu_memory$' -V
```

The test creates a disposable single-vCPU WHP partition and requires the Windows
Vulkan loader and a graphics adapter with coherent host-visible memory. It alternates backing pages at guest physical address
5 GiB, then checks whether the GPU can fill a buffer, the guest can increment its
first word, and the GPU can copy the result. The VP is stopped at each mapping
change. Multi-vCPU synchronization, gfxstream and presentation remain separate tests.
