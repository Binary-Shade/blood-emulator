// CPU copy of the last flushed DRM scanout. The UI never reads guest memory.
struct Scanout {
    U width = 0, height = 0;
    std::vector<U> pixels;
    Q generation = 0;
    // Finished guest frames. generation also counts page flips and resizes.
    Q frames = 0;
    void save(const std::filesystem::path &path) const {
        if (pixels.empty())
            return;
        auto temp = path;
        temp += ".tmp";
        std::ofstream file(temp, std::ios::binary);
        file << "P6\n" << width << " " << height << "\n255\n";
        std::vector<B> row(3 * width);
        for (U y = 0; y < height; ++y) {
            for (U x = 0; x < width; ++x) {
                U pixel = pixels[y * width + x];
                row[x * 3] = B(pixel >> 16);
                row[x * 3 + 1] = B(pixel >> 8);
                row[x * 3 + 2] = B(pixel);
            }
            file.write(reinterpret_cast<const char *>(row.data()), row.size());
        }
        file.close();
        require(file && MoveFileExW(temp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING),
                "save scanout");
    }
    void resize(U w, U h) {
        width = w;
        height = h;
        pixels.assign(size_t(w) * h, 0);
        ++generation;
    }
};

// Frames per second over about the last second, updated four times a second.
struct FpsMeter {
    using Clock = std::chrono::steady_clock;
    std::deque<std::pair<Clock::time_point, Q>> samples;
    U value = 0;
    bool update(Q frames, Clock::time_point now) {
        if (!samples.empty() && now - samples.back().first < std::chrono::milliseconds(250))
            return false;
        samples.emplace_back(now, frames);
        while (samples.size() > 2 && now - samples[1].first >= std::chrono::seconds(1))
            samples.pop_front();
        double seconds = std::chrono::duration<double>(now - samples.front().first).count();
        U rate = seconds > 0 ? U((frames - samples.front().second) / seconds + 0.5) : 0;
        std::swap(rate, value);
        return rate != value;
    }
};

