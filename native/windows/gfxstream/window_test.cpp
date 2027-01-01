// Host-only, hidden window, no partition or Android disks.
#include "../virtio.h"
#include <dwmapi.h>
using namespace vio;

static int setups;
static void setup(void *parent, int x, int y, int w, int h, int fbw, int fbh) {
    ++setups;
    require(fbw == 1280 && fbh == 720 && w > 0 && h > 0, "invalid GPU size");
    gfxstream_backend_setup_window(parent, x, y, w, h, fbw, fbh);
}

int main() {
    Viewer viewer;
    Gfx gpu;
    try {
        DWM_TIMING_INFO timing{sizeof(DWM_TIMING_INFO)};
        if (SUCCEEDED(DwmGetCompositionTimingInfo(nullptr, &timing)) &&
            timing.rateRefresh.uiDenominator && timing.rateCompose.uiDenominator) {
            printf("DWM refresh %.3f Hz, composition %.3f Hz (desktop, not game FPS)\n",
                   double(timing.rateRefresh.uiNumerator) / timing.rateRefresh.uiDenominator,
                   double(timing.rateCompose.uiNumerator) / timing.rateCompose.uiDenominator);
        }
        viewer.open(1280, 720, false);
        gpu.start(nullptr, 1280, 720);
        viewer.nativeGpu = viewer.showFps = true;
        viewer.setupWindow = setup;
        Scanout src;
        std::mutex mutex;
        HWND parent = viewer.hwnd;
        // Same color buffer format as the 2D create command. Trigger real Vulkan
        // swapchain creation and wait for a global fence after each geometry change.
        stream_renderer_resource_create_args color{1, 2, 1, 2, 1280, 720, 1, 1, 0, 0, 1};
        require(!stream_renderer_resource_create(&color, nullptr, 0), "test color buffer");
        Q fenceId = 0;
        auto verify = [&] {
            viewer.pump(src, mutex);
            auto child = FindWindowExW(parent, nullptr, L"subWin", nullptr);
            RECT client{}, actual{};
            require(GetClientRect(parent, &client) && child && GetWindowRect(child, &actual),
                    "missing renderer child");
            MapWindowPoints(nullptr, parent, reinterpret_cast<POINT *>(&actual), 2);
            auto target = Viewer::fit(client, 1280, 720);
            require(EqualRect(&actual, &target), "renderer geometry");
            POINT origin{};
            ClientToScreen(parent, &origin);
            require(viewer.badge && origin.x == viewer.badgeAt.x && origin.y == viewer.badgeAt.y,
                    "FPS position");
            require(!IsWindowVisible(parent), "host test should stay hidden");
            stream_renderer_flush(1);
            stream_renderer_fence fence{STREAM_RENDERER_FLAG_FENCE, ++fenceId};
            require(!stream_renderer_create_fence(&fence), "post fence");
            auto deadline = GetTickCount64() + 2500;
            for (;;) {
                {
                    std::lock_guard<std::mutex> guard(gpu.lock);
                    if (gpu.complete.erase(fenceId))
                        break;
                }
                require(GetTickCount64() < deadline, "post did not finish");
                viewer.pump(src, mutex);
                Sleep(1);
            }
            printf("PASS GPU window %ldx%ld at %ld,%ld\n", actual.right - actual.left,
                   actual.bottom - actual.top, actual.left, actual.top);
        };
        verify();
        verify();
        require(setups == 1, "redundant setup");
        for (SIZE size : {SIZE{850, 670}, SIZE{1090, 430}}) {
            SetWindowPos(parent, nullptr, 36, 52, size.cx, size.cy, SWP_NOZORDER | SWP_NOACTIVATE);
            verify();
        }
        RECT original{};
        GetWindowRect(parent, &original);
        SendMessageW(parent, WM_KEYDOWN, VK_F11, 1);
        SendMessageW(parent, WM_KEYDOWN, VK_F11, (1L << 30) | 1);
        SendMessageW(parent, WM_KEYUP, VK_F11, 0);
        require(viewer.fullscreen && viewer.controls.events.empty(), "F11 repeat or guest input");
        verify();
        MONITORINFO monitor{sizeof(MONITORINFO)};
        RECT bounds{};
        GetWindowRect(parent, &bounds);
        require(GetMonitorInfoW(MonitorFromWindow(parent, MONITOR_DEFAULTTONEAREST), &monitor) &&
                    EqualRect(&bounds, &monitor.rcMonitor), "fullscreen monitor");
        SendMessageW(parent, WM_KEYDOWN, VK_F11, 1);
        SendMessageW(parent, WM_KEYUP, VK_F11, 0);
        verify();
        GetWindowRect(parent, &bounds);
        require(!viewer.fullscreen && EqualRect(&bounds, &original), "window restore");
        stream_renderer_resource_unref(1);
        gpu.stop();
        return 0;
    } catch (const std::exception &e) {
        fprintf(stderr, "FAIL %s\n", e.what());
        gpu.stop();
        return 1;
    }
}
