# Experimental Android 17 GPU board

Use a separate build and a fresh Cuttlefish bundle. The regular board defaults
to 2D. Only the experimental build accepts `gpu=gfxstream`. Use a trusted guest
image. The renderer runs in the emulator process and consumes guest commands.

From the project root in the MSVC environment loaded by `scripts/env.ps1`,
build the pinned renderer, run its smoke test, and build the board.

```powershell
cmake -P native/windows/gfxstream/build.cmake
cmake -S native/windows -B out/gpu-board -G Ninja -DCMAKE_CXX_COMPILER=cl -DCMAKE_BUILD_TYPE=Release -DEMU_GFXSTREAM=ON
cmake --build out/gpu-board -j 3 --target machine device_test gpu_window_test
ctest --test-dir out/gpu-board -E native_whp --output-on-failure
```

The window test uses a hidden Win32 window, a Vulkan color buffer and post
fences to exercise resize, F11 fullscreen and restoration. The DWM rates in
the log describe the desktop. Measure guest frame rate separately.

The transport test runs a synthetic virtqueue against the actual renderer.
It checks display info, both capsets, contexts, placeholder commands, ring
blobs, and fence completions. The separate WHP memory test is documented in
[MACHINE.md](../MACHINE.md). Neither test boots Android or measures frame rate.

For initial provisioning only, run `node native/windows/gfxstream/bundle.js`
with the Android 17 Cuttlefish images already cached. The helper runs a copy
of the project's Android builder with `17 --gpu` and its output redirected to
`out/cf17-gpu`. It refuses an existing target. Both disks are fresh, so the
Digitalis overlay and apps from the user's installation are absent.

The private bundle uses guest ANGLE over Ranchu Vulkan, capsets 3 and 9,
and loopback ADB port 6556. The Vulkan APEX name remains pastel because
this image includes both drivers in that package.

When the VM slot is free, use `out/gpu-board/machine.exe out/cf17-gpu`.
The initial configuration is headless. Check stderr for the selected adapter,
graphics contexts and scanout flushes, then check the private logcat for
SurfaceFlinger and Vulkan failures. A flush alone does not establish that
the display is correct. For presentation testing, set `window=1` in the
private machine.cfg and verify actual window contents and input. The native
window bypasses the CPU scanout snapshot and GDI paint path.

Press **F11** to toggle borderless fullscreen on the current monitor. The
guest resolution stays fixed. Resizing the host window fits the image to
the client area with black bars as needed. Touch coordinates use the same
rectangle. With `fps=1`, the counter follows the top left of the client area.