#include "ui.h"
#include "toolbar.h"
struct Viewer {
    Toolbar toolbar;
    HWND hwnd{};
    bool nativeGpu = false;
    bool fullscreen = false;
    LONG_PTR savedStyle = 0;
    WINDOWPLACEMENT placement{sizeof(WINDOWPLACEMENT)};
    RECT nativeBounds{};
    using SetupWindow = void (*)(void *, int, int, int, int, int, int);
    SetupWindow setupWindow = nullptr;
    bool showFps = false;
    HWND badge{};
    POINT badgeAt{};
    int badgeSize = 0;
    FpsMeter fps;
    bool starting = false; // Until Android shows its first picture
    HWND gpuWindow{};      // Created by gfxstream, hidden while starting
    ULONGLONG nextStep = 0;
    HICON bigIcon{}, smallIcon{}, ring{};
    int dpi = 96;
    Scanout frame;
    bool closed = false;
    Input controls;
    Keymap keys;
    std::string status; // Shown in the title instead of the key state
    bool captured = false;
    std::vector<std::filesystem::path> dropped;
    HDC back{};
    HBITMAP bitmap{};
    HGDIOBJ original{};
    int backWidth = 0, backHeight = 0;
    bool painted = false;
    static RECT fit(RECT box, U width, U height) {
        int w = box.right, ht = MulDiv(w, height, width);
        if (ht > box.bottom) {
            ht = box.bottom;
            w = MulDiv(ht, width, height);
        }
        LONG l = (box.right - w) / 2, t = (box.bottom - ht) / 2;
        return {l, t, l + w, t + ht};
    }
    // Ring, text and a quiet moving line. There is no percentage because Android does not report one.
    RECT startArea(const RECT &box) const {
        int w = ui::scaled(260, dpi), h = ui::scaled(240, dpi);
        LONG l = (box.right - w) / 2, t = (box.bottom - h) / 2;
        return {l, t, l + w, t + h};
    }
    void paintStart(HDC dc, const RECT &box) {
        auto area = startArea(box);
        ui::Canvas c(area.right - area.left, area.bottom - area.top);
        RECT all{0, 0, c.width, c.height};
        ui::fill(c.dc, all, ui::surface);
        int size = ui::scaled(128, dpi);
        if (!ring)
            ring = ui::icon(size);
        DrawIconEx(c.dc, (c.width - size) / 2, 0, ring, size, size, 0, nullptr, DI_NORMAL);
        auto font = ui::font(16, dpi);
        auto old = SelectObject(c.dc, font);
        SetTextColor(c.dc, ui::text);
        RECT label{0, size + ui::scaled(24, dpi), c.width, size + ui::scaled(54, dpi)};
        DrawTextW(c.dc, L"Starting Android...", -1, &label, DT_CENTER | DT_SINGLELINE | DT_VCENTER);
        SelectObject(c.dc, old);
        DeleteObject(font);
        int length = ui::scaled(160, dpi), part = length / 4, y = size + ui::scaled(74, dpi), left = (c.width - length) / 2;
        RECT track{left, y, left + length, y + std::max(2, ui::scaled(2, dpi))};
        ui::fill(c.dc, track, ui::line);
        double phase = double(GetTickCount64() % 1600) / 1600;
        int x = int((length + part) * phase) - part;
        RECT bar{left + std::max(0, x), track.top, left + std::min(length, x + part), track.bottom};
        ui::fill(c.dc, bar, ui::red);
        c.show(dc, area.left, area.top);
        ExcludeClipRect(dc, area.left, area.top, area.right, area.bottom);
        ui::fill(dc, box, ui::surface);
    }
    void endStart() {
        starting = false;
        if (gpuWindow)
            ShowWindowAsync(gpuWindow, SW_SHOWNA);
        InvalidateRect(hwnd, nullptr, FALSE);
    }
    void toggleFullscreen() {
        if (!fullscreen) {
            MONITORINFO info{sizeof(MONITORINFO)};
            if (!GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &info) ||
                !GetWindowPlacement(hwnd, &placement))
                return;
            savedStyle = GetWindowLongPtrW(hwnd, GWL_STYLE);
            if (!(savedStyle & WS_VISIBLE))
                placement.showCmd = SW_HIDE;
            if (IsZoomed(hwnd))
                ShowWindow(hwnd, SW_RESTORE);
            SetWindowLongPtrW(hwnd, GWL_STYLE, (savedStyle & ~(WS_OVERLAPPEDWINDOW | WS_MAXIMIZE)) |
                                                  WS_POPUP);
            const RECT &r = info.rcMonitor;
            fullscreen = true;
            if (SetWindowPos(hwnd, nullptr, r.left, r.top, r.right - r.left, r.bottom - r.top,
                             SWP_FRAMECHANGED | SWP_NOZORDER | SWP_NOACTIVATE))
                return;
        }
        fullscreen = false;
        SetWindowLongPtrW(hwnd, GWL_STYLE, savedStyle & ~WS_MAXIMIZE);
        SetWindowPlacement(hwnd, &placement);
        SetWindowPos(hwnd, nullptr, 0, 0, 0, 0,
                     SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    }
    // Call outside the window procedure and the bus lock. gfxstream may wait for
    // outstanding posts and send synchronous messages while moving its child HWND.
    void syncNativeWindow() {
        RECT area{};
        if (!setupWindow || closed || IsIconic(hwnd) || !GetClientRect(hwnd, &area))
            return;
        RECT box = fit(toolbar.picture(area, fullscreen), controls.width, controls.height);
        if (IsRectEmpty(&box) || EqualRect(&box, &nativeBounds))
            return;
        setupWindow(hwnd, box.left, box.top, box.right - box.left, box.bottom - box.top,
                    controls.width, controls.height);
        nativeBounds = box;
        if (starting && !gpuWindow) {
            EnumChildWindows(hwnd, [](HWND child, LPARAM self) -> BOOL {
                wchar_t kind[32]{};
                GetClassNameW(child, kind, 32);
                if (_wcsicmp(kind, L"Button") == 0)
                    return TRUE;
                reinterpret_cast<Viewer *>(self)->gpuWindow = child;
                return FALSE;
            }, LPARAM(this));
            if (gpuWindow)
                ShowWindowAsync(gpuWindow, SW_HIDE);
        }
        InvalidateRect(hwnd, nullptr, FALSE);
    }
    void pointer(Q id, bool down, POINT p) {
        if (!down) {
            controls.touch(id, false, 0, 0);
            return;
        }
        RECT area{};
        GetClientRect(hwnd, &area);
        auto box = fit(toolbar.picture(area, fullscreen), frame.width ? frame.width : controls.width,
                       frame.height ? frame.height : controls.height);
        if (box.right <= box.left || box.bottom <= box.top)
            return;
        if (!PtInRect(&box, p) &&
            std::find(controls.contacts.begin(), controls.contacts.end(), id) == controls.contacts.end())
            return;
        controls.touch(id, true,
                       U(std::max(0L, p.x - box.left)) * controls.width / (box.right - box.left),
                       U(std::max(0L, p.y - box.top)) * controls.height / (box.bottom - box.top));
    }
    static H keyCode(LPARAM lp) {
        H scan = H((lp >> 16) & 255);
        if (!(lp & (1 << 24)))
            return (scan <= 83 || scan == 87 || scan == 88) ? scan : 0;
        switch (scan) {
        case 28:
            return 96;
        case 29:
            return 97;
        case 53:
            return 98;
        case 56:
            return 100;
        case 71:
            return 102;
        case 72:
            return 103;
        case 73:
            return 104;
        case 75:
            return 105;
        case 77:
            return 106;
        case 79:
            return 107;
        case 80:
            return 108;
        case 81:
            return 109;
        case 82:
            return 110;
        case 83:
            return 111;
        default:
            return 0;
        }
    }
    static void paint(HDC dc, RECT box, const Scanout &image) {
        FillRect(dc, &box, (HBRUSH)GetStockObject(BLACK_BRUSH));
        if (image.pixels.empty() || box.right <= 0 || box.bottom <= 0)
            return;
        BITMAPINFO info{};
        auto &h = info.bmiHeader;
        h.biSize = sizeof h;
        h.biWidth = image.width;
        h.biHeight = -LONG(image.height);
        h.biPlanes = 1;
        h.biBitCount = 32;
        h.biCompression = BI_RGB;
        auto rect = fit(box, image.width, image.height);
        int w = rect.right - rect.left, ht = rect.bottom - rect.top;
        // HALFTONE looks smoother but took about 14 ms per frame here instead of 2 ms.
        SetStretchBltMode(dc, COLORONCOLOR);
        StretchDIBits(dc, (box.right - w) / 2, (box.bottom - ht) / 2, w, ht, 0, 0, image.width,
                      image.height, image.pixels.data(), &info, DIB_RGB_COLORS, SRCCOPY);
    }
    static SIZE drawFps(HDC dc, int x, int y, int size, U value) {
        SIZE box{};
        auto font = CreateFontW(-size, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                                OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, NONANTIALIASED_QUALITY,
                                FIXED_PITCH | FF_MODERN, L"Consolas");
        if (!font)
            return box;
        auto old = SelectObject(dc, font);
        SetBkColor(dc, RGB(0, 0, 0));
        SetTextColor(dc, RGB(0, 255, 0));
        auto text = L" FPS " + std::to_wstring(value) + L" ";
        GetTextExtentPoint32W(dc, text.c_str(), int(text.size()), &box);
        TextOutW(dc, x, y, text.c_str(), int(text.size()));
        SelectObject(dc, old);
        DeleteObject(font);
        return box;
    }
    static void paintFps(HDC dc, RECT box, const Scanout &image, U value) {
        auto area = image.width && image.height ? fit(box, image.width, image.height) : box;
        drawFps(dc, area.left, area.top, fpsSize(area), value);
    }
    static int fpsSize(RECT area) {
        return std::max(14L, (area.bottom - area.top) / 32);
    }
    // The graphics card presents straight to the window, over anything GDI draws there. So the
    // number gets its own small window on top. Mouse and touch input pass through it.
    void updateBadge(bool changed) {
        RECT area{};
        GetClientRect(hwnd, &area);
        POINT at{0, 0};
        ClientToScreen(hwnd, &at);
        if (!badge) {
            badge = CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW,
                                    L"Static", nullptr, WS_POPUP, at.x, at.y, 1, 1, hwnd, nullptr,
                                    GetModuleHandleW(nullptr), nullptr);
            if (!badge) {
                showFps = false;
                return;
            }
            changed = true;
        }
        int size = fpsSize(area);
        if (!changed && at.x == badgeAt.x && at.y == badgeAt.y && size == badgeSize)
            return;
        auto screen = GetDC(nullptr);
        auto dc = CreateCompatibleDC(screen);
        int width = size * 8, height = size * 2;
        auto image = CreateCompatibleBitmap(screen, width, height);
        auto old = SelectObject(dc, image);
        SIZE text = drawFps(dc, 0, 0, size, fps.value);
        POINT from{0, 0};
        if (text.cx && text.cx <= width && text.cy <= height &&
            UpdateLayeredWindow(badge, screen, &at, &text, dc, &from, 0, nullptr, ULW_OPAQUE)) {
            badgeAt = at;
            badgeSize = size;
            if (!IsIconic(hwnd) && IsWindowVisible(hwnd))
                ShowWindow(badge, SW_SHOWNOACTIVATE);
        }
        SelectObject(dc, old);
        DeleteObject(image);
        DeleteDC(dc);
        ReleaseDC(nullptr, screen);
    }
    // Draw the whole picture off screen, then copy it to the window in one step. Drawing straight
    // to the window shows its black background between frames, which looks like flicker.
    void present(HDC dc, RECT box) {
        int w = box.right, h = box.bottom;
        if (w <= 0 || h <= 0)
            return;
        if (!back || w != backWidth || h != backHeight) {
            dropBack();
            back = CreateCompatibleDC(dc);
            bitmap = back ? CreateCompatibleBitmap(dc, w, h) : nullptr;
            if (!bitmap) {
                dropBack();
                paint(dc, box, frame);
                return;
            }
            original = SelectObject(back, bitmap);
            backWidth = w;
            backHeight = h;
            painted = false;
        }
        if (!painted) {
            paint(back, box, frame);
            if (showFps)
                paintFps(back, box, frame, fps.value);
            painted = true;
        }
        BitBlt(dc, 0, 0, w, h, back, 0, 0, SRCCOPY);
    }
    void dropBack() {
        if (original)
            SelectObject(back, original);
        if (bitmap)
            DeleteObject(bitmap);
        if (back)
            DeleteDC(back);
        back = nullptr;
        bitmap = nullptr;
        original = nullptr;
    }
    static LRESULT CALLBACK proc(HWND win, UINT msg, WPARAM wp, LPARAM lp) {
        if (msg == WM_NCCREATE) {
            auto cs = reinterpret_cast<CREATESTRUCTW *>(lp);
            SetWindowLongPtrW(win, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
        }
        auto self = reinterpret_cast<Viewer *>(GetWindowLongPtrW(win, GWLP_USERDATA));
        if (self) {
            auto &input = self->controls;
            switch (msg) {
            case WM_SIZE:
                self->toolbar.layout(win, self->fullscreen);
                break;
            case WM_DRAWITEM:
                self->toolbar.draw(*reinterpret_cast<const DRAWITEMSTRUCT *>(lp));
                return TRUE;
            case WM_DPICHANGED: {
                self->useDpi(HIWORD(wp));
                auto &r = *reinterpret_cast<const RECT *>(lp);
                if (!self->fullscreen)
                    SetWindowPos(win, nullptr, r.left, r.top, r.right - r.left, r.bottom - r.top,
                                 SWP_NOZORDER | SWP_NOACTIVATE);
                self->toolbar.layout(win, self->fullscreen);
                InvalidateRect(win, nullptr, FALSE);
                return 0;
            }
            case WM_COMMAND: {
                auto &bar = self->toolbar;
                int id = int(LOWORD(wp)) - Toolbar::first;
                if (id < 0 || id >= Toolbar::Count || !bar.enabled || HIWORD(wp) != BN_CLICKED ||
                    HWND(lp) != bar.buttons[id])
                    break;
                if (id <= Toolbar::Softer) {
                    constexpr H codes[] = {158, 172, 580, 115, 114};
                    input.key(codes[id], true);
                    input.key(codes[id], false);
                } else if (id == Toolbar::Fullscreen)
                    self->toggleFullscreen();
                else if (id == Toolbar::Keys) {
                    self->keys.toggle(input);
                    self->retitle();
                    self->syncCapture();
                } else if (bar.requests.size() < 32)
                    bar.requests.push_back(Toolbar::Action(id));
                return 0;
            }
            case WM_KEYDOWN:
            case WM_KEYUP:
                if (wp == VK_F11) {
                    if (msg == WM_KEYDOWN && !(lp & (1L << 30)))
                        self->toggleFullscreen();
                    return 0;
                }
                if (wp == VK_F9 && !self->keys.folder.empty()) {
                    if (msg == WM_KEYDOWN && !(lp & (1L << 30))) {
                        self->keys.toggle(input);
                        self->retitle();
                        self->syncCapture();
                    }
                    return 0;
                }
                if (!self->keys.key(UINT(wp), msg == WM_KEYDOWN, input, Keymap::Clock::now()))
                    input.key(keyCode(lp), msg == WM_KEYDOWN);
                self->syncCapture();
                return 0;
            case WM_SYSKEYDOWN:
            case WM_SYSKEYUP:
                if (self->keys.key(UINT(wp), msg == WM_SYSKEYDOWN, input, Keymap::Clock::now()))
                    return 0;
                break;
            case WM_KILLFOCUS:
                self->keys.clear(input);
                input.release();
                self->syncCapture();
                break;
            case WM_CAPTURECHANGED:
                input.touch(1, false, 0, 0);
                break;
            case WM_INPUT: {
                RAWINPUT raw{};
                UINT size = sizeof raw;
                if (self->keys.aiming &&
                    GetRawInputData(reinterpret_cast<HRAWINPUT>(lp), RID_INPUT, &raw, &size,
                                    sizeof(RAWINPUTHEADER)) != UINT(-1) &&
                    raw.header.dwType == RIM_TYPEMOUSE && !(raw.data.mouse.usFlags & MOUSE_MOVE_ABSOLUTE))
                    self->keys.look(raw.data.mouse.lLastX, raw.data.mouse.lLastY, input, Keymap::Clock::now());
                break;
            }
            case WM_MBUTTONDOWN:
            case WM_MBUTTONUP:
                self->keys.key(VK_MBUTTON, msg == WM_MBUTTONDOWN, input, Keymap::Clock::now());
                self->syncCapture();
                return 0;
            case WM_LBUTTONDOWN:
            case WM_MOUSEMOVE:
            case WM_LBUTTONUP:
                if (self->keys.aiming) {
                    if (msg != WM_MOUSEMOVE)
                        self->keys.key(VK_LBUTTON, msg == WM_LBUTTONDOWN, input, Keymap::Clock::now());
                    return 0;
                }
                // Ignore compatibility mouse events generated from WM_TOUCH.
                if ((GetMessageExtraInfo() & 0xffffff80) == 0xff515700)
                    return 0;
                if (msg == WM_MOUSEMOVE && GetCapture() != win)
                    return 0;
                if (msg == WM_LBUTTONDOWN)
                    SetCapture(win);
                self->pointer(1, msg != WM_LBUTTONUP, {short(LOWORD(lp)), short(HIWORD(lp))});
                if (msg == WM_LBUTTONUP && GetCapture() == win)
                    ReleaseCapture();
                return 0;
            case WM_RBUTTONDOWN:
            case WM_RBUTTONUP:
                if (self->keys.aiming)
                    self->keys.key(VK_RBUTTON, msg == WM_RBUTTONDOWN, input, Keymap::Clock::now());
                else
                    input.key(158, msg == WM_RBUTTONDOWN);
                return 0;
            case WM_TOUCH: {
                TOUCHINPUT points[64]{};
                auto handle = reinterpret_cast<HTOUCHINPUT>(lp);
                UINT count = LOWORD(wp);
                if (count <= 64 && GetTouchInputInfo(handle, count, points, sizeof(TOUCHINPUT))) {
                    for (UINT i = 0; i < count; i++) {
                        auto &pt = points[i];
                        POINT p{pt.x / 100, pt.y / 100};
                        ScreenToClient(win, &p);
                        self->pointer(Q(pt.dwID) + 2, !(pt.dwFlags & TOUCHEVENTF_UP), p);
                    }
                }
                CloseTouchInputHandle(handle);
                return 0;
            }
            }
        }
        if (self && msg == WM_CLOSE) {
            self->closed = true;
            return 0;
        }
        if (self && msg == WM_DROPFILES) {
            auto drop = reinterpret_cast<HDROP>(wp);
            for (UINT i = 0, count = DragQueryFileW(drop, UINT(-1), nullptr, 0); i < count; ++i) {
                std::wstring name(DragQueryFileW(drop, i, nullptr, 0) + 1, L' ');
                name.resize(DragQueryFileW(drop, i, name.data(), UINT(name.size())));
                self->dropped.push_back(name);
            }
            DragFinish(drop);
            return 0;
        }
        if (self && msg == WM_QUERYENDSESSION) {
            // Windows waits and shows this text until we exit.
            ShutdownBlockReasonCreate(win, L"Android is saving and shutting down");
            self->closed = true;
            return FALSE;
        }
        if (self && msg == WM_PAINT) {
            PAINTSTRUCT ps{};
            auto dc = BeginPaint(win, &ps);
            RECT r{};
            GetClientRect(win, &r);
            auto box = self->toolbar.picture(r, self->fullscreen);
            if (self->toolbar.enabled && !self->fullscreen) {
                self->toolbar.paint(dc, r);
                IntersectClipRect(dc, box.left, box.top, box.right, box.bottom);
            }
            if (self->starting)
                self->paintStart(dc, box);
            else if (!self->nativeGpu)
                self->present(dc, box);
            else
                FillRect(dc, &ps.rcPaint, static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)));
            EndPaint(win, &ps);
            return 0;
        }
        if (msg == WM_ERASEBKGND)
            return 1;
        return DefWindowProcW(win, msg, wp, lp);
    }
    void useDpi(int value) {
        dpi = value > 0 ? value : 96;
        toolbar.setDpi(dpi);
        for (auto icon : {bigIcon, smallIcon, ring})
            if (icon) DestroyIcon(icon);
        ring = nullptr;
        bigIcon = ui::icon(GetSystemMetricsForDpi(SM_CXICON, dpi));
        smallIcon = ui::icon(GetSystemMetricsForDpi(SM_CXSMICON, dpi));
        if (hwnd) {
            SendMessageW(hwnd, WM_SETICON, ICON_BIG, LPARAM(bigIcon));
            SendMessageW(hwnd, WM_SETICON, ICON_SMALL, LPARAM(smallIcon));
        }
    }
    void open(U w, U h, bool show = true) {
        useDpi(int(GetDpiForSystem()));
        WNDCLASSW cls{};
        cls.style = CS_HREDRAW | CS_VREDRAW;
        cls.lpfnWndProc = proc;
        cls.hInstance = GetModuleHandleW(nullptr);
        cls.lpszClassName = L"BloodVirtioScanout";
        cls.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
        require(RegisterClassW(&cls) || GetLastError() == ERROR_CLASS_ALREADY_EXISTS, "window class");
        RECT area{};
        SystemParametersInfoW(SPI_GETWORKAREA, 0, &area, 0);
        // Fit the whole window, with its frame and toolbar, into the area the taskbar leaves free.
        RECT r{};
        AdjustWindowRectExForDpi(&r, WS_OVERLAPPEDWINDOW, FALSE, 0, dpi);
        const int bar = toolbar.enabled ? toolbar.width : 0, frameW = r.right - r.left + bar, frameH = r.bottom - r.top;
        const int freeW = area.right - area.left, freeH = area.bottom - area.top;
        const double scale = std::max(0.1, std::min({1., (0.96 * freeW - frameW) / w, (0.96 * freeH - frameH) / h}));
        const int fullW = int(w * scale) + frameW, fullH = int(h * scale) + frameH;
        // Exclude the Vulkan child from the parent DC when clearing letterbox bars.
        hwnd = CreateWindowExW(0, cls.lpszClassName, L"Blood Emulator",
                               WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
                               area.left + (freeW - fullW) / 2, area.top + (freeH - fullH) / 2, fullW, fullH, nullptr,
                               nullptr, cls.hInstance, this);
        require(hwnd != nullptr, "create scanout window");
        controls.live = true;
        controls.width = w;
        controls.height = h;
        RegisterTouchWindow(hwnd, 0);
        useDpi(int(GetDpiForWindow(hwnd)));
        ui::darkCaption(hwnd);
        if (toolbar.enabled) toolbar.create(hwnd);
        if (show) {
            ShowWindow(hwnd, SW_SHOWNORMAL);
            if (!IsWindowVisible(hwnd))
                ShowWindow(hwnd, SW_SHOW);
            require(IsWindowVisible(hwnd), "show scanout window");
        }
    }
    // While aiming, Windows hides the pointer, keeps it in the window and reports raw movement.
    void syncCapture() {
        if (captured == keys.aiming)
            return;
        captured = keys.aiming;
        RAWINPUTDEVICE mouse{1, 2, DWORD(captured ? 0 : RIDEV_REMOVE), captured ? hwnd : nullptr};
        if (!RegisterRawInputDevices(&mouse, 1, sizeof mouse) && captured) {
            keys.clear(controls);
            captured = false;
            return;
        }
        if (captured) {
            if (GetCapture() == hwnd)
                ReleaseCapture();
            RECT area{};
            GetClientRect(hwnd, &area);
            MapWindowPoints(hwnd, nullptr, reinterpret_cast<POINT *>(&area), 2);
            ClipCursor(&area);
        } else
            ClipCursor(nullptr);
        ShowCursor(!captured);
        retitle();
    }
    void retitle() {
        toolbar.keysOn = keys.enabled && keys.active >= 0;
        if (toolbar.buttons[Toolbar::Keys])
            InvalidateRect(toolbar.buttons[Toolbar::Keys], nullptr, FALSE);
        auto text = status.empty() ? keys.title() : status;
        int n = MultiByteToWideChar(CP_UTF8, 0, text.data(), int(text.size()), nullptr, 0);
        std::wstring wide(n, L' ');
        MultiByteToWideChar(CP_UTF8, 0, text.data(), int(text.size()), wide.data(), n);
        SetWindowTextW(hwnd, (L"Blood Emulator" + (n ? L" - " + wide : L"")).c_str());
    }
    void pump(Scanout &src, std::mutex &mutex, const std::string *front = nullptr) {
        bool changed = false, known = false, first = false;
        std::string app;
        {
            std::unique_lock<std::mutex> guard(mutex, std::try_to_lock);

            first = guard && starting && src.frames > 0;
            if (guard && frame.generation != src.generation) {
                frame = src;
                painted = false;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            if (guard && front && !keys.folder.empty()) {
                known = true;
                app = *front;
            }
            if (guard && showFps && fps.update(src.frames, FpsMeter::Clock::now())) {
                changed = true;
                painted = false;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
        }
        MSG msg{};
        while (PeekMessageW(&msg, hwnd, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        // Hints are windows of their own. Their timers need messages too.
        while (toolbar.tip && PeekMessageW(&msg, toolbar.tip, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        if (first)
            endStart();
        else if (starting && GetTickCount64() >= nextStep) {
            nextStep = GetTickCount64() + 30;
            RECT area{};
            GetClientRect(hwnd, &area);
            area = startArea(toolbar.picture(area, fullscreen));
            area.top += ui::scaled(128 + 70, dpi);
            InvalidateRect(hwnd, &area, FALSE);
        }
        if (!keys.folder.empty() &&
            keys.update(controls, known ? &app : nullptr, Keymap::Clock::now()))
            retitle();
        syncCapture();
        if (nativeGpu && !closed && !IsIconic(hwnd)) {
            syncNativeWindow();
            if (showFps && !starting)
                updateBadge(changed);
        }
    }
    ~Viewer() {
        if (captured) {
            ClipCursor(nullptr);
            ShowCursor(TRUE);
        }
        if (hwnd)
            DestroyWindow(hwnd);
        for (auto icon : {bigIcon, smallIcon, ring})
            if (icon) DestroyIcon(icon);
        dropBack();
    }
};
