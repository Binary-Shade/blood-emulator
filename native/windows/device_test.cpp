#include "virtio.h"
#include <atomic>
#include <chrono>
#include <iostream>
#include <thread>
using namespace vio;
template <class F> void rejected(F fn) {
    try {
        fn();
    } catch (const std::runtime_error &) {
        return;
    }
    throw std::runtime_error("expected rejection");
}
static void testPreferences() {
    auto dir = std::filesystem::temp_directory_path() /
        ("blood-settings-" + std::to_string(GetCurrentProcessId()) + "-" + std::to_string(GetTickCount64()));
    require(std::filesystem::create_directory(dir), "test settings directory");
    auto file = dir / "machine.cfg", backup = dir / "machine.cfg.bak";
    std::ofstream(file) << "# keep me\nkernel=kernel\ninitrd=initrd\ncmdline=abc\n"
                        << "audio=09\nconsole=0c,console.log\nram_mib=auto\n";
    Preferences before(dir);
    Preferences::Values fields{"1280x720","90","4","auto","Off"};
    before.save(fields);
    Machine first(dir);
    require(!first.audioSlot && first.width == 1280 && first.density == 160 && !first.bytes &&
            first.refresh == 90 && first.cpus == 4 && Preferences::read(backup) == before.original,
            "save settings and backup");
    rejected([&] { before.save(fields); });
    Preferences second(dir);
    require(second.slot == "09", "preserve audio slot");
    second.slot = "0b";
    fields[4] = "On"; // 0b is occupied by the input device. Parser must reject it.
    rejected([&] { second.save(fields); });
    require(Preferences::read(file) == second.original, "invalid settings changed file");
    second.slot = "09";
    fields[0] = "1600x900";
    second.save(fields);
    Machine saved(dir);
    require(saved.audioSlot == 9 && saved.height == 900 && saved.density == 200 &&
            Preferences::read(backup) == second.original && Preferences::read(file).find("# keep me") == 0,
            "restore sound and replace backup");
    Settings dialog;
    dialog.dir = dir;
    auto original = Preferences::read(file);
    for (int command : {IDCANCEL, IDOK}) {
        dialog.open(false);
        for (int i = 0; i < 200 && !dialog.window && !dialog.finished; ++i) Sleep(10);
        HWND w = dialog.window;
        require(w != nullptr, "open settings");
        SendDlgItemMessageW(w, 100, CB_SETCURSEL, 2, 0);
        SendDlgItemMessageW(w, 104, CB_SETCURSEL, 1, 0);
        PostMessageW(w, WM_COMMAND, command, 0);
        for (int i = 0; i < 200 && !dialog.finished; ++i) Sleep(10);
        require(dialog.finished, "settings action");
        if (command == IDCANCEL)
            require(Preferences::read(file) == original, "cancel settings");
        else {
            Machine updated(dir);
            require(updated.height == 1080 && updated.density == 240 && !updated.audioSlot &&
                    Preferences::read(backup) == original, "settings window round trip");
        }
    }
    std::filesystem::remove(file);
    std::filesystem::remove(backup);
    std::filesystem::remove(dir);
}
static void testToolbar() {
    Viewer win;
    win.toolbar.enabled = true;
    win.open(800, 450, false);
    RECT r{};
    GetClientRect(win.hwnd, &r);
    auto picture = win.toolbar.picture(r, false);
    require(picture.right == r.right - win.toolbar.width, "toolbar width");
    win.pointer(1, true, {r.right - 2, 20});
    require(win.controls.events.empty(), "toolbar excluded from touch");
    SendMessageW(win.toolbar.buttons[Toolbar::Recent], BM_CLICK, 0, 0);
    require(win.controls.events.size() == 4 && win.controls.events.front().code == 580 &&
            win.controls.events[2].value == 0, "toolbar key press and release");
    win.toggleFullscreen();
    require(win.toolbar.picture(r, true).right == r.right &&
            !(GetWindowLongW(win.toolbar.buttons[0], GWL_STYLE) & WS_VISIBLE), "hide toolbar");
    win.toggleFullscreen();
    require(GetWindowLongW(win.toolbar.buttons[0], GWL_STYLE) & WS_VISIBLE, "restore toolbar");
}
// Every symbol must exist at every size, otherwise a button is empty.
static void testLook() {
    for (int size : ui::Symbols::sizes)
        for (int i = 0; i < ui::Symbols::count; ++i) {
            ui::Canvas c(64, 64);
            ui::fill(c.dc, {0, 0, 64, 64}, ui::surface);
            ui::Symbols::draw(c, i, size, ui::text);
            auto dark = c.pixels[0];
            int used = int(std::count_if(c.pixels, c.pixels + 64 * 64, [&](DWORD p) { return p != dark; }));
            require(used > 20 && used < size * size, "toolbar symbol");
        }
    auto icon = ui::icon(128);
    require(icon != nullptr, "application icon");
    DestroyIcon(icon);
    require(Settings::label(0, L"1920x1080") == L"1920 \x00d7 1080" && Settings::label(1, L"120") == L"120 Hz" &&
                Settings::label(3, L"4096") == L"4 GB" && Settings::label(3, L"3584") == L"3584 MB" &&
                Settings::label(3, L"Auto") == L"Auto",
            "settings labels");
    for (int dpi : {96, 120, 144, 192}) {
        Viewer win;
        win.toolbar.enabled = true;
        win.open(800, 450, false);
        win.useDpi(dpi);
        win.toolbar.layout(win.hwnd, false);
        RECT all{}, last{};
        GetClientRect(win.hwnd, &all);
        GetWindowRect(win.toolbar.buttons[Toolbar::Count - 1], &last);
        MapWindowPoints(nullptr, win.hwnd, reinterpret_cast<POINT *>(&last), 2);
        require(win.toolbar.width == MulDiv(48, dpi, 96) && last.bottom <= all.bottom && last.right == all.right,
                "toolbar fits the window");
    }
    {
        Viewer bar;
        bar.toolbar.enabled = true;
        bar.open(800, 450, false);
        SetWindowPos(bar.hwnd, HWND_BOTTOM, -6000, 0, 0, 0, SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
        auto button = bar.toolbar.buttons;
        SendMessageW(button[0], WM_MOUSEMOVE, 0, 0);
        for (int i = 0; i < 3; ++i) UpdateWindow(button[i]);
        SendMessageW(button[1], WM_MOUSEMOVE, 0, 0);
        require(bar.toolbar.hot == 1 && GetUpdateRect(button[0], nullptr, FALSE) &&
                    GetUpdateRect(button[1], nullptr, FALSE) && !GetUpdateRect(button[2], nullptr, FALSE),
                "old button goes dark when the mouse moves on");
        SendMessageW(button[0], WM_MOUSELEAVE, 0, 0);
        require(bar.toolbar.hot == 1, "late leave keeps the new button lit");
    }
    {
        Viewer large;
        large.toolbar.enabled = true;
        large.open(3840, 2160, false);
        RECT work{}, r{}, both{};
        SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
        GetWindowRect(large.hwnd, &r);
        require(IntersectRect(&both, &work, &r) && EqualRect(&both, &r), "window stays clear of the taskbar");
    }
    Viewer win;
    win.starting = true;
    win.open(800, 450, false);
    Scanout source;
    std::mutex mutex;
    win.pump(source, mutex);
    require(win.starting, "start screen waits for Android");
    source.frames = 1;
    win.pump(source, mutex);
    require(!win.starting, "start screen ends with the first picture");
}
// Pictures of the real windows for a look at the design. Drawn outside the screen, without taking the focus.
static void uiPictures(const std::filesystem::path &bundle, const std::filesystem::path &out) {
    auto save = [&](HWND w, const wchar_t *name) {
        RECT r{};
        GetWindowRect(w, &r);
        ui::Canvas c(r.right - r.left, r.bottom - r.top);
        PrintWindow(w, c.dc, 2);
        GdiFlush();
        BITMAPFILEHEADER head{0x4d42, DWORD(54 + 4 * c.width * c.height), 0, 0, 54};
        BITMAPINFOHEADER info{sizeof info, c.width, -c.height, 1, 32};
        std::ofstream f(out / name, std::ios::binary);
        f.write(reinterpret_cast<char *>(&head), sizeof head).write(reinterpret_cast<char *>(&info), sizeof info);
        f.write(reinterpret_cast<char *>(c.pixels), 4ll * c.width * c.height);
    };
    auto settle = [] {
        MSG m{};
        for (auto end = GetTickCount64() + 400; GetTickCount64() < end; Sleep(5))
            while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE))
                DispatchMessageW(&m);
    };
    Viewer win;
    win.toolbar.enabled = win.starting = true;
    win.open(1920, 1080, false);
    RECT r{};
    GetWindowRect(win.hwnd, &r);
    SetWindowPos(win.hwnd, HWND_BOTTOM, -6000, 0, 0, 0, SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    win.toolbar.keysOn = true;
    win.toolbar.hot = Toolbar::Capture;
    InvalidateRect(win.toolbar.buttons[Toolbar::Keys], nullptr, FALSE);
    InvalidateRect(win.toolbar.buttons[Toolbar::Capture], nullptr, FALSE);
    settle();
    save(win.hwnd, L"start.bmp");
    SetWindowPos(win.hwnd, nullptr, 0, 0, 720, 410, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    settle();
    save(win.hwnd, L"start-small.bmp");
    Settings dialog;
    dialog.dir = bundle;
    dialog.open(false);
    for (int i = 0; i < 200 && !dialog.window; ++i) Sleep(10);
    require(dialog.window != nullptr, "settings window");
    SetWindowPos(dialog.window, HWND_BOTTOM, -6000, 0, 0, 0, SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    Sleep(400);
    save(dialog.window, L"settings.bmp");
}
static void testViewer() {
    Input in;
    in.live = true;
    in.width = 1280;
    in.height = 720;
    in.touch(1, true, 1281, 721);
    in.touch(2, true, 120, 60);
    in.touch(1, false, 0, 0);
    in.release();
    require(in.events.size() == 18 && in.events[0].code == 330 && in.events[3].value == 1279 &&
                in.events[4].value == 719 && in.events[6].value == 1 && in.events[16].code == 330 &&
                !in.events[16].value,
            "two contact release");
    auto dc = CreateCompatibleDC(nullptr);
    BITMAPINFO info{};
    auto &h = info.bmiHeader;
    h.biSize = sizeof h;
    h.biWidth = 4;
    h.biHeight = -4;
    h.biPlanes = 1;
    h.biBitCount = 32;
    void *bits = nullptr;
    auto bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
    require(dc && bitmap && bits, "test DIB");
    auto old = SelectObject(dc, bitmap);
    Scanout frame;
    frame.resize(2, 1);
    frame.pixels = {0xff0000, 0x0000ff};
    Viewer::paint(dc, {0, 0, 4, 4}, frame);
    GdiFlush();
    auto pixels = static_cast<U *>(bits);
    bool ok = !pixels[0] && pixels[4] == 0xff0000 && pixels[11] == 0x0000ff && !pixels[15];
    SelectObject(dc, old);
    DeleteObject(bitmap);
    DeleteDC(dc);
    require(ok, "Win32 scaled scanout with letterboxing");
}
// Watch the visible window from another thread while bright frames change. A black sample is a flash.
static void testFlicker() {
    Viewer viewer;
    viewer.open(1280, 720, false);
    ShowWindow(viewer.hwnd, SW_SHOWNOACTIVATE);
    SetWindowPos(viewer.hwnd, nullptr, 0, 0, 1000, 600, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    RECT box{};
    GetClientRect(viewer.hwnd, &box);
    Scanout source;
    source.resize(1280, 720);
    std::mutex mutex;
    auto show = [&](U pixel) {
        std::fill(source.pixels.begin(), source.pixels.end(), pixel);
        ++source.generation;
        viewer.pump(source, mutex);
    };
    for (int i = 0; i < 5; ++i)
        show(0xffffff);
    GdiFlush();
    std::atomic<bool> done{false};
    std::atomic<U> samples{0}, dark{0};
    std::thread watch([&] {
        auto dc = GetDC(viewer.hwnd);
        while (!done) {
            auto color = GetPixel(dc, box.right / 2, box.bottom / 2);
            if (color != CLR_INVALID) {
                ++samples;
                dark += GetRValue(color) < 128;
            }
        }
        ReleaseDC(viewer.hwnd, dc);
    });
    auto start = std::chrono::steady_clock::now();
    int frames = 0;
    for (; frames < 400; ++frames)
        show(frames & 1 ? 0xffffff : 0xe0e0e0);
    double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    done = true;
    watch.join();
    std::cout << "flicker: " << dark << " dark of " << samples << " samples, " << ms / frames
              << " ms per frame" << std::endl;
    require(samples > 100, "flicker samples");
    require(!dark, "window flashes black between frames");
}
static void testFps() {
    FpsMeter meter;
    FpsMeter::Clock::time_point start{};
    auto run = [&](int from, int to, Q frames, int step) {
        for (int ms = from; ms < to; ms += step)
            meter.update(++frames, start + std::chrono::milliseconds(ms));
        return frames;
    };
    Q frames = run(0, 3000, 0, 20);
    require(meter.value == 50, "FPS at 50");
    frames = run(3000, 6000, frames, 10);
    require(meter.value == 100, "FPS at 100");
    for (int ms = 6000; ms < 8000; ms += 10)
        meter.update(frames, start + std::chrono::milliseconds(ms));
    require(meter.value == 0, "FPS of a still picture");
    auto screen = GetDC(nullptr);
    auto dc = CreateCompatibleDC(screen);
    auto bitmap = CreateCompatibleBitmap(screen, 320, 180);
    ReleaseDC(nullptr, screen);
    auto old = SelectObject(dc, bitmap);
    Scanout frame;
    frame.resize(320, 180);
    std::fill(frame.pixels.begin(), frame.pixels.end(), 0xffffffu);
    Viewer::paint(dc, {0, 0, 320, 180}, frame);
    Viewer::paintFps(dc, {0, 0, 320, 180}, frame, 60);
    U green = 0, outside = 0;
    for (int y = 0; y < 180; ++y)
        for (int x = 0; x < 320; ++x) {
            auto color = GetPixel(dc, x, y);
            green += color == RGB(0, 255, 0);
            outside += (x >= 120 || y >= 40) && color != RGB(255, 255, 255);
        }
    SelectObject(dc, old);
    DeleteObject(bitmap);
    DeleteDC(dc);
    require(green > 40 && !outside, "FPS text at the top left");
    Viewer viewer;
    viewer.open(640, 360, false);
    ShowWindow(viewer.hwnd, SW_SHOWNOACTIVATE);
    viewer.nativeGpu = viewer.showFps = true;
    Scanout source;
    std::mutex mutex;
    viewer.pump(source, mutex);
    auto corner = [&] {
        POINT at{0, 0};
        ClientToScreen(viewer.hwnd, &at);
        RECT box{};
        GetWindowRect(viewer.badge, &box);
        return box.left == at.x && box.top == at.y && box.right - box.left > 40;
    };
    require(viewer.badge && IsWindowVisible(viewer.badge) && corner(), "FPS window");
    SetWindowPos(viewer.hwnd, nullptr, 150, 120, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    viewer.pump(source, mutex);
    require(corner(), "FPS window follows");
    POINT inside{viewer.badgeAt.x + 5, viewer.badgeAt.y + 5};
    require(WindowFromPoint(inside) != viewer.badge, "FPS window lets clicks through");
}
static void testKeymap() {
    std::istringstream file("name Game\r\napp com.game\n# note\nswipe A left\nswipe Up up 40 50\ntap F 90 80\n"
                            "doubletap Space 50 60\nstick I J K L 20 70 10\nback Escape\n");
    Keymap keys;
    keys.profiles.push_back(Keymap::parse(file));
    Input in;
    in.live = true;
    in.width = 1000;
    in.height = 500;
    auto now = Keymap::Clock::time_point{} + std::chrono::hours(1);
    keys.checked = now + std::chrono::hours(1);
    struct Point {
        U x = 0, y = 0;
        bool down = false;
    };
    std::map<U, Point> fingers;
    U slot = 0, lifted = 0;
    auto drain = [&] {
        for (auto &e : in.events) {
            if (e.type != 3)
                continue;
            if (e.code == 47)
                slot = e.value;
            if (e.code == 57) {
                fingers[slot].down = e.value != ~0u;
                lifted += e.value == ~0u;
            }
            if (e.code == 53)
                fingers[slot].x = e.value;
            if (e.code == 54)
                fingers[slot].y = e.value;
        }
        in.events.clear();
    };
    std::string app = "com.other";
    keys.update(in, &app, now);
    require(!keys.key('A', true, in, now) && in.events.empty(), "keys of another app");
    app = "com.game";
    require(keys.update(in, &app, now) && keys.title() == "Keys: Game (F9 off)", "key profile by app");
    require(keys.key('A', true, in, now), "swipe key");
    drain();
    require(fingers[0].down && fingers[0].x == 500 && fingers[0].y == 275, "swipe starts at once");
    keys.key('A', true, in, now); // Auto repeat
    keys.key('A', false, in, now);
    for (int i = 0; i < 4; ++i)
        keys.update(in, &app, now += std::chrono::milliseconds(8));
    drain();
    require(fingers[0].down && fingers[0].x == 410 && fingers[0].y == 275, "swipe distance");
    for (int i = 0; i < 10; ++i)
        keys.update(in, &app, now += std::chrono::milliseconds(8));
    drain();
    require(!fingers[0].down && lifted == 1, "swipe ends, no repeat");
    keys.key('F', true, in, now);
    keys.key('L', true, in, now);
    keys.key('I', true, in, now);
    drain();
    require(fingers[0].down && fingers[0].x == 900 && fingers[0].y == 400, "tap holds");
    require(fingers[1].down && fingers[1].x == 235 && fingers[1].y == 314, "stick diagonal");
    keys.key('I', false, in, now);
    drain();
    require(fingers[1].x == 250 && fingers[1].y == 350, "stick right");
    keys.key('F', false, in, now);
    keys.key('L', false, in, now);
    drain();
    require(!fingers[0].down && !fingers[1].down, "keys release");
    lifted = 0;
    keys.key(VK_SPACE, true, in, now);
    keys.key(VK_SPACE, false, in, now);
    for (int i = 0; i < 30; ++i)
        keys.update(in, &app, now += std::chrono::milliseconds(8));
    drain();
    require(lifted == 2 && !fingers[0].down, "double tap");
    keys.key(VK_ESCAPE, true, in, now);
    require(in.events.size() == 2 && in.events[0].code == 158 && in.events[0].value == 1, "back key");
    keys.key('F', true, in, now);
    keys.toggle(in);
    drain();
    require(!fingers[0].down && in.keys.empty() && !keys.key('F', true, in, now), "mapping off");
    for (auto text : {"swipe A around", "tap A 50", "tap A 50 101", "tap F9 1 1", "jump A", "tap A 1 1\nback A",
                      "tap A 1 1 1"}) {
        std::istringstream bad(text);
        bool refused = false;
        try {
            Keymap::parse(bad);
        } catch (const std::runtime_error &) {
            refused = true;
        }
        require(refused, "key file mistakes");
    }
    FocusWatch focus;
    std::string log = "x I input_focus: [Focus request 1a com.no/com.no.A,reason=x]\n"
                      "x I input_focus: [Focus entering 6046a0d com.game/com.game.Main,reason=y]\nrest";
    for (size_t i = 0; i < log.size(); i += 7)
        focus.feed(reinterpret_cast<const B *>(log.data()) + i, std::min<size_t>(7, log.size() - i));
    require(focus.app == "com.game", "app in front");
}
static void testAiming() {
    std::istringstream file("name Shooter\napp a\nlook Q 70 50 2\ntap MouseLeft 90 60\n");
    Keymap keys;
    keys.profiles.push_back(Keymap::parse(file));
    Input in;
    in.live = true;
    in.width = 1000;
    in.height = 500;
    auto now = Keymap::Clock::time_point{} + std::chrono::hours(1);
    keys.checked = now + std::chrono::hours(1);
    std::string app = "a";
    keys.update(in, &app, now);
    U downs = 0, x = 0, y = 0;
    auto drain = [&] {
        for (auto &e : in.events) {
            downs += e.type == 3 && e.code == 57 && e.value != ~0u;
            if (e.type == 3 && e.code == 53)
                x = e.value;
            if (e.type == 3 && e.code == 54)
                y = e.value;
        }
        in.events.clear();
    };
    auto touching = [&](Q id) {
        return std::find(in.contacts.begin(), in.contacts.end(), id) != in.contacts.end();
    };
    keys.look(5, 5, in, now);
    require(in.events.empty() && !keys.aiming, "no aiming before the key");
    keys.key('Q', true, in, now);
    keys.key('Q', false, in, now);
    require(keys.aiming && keys.title() == "Keys: Shooter - mouse aiming (F9 off)", "aiming on");
    keys.look(10, -5, in, now);
    drain();
    require(downs == 1 && x == 720 && y == 240, "aim drag and speed");
    keys.look(10, 0, in, now);
    drain();
    require(downs == 1 && x == 740, "aim continues");
    for (int i = 0; i < 40; ++i) {
        keys.look(10, 0, in, now);
        for (auto &e : in.events)
            require(e.type != 3 || e.code != 53 || (e.value >= 700 && e.value < 900), "aim stays in its area");
        drain();
    }
    require(downs > 2 && downs < 8, "aim starts again at the edge");
    keys.key(VK_LBUTTON, true, in, now);
    require(touching(Keymap::holdId + 1) && touching(Keymap::lookId), "shoot while aiming");
    keys.update(in, &app, now += std::chrono::milliseconds(300));
    require(!touching(Keymap::lookId) && touching(Keymap::holdId + 1), "aim finger lifts when the mouse rests");
    keys.key('Q', true, in, now);
    require(!keys.aiming && !touching(Keymap::holdId + 1), "aiming off releases the mouse buttons");
    keys.key('Q', false, in, now);
    keys.key('Q', true, in, now);
    keys.look(1, 1, in, now);
    app = "b";
    keys.update(in, &app, now);
    require(!keys.aiming && !touching(Keymap::lookId), "aiming ends with the game");
}
static void testAdb() {
    for (std::wstring text : {L"plain", L"two words", L"a\"b", L"end\\", L"C:\\x y\\", L"\\\"", L"a; b && c", L""}) {
        auto line = L"x " + Adb::quote(text);
        int count = 0;
        auto list = CommandLineToArgvW(line.c_str(), &count);
        bool same = list && count == 2 && text == list[1];
        LocalFree(list);
        require(same, "adb argument quoting");
    }
    Adb adb;
    Shutdown none;
    require(none.request(adb, 0) && !none.asked, "no adb stops at once");
    adb.program = L"Z:\\missing\\adb.exe";
    adb.serial = "127.0.0.1:1";
    Shutdown slow;
    require(!slow.request(adb, 1000), "first close asks Android");
    for (int i = 0; i < 500 && adb.busy; ++i)
        Sleep(10);
    require(adb.failed && !slow.expired(adb, 1000) && !slow.expired(adb, 8999) && slow.expired(adb, 9001),
            "failed request");
    require(slow.request(adb, 1001), "second close stops at once");
    adb.failed = false;
    Installer installer;
    installer.add(L"C:\\x\\note.txt");
    require(installer.files.empty() && installer.text == "Only .apk files can be installed", "drop only APK files");
    installer.add(L"C:\\x\\Game.APK");
    installer.next = 5;
    require(!installer.update(adb, 4) && installer.update(adb, 5) && installer.text == "Installing Game.APK...",
            "install starts");
    for (int i = 0; i < 500 && adb.busy; ++i)
        Sleep(10);
    require(installer.update(adb, 10) && installer.text == "Could not install Game.APK: Android did not answer" &&
                !installer.update(adb, 10009) && installer.update(adb, 10010) && installer.text.empty(),
            "install result");
    require(Installer::reason("Failure [INSTALL_FAILED_NO_MATCHING_ABIS: x]") ==
                    "this game is 32-bit, only 64-bit games work" &&
                Installer::reason("Failure [INSTALL_PARSE_FAILED_NOT_APK]") == "INSTALL_PARSE_FAILED_NOT_APK",
            "install errors");
    Shutdown quiet;
    quiet.asked = true;
    quiet.deadline = 21000;
    require(!quiet.expired(adb, 20999) && quiet.expired(adb, 21000), "shutdown time limit");
}
static void testDisplay() {
    Display display;
    display.width = 1280;
    display.height = 720;
    std::vector<B> ram(65536);
    Memory mem{ram.data(), U(ram.size())};
    std::vector<B> input(32 + 2048 * 16);
    B reply[408]{};
    Chain chain = {{input.data(), U(input.size()), false}, {reply, sizeof reply, true}};
    auto command = [&](U op, std::initializer_list<U> fields, U result = 0x1100) {
        put(input.data(), op);
        put(input.data() + 4, 1u);
        put(input.data() + 8, 0x123456789abcdeull);
        put(input.data() + 16, 123u);
        U pos = 24;
        for (auto v : fields) {
            put(input.data() + pos, v);
            pos += 4;
        }
        require(display.command(mem, chain) == (op == 0x100 ? 408u : 24u), "GPU response length");
        require(get<U>(reply) == result && !memcmp(reply + 4, input.data() + 4, 16),
                "GPU response fence");
    };
    command(0x100, {}, 0x1101);
    require(get<U>(reply + 32) == 1280 && get<U>(reply + 36) == 720, "GPU mode");
    display.refreshRate = 0;
    command(0x10a, {0, 0}, 0x1200);
    for (U hz : {60u, 120u, 144u})
        for (auto [w, h] : {std::pair<U, U>{1280, 720}, {960, 540}, {1920, 1080}}) {
            auto e = makeEdid(w, h, hz);
            U sum = 0;
            for (auto b : e)
                sum += b;
            auto t = &e[54];
            U width = t[2] | (t[4] >> 4) << 8, height = t[5] | (t[7] >> 4) << 8;
            U total = (width + (t[3] | (t[4] & 15) << 8)) * (height + (t[6] | (t[7] & 15) << 8));
            double rate = 10000. * (t[0] | t[1] << 8) / total;
            require(!(sum & 255) && width == w && height == h && rate > hz - 0.05 && rate < hz + 0.05,
                    "EDID timing");
        }
    command(0x101, {1, 67, 32, 16});
    for (U i = 0; i < 2048; ++i) {
        U addr = 4096 + 2 * (2047 - i);
        put(input.data() + 32 + i * 16, Q(addr));
        put(input.data() + 40 + i * 16, 1u);
        ram[addr] = B(i);
    }
    command(0x106, {1, 2048});
    command(0x105, {1, 1, 2, 1, 132, 0, 1});
    command(0x103, {1, 1, 2, 2, 0, 1});
    auto &s = display.screen;
    require(s.width == 2 && s.height == 2 && s.pixels[0] == 0x848586 && s.pixels[1] == 0x88898a &&
                s.pixels[2] == 0,
            "GPU scattered transfer");
    command(0x105, {1, 2, 1, 1, 260, 0, 1});
    command(0x104, {1, 2, 1, 1, 1});
    require(s.pixels[2] == 0x040506 && !s.pixels[3], "GPU partial flush");
    require(s.frames == 1, "GPU frame count");
    command(0x101, {2, 2, 2, 2});
    command(0x103, {0, 0, 2, 2, 0, 2});
    require(!s.pixels[0], "GPU page flip");
    auto &labelled = display.surfaces.at(2);
    put(labelled.pixels.data(), 0x112233u);
    display.refresh(labelled, 0, 0, 2, 2);
    require(s.pixels[0] == 0x112233, "GPU B8G8R8X8 order");
    display.rgba = true;
    display.refresh(labelled, 0, 0, 2, 2);
    require(s.pixels[0] == 0x332211, "GPU display_order=rgba");
    display.rgba = false;
    command(0x103, {1, 1, 2, 2, 0, 1});
    require(s.pixels[0] == 0x848586, "GPU restore");
    command(0x105, {31, 15, 2, 1, 0, 0, 1}, 0x1205);
    command(0x107, {1});
    command(0x105, {0, 0, 1, 1, 0, 0, 1}, 0x1205);
    command(0x102, {1});
    require(s.pixels.empty(), "GPU detach");
    command(0x102, {1}, 0x1203);
    command(0x101, {3, 999, 16, 16}, 0x1205);
}
static void testUart() {
    Uart uart;
    auto output = [](B) {};
    auto raise = []() { return true; };
    uart.access(4, true, 8, output);
    uart.access(1, true, 3, output);
    uart.update(raise);
    uart.update(raise);
    require(uart.interrupts == 1 && uart.access(2, false, 0, output) == 2, "UART THRE");
    uart.update(raise);
    uart.rx.push_back(77);
    uart.access(0, true, 1, output);
    uart.update(raise);
    require(uart.interrupts == 2 && uart.access(2, false, 0, output) == 4, "UART RX priority");
    require(uart.access(0, false, 0, output) == 77 && uart.access(2, false, 0, output) == 2,
            "UART RX drain");
    require(uart.access(2, false, 0, output) == 1, "UART IIR clear");
}
static void testNetwork() {
    for (U slot : {1u, 2u}) {
        Pci fn;
        fn.init(slot, 1);
        fn.linkUp = slot == 2;
        Device d;
        d.type = 1;
        WHV_EMULATOR_MEMORY_ACCESS_INFO read{};
        read.AccessSize = 8;
        fn.access(nullptr, d, {}, 0x2100, read);
        require(get<H>(fn.cfg + 2) == 0x1041 && fn.cfg[11] == 2 &&
                    read.Data[5] == (slot == 2 ? 0x56 : 0x50) && read.Data[6] == slot - 1,
                "network identity/link");
    }
    UserNet net;
    net.start();
    B packet[UserNet::header + 42]{};
    B *frame = packet + UserNet::header;
    memset(frame, 255, 6);
    const B mac[] = {0x52, 0x54, 0, 0x12, 0x34, 0x56};
    memcpy(frame + 6, mac, 6);
    const B arp[] = {8, 6, 0, 1, 8, 0, 6, 4, 0, 1};
    memcpy(frame + 12, arp, sizeof arp);
    memcpy(frame + 22, mac, 6);
    const B ip[] = {10, 0, 2, 15}, gateway[] = {10, 0, 2, 2};
    memcpy(frame + 28, ip, 4);
    memcpy(frame + 38, gateway, 4);
    Chain tx = {{packet, 12, false}, {frame, 42, false}};
    net.transmit(tx);
    net.poll();
    B reply[1600]{};
    Chain rx = {{reply, 16, true}, {reply + 16, sizeof reply - 16, true}};
    U size = net.receive(rx);
    require(size >= 54 && size <= sizeof reply && !memcmp(reply + 12, mac, 6) && reply[33] == 2 &&
                !memcmp(reply + 40, gateway, 4),
            "NAT ARP reply");
    require(net.receive(rx) == ~0u, "NAT idle queue");
    frame[13] = 0;
    frame[14] = 0x45;
    frame[23] = 6;
    frame[36] = 0;
    frame[37] = 80;
    memcpy(frame + 30, gateway, 4);
    require(!UserNet::allowed(frame, 42), "gateway alias blocked");
    frame[30] = 127;
    require(!UserNet::allowed(frame, 42), "loopback blocked");
    frame[30] = 10;
    frame[33] = 3;
    frame[23] = 17;
    frame[37] = 53;
    require(UserNet::allowed(frame, 42), "DNS allowed");
    frame[37] = 80;
    require(!UserNet::allowed(frame, 42), "DNS proxy restricted");
    net.reset();
}
static void testVsock() {
    require(Machine::parseForward("127.0.0.1:6555,vsock:5555") == 6555, "loopback forward");
    for (auto bad :
         {"0.0.0.0:6555,vsock:5555", "192.168.1.10:6555,vsock:5555", "127.0.0.1:0,vsock:5555",
          "127.0.0.1:65536,vsock:5555", "127.0.0.1:6555,vsock:5556", "127.0.0.1:6555,vsock:5555,extra"})
        rejected([&] { Machine::parseForward(bad); });
    Vsock v;
    v.cid = 3;
    auto &c = v.clients[50001];
    c.port = 50001;
    B reply[128]{};
    Chain rx = {{reply, 11, true}, {reply + 11, 117, true}};
    auto expect = [&](H op) {
        require(v.receive(rx) == sizeof(Vsock::Header), "vsock RX size");
        auto h = get<Vsock::Header>(reply);
        require(h.src == 2 && h.dst == 3 && h.op == op && h.sport == 50001 && h.dport == 5555,
                "vsock RX header");
    };
    expect(Vsock::Request);
    Vsock::Header incoming{3, 2, 5555, 50001, 0, 1, Vsock::Response, 0, 0, 0};
    B *p = reinterpret_cast<B *>(&incoming);
    Chain tx = {{p, 19, false}, {p + 19, 25, false}};
    v.transmit(tx);
    require(c.established, "vsock handshake");
    expect(Vsock::CreditRequest);
    require(v.receive(rx) == ~0u, "credit request suppressed");
    incoming.op = Vsock::CreditRequest;
    v.transmit(tx);
    expect(Vsock::CreditUpdate);
    c.sent = 3;
    c.peerFwd = 0xfffffffeu;
    incoming.fwd = 1;
    incoming.alloc = 128;
    incoming.op = Vsock::CreditUpdate;
    v.transmit(tx);
    require(c.space() == 126 && !c.waiting, "credit wraparound");
    incoming.fwd = 4;
    v.transmit(tx);
    expect(Vsock::Reset);
    require(v.clients.empty(), "connection reset");
    incoming.op = Vsock::Request;
    v.transmit(tx);
    expect(Vsock::Reset);
    v.reset();
    require(v.receive(rx) == ~0u, "no stale replies");
    Pci fn;
    fn.init(7, 19);
    require(fn.vectors == 4 && get<H>(fn.cfg + 2) == 0x1053, "vsock PCI ID and MSI-X");
}
static void testSensors() {
    Bus bus;
    auto &s = bus.sensors;
    s.control.slot = 30;
    s.data.slot = 31;
    auto &fn = bus.pci[26];
    fn.init(30, 3);
    fn.cfg[4] = 6;
    auto &d = bus.functions[26];
    d.type = 3;
    d.status = 15;
    d.queues = 2;
    B requests[40]{};
    for (U i : {0u, 20u}) {
        put(requests + i, 2u);
        put(requests + i + 4, 12u);
        memcpy(requests + i + 8, "list-sensors", 12);
    }
    s.submit(s.control, requests, 3);
    s.submit(s.data, requests, 2);
    s.submit(s.control, requests + 3, 37);
    require(s.control.output.size() == 24 && s.data.used == 2, "joined and split sensor requests");
    B reply[24]{};
    Chain buffers = {{reply, 5, true}, {reply + 5, 19, true}};
    require(s.control.receive(buffers) == 24 && get<U>(reply) == 0x80000002 && get<U>(reply + 4) == 4 &&
                !memcmp(reply + 8, "503\n", 4) && !memcmp(reply, reply + 12, 12),
            "mask frame");
    auto due = s.next;
    require(!s.tick(due - std::chrono::milliseconds(1)) && s.tick(due) && !s.tick(due) &&
                s.data.output.size() == 130,
            "sensor cadence");
    s.submit(s.control, requests, 20);
    bus.service(d, &fn);
    require(s.control.output.empty(), "no posted RX buffer");
    bus.modern = true;
    WHV_EMULATOR_MEMORY_ACCESS_INFO m{};
    m.GpaAddress = get<U>(fn.cfg + 16) + 20;
    m.Direction = 1;
    m.AccessSize = 1;
    bus.access(m);
    require(!s.data.used && s.data.output.empty() && s.next == Sensors::Clock::time_point::max(),
            "sensor reset");
    put(requests + 4, 4097u);
    rejected([&] { s.submit(s.control, requests, 8); });
}
static void testLargeBlock() {
    Bus bus;
    std::vector<B> ram(9 * MiB);
    bus.memory = {ram.data(), U(ram.size())};
    auto &d = bus.functions[0];
    auto &fn = bus.pci[0];
    fn.init(3, 2);
    fn.cfg[4] = 6;
    fn.configVector = 0;
    d.type = 2;
    d.status = 15;
    d.disk = &bus.drives[0];
    auto &q = d.rings[0];
    q.count = 8;
    q.enabled = true;
    q.desc = 4096;
    q.avail = 8192;
    q.used = 12288;
    auto desc = ram.data() + q.desc;
    put(desc, Descriptor{16384, 16, 1, 1});
    put(desc + 16, Descriptor{32768, 4 * MiB, 3, 2});
    put(desc + 32, Descriptor{32768 + 4 * MiB, 4 * MiB, 3, 3});
    put(desc + 48, Descriptor{16400, 1, 2, 0});
    rejected([&] { q.chain(bus.memory, 0); });
    require(q.chain(bus.memory, 0, blockChain).size() == 4, "8 MiB block payload");
    // Out-of-range sector completes with IOERR and the device stays operational.
    put(ram.data() + q.avail + 2, H(1));
    bus.service(d, &fn);
    require(q.done == 1 && ram[16400] == 1 && q.highWater == blockChain && d.status == 15,
            "block IOERR");
    // One extra byte exceeds the limit at the final descriptor.
    put(desc + 32, Descriptor{32768 + 4 * MiB, 4 * MiB + 1, 3, 3});
    put(ram.data() + q.avail + 2, H(2));
    bus.service(d, &fn);
    require(q.done == 1 && q.current == 3 && q.remaining == 0 && (d.status & 64) && fn.pending == 1 &&
                !bus.broken,
            "device-local reset request");
    require(q.currentDesc.flags == 2 && q.currentDesc.size == 1, "descriptor diagnostics");
    d.write(0x70, 0, bus.memory);
    require(!d.status && !q.enabled, "recover from device fault");
}
static void testPci() {
    vio::Pci gpu;
    gpu.init(10, 16);
    require(!gpu.cfg[0x85], "no GPU BAR by default");
    gpu.hostVisible();
    require(get<Q>(gpu.cfg + 0x18) == (Machine::gpuBase | 12ull) &&
                gpu.cfg[0x97] == 8 && gpu.cfg[0x98] == 2 && gpu.cfg[0x99] == 1 &&
                get<U>(gpu.cfg + 0xa0) == Machine::gpuSize, "GPU shared memory capability");
    gpu.config(nullptr, 0x18, 4, true, ~0u);
    gpu.config(nullptr, 0x1c, 4, true, ~0u);
    require((get<Q>(gpu.cfg + 0x18) & ~15ull) == ~(Machine::gpuSize - 1), "GPU BAR sizing");
    Bus bus;
    bus.modern = true;
    bus.pci[0].init(3, 2);
    auto &f = bus.pci[0];
    auto &d = bus.functions[0];
    d.type = 2;
    auto select = [&](U slot, U offset) {
        bus.port(0xcf8, 4, true, 0x80000000u | (slot << 11) | offset);
    };
    select(2, 0);
    require(bus.port(0xcfc, 4, false, 0) == ~0u, "absent PCI slot");
    select(3, 0);
    require(bus.port(0xcfc, 4, false, 0) == 0x10421af4, "PCI block identity");
    select(3, 16);
    bus.port(0xcfc, 4, true, ~0u);
    require(bus.port(0xcfc, 4, false, 0) == 0xffffc000, "BAR sizing");
    bus.port(0xcfc, 4, true, 0xd1000000);
    select(3, 4);
    bus.port(0xcfc, 2, true, 6);
    require(bus.port(0xcfe, 2, false, 0) == 16, "PCI capabilities flag");
    U kinds = 0;
    for (U pos = f.cfg[0x34], count = 0; pos; pos = f.cfg[pos + 1]) {
        require(++count <= 5 && pos <= 0x84, "capability chain");
        if (f.cfg[pos] == 9)
            kinds |= 1u << f.cfg[pos + 3];
    }
    require(kinds == 30, "virtio capabilities");
    auto bar = [&](U offset, U width, bool write, Q value = 0) {
        WHV_EMULATOR_MEMORY_ACCESS_INFO m{};
        m.GpaAddress = 0xd1000000 + offset;
        m.AccessSize = B(width);
        m.Direction = write;
        put(m.Data, value);
        bus.access(m);
        return get<Q>(m.Data);
    };
    bar(0, 4, true, 1);
    require(bar(4, 4, false) == 1, "VERSION_1");
    bar(26, 2, true, 1);
    require(bar(26, 2, false) == 1, "queue MSI-X vector");
    select(3, 0x40);
    bus.port(0xcfe, 2, true, 0x8000);
    f.fire(nullptr, 1);
    require(bar(0x3800, 8, false) == 2, "masked MSI-X pending bit");
    bar(20, 1, true, 0);
    require(!f.pending && bar(26, 2, false) == 65535, "PCI reset");
    bar(32, 8, true, Machine::highBase);
    bar(32, 4, true, 4096);
    require(bar(32, 8, false) == Machine::highBase + 4096, "PCI queue high half");
    bar(36, 4, true, 0);
    require(bar(32, 8, false) == 4096, "PCI queue low half");
    bar(32, 8, true, Machine::gpuBase);
    rejected([&] { bar(28, 2, true, 1); });
    rejected([&] { bar(0x1000, 2, true, 1); });
    bus.memory.limit = 128 * MiB;
    rejected([&] { bus.memory.at(128 * MiB, 1); });
}
static int exerciseWindow(DWORD process) {
    HWND win = nullptr;
    while ((win = FindWindowExW(nullptr, win, L"BloodVirtioScanout", nullptr))) {
        DWORD pid = 0;
        GetWindowThreadProcessId(win, &pid);
        if (pid != process || !IsWindowVisible(win))
            continue;
        RECT client{};
        GetClientRect(win, &client);
        auto center = MAKELPARAM(client.right / 2, client.bottom / 2);
        if (!PostMessageW(win, WM_LBUTTONDOWN, MK_LBUTTON, center) ||
            !PostMessageW(win, WM_LBUTTONUP, 0, center) ||
            !PostMessageW(win, WM_KEYDOWN, 'A', 30 << 16) || !PostMessageW(win, WM_KEYUP, 'A', 30 << 16))
            return 2;
        return 0;
    }
    return 1;
}
#ifdef EMU_GFXSTREAM
static void testGfxTransport() {
    Gfx gpu;
    gpu.start(nullptr, 1280, 720);
    gpu.refreshRate = 120;
    std::vector<B> mem(32768);
    Memory m{mem.data(), U(mem.size())};
    Ring q;
    q.count = 8;
    q.desc = 4096;
    q.avail = 8192;
    q.used = 12288;
    auto in = mem.data() + 16384, out = in + 4096;
    put(m.at(q.desc,16), Descriptor{16384,96,1,1});
    put(m.at(q.desc+16,16), Descriptor{20480,2048,2,0});
    auto request = [&](U op,U context,U arg,U arg2,U expected) {
        put(in,op);
        put(in+4,1u);
        put(in+8,0x100000000ull + q.last);
        put(in+16,context);
        put(in+24,arg);
        put(in+28,arg2);
        put(m.at(q.avail+2,2),H(q.last+1));
        auto handle = [&](Chain &c){return gpu.command(m,c,q.currentHead,Machine::gpuBase);};
        require(!q.consume(m,handle) && q.done+1==q.last,"early fence completion");
        for(int i=0;i<2000 && !gpu.poll(q,m);i++) Sleep(1);
        require(q.done==q.last && get<U>(out)==expected && get<Q>(out+8)==get<Q>(in+8),
                "gfx response or fence");
    };
    request(0x100,0,0,0,0x1101);
    require(get<U>(out+32)==1280 && get<U>(out+36)==720,"gfx mode");
    request(0x10a,0,0,0,0x1104);
    require(get<U>(out+24)==128 && out[32]==0 && out[33]==255,"gfx EDID");
    for (U index=0; index<2; ++index) {
        U cap = index ? 9 : 3;
        request(0x108,0,index,0,0x1102);
        require(get<U>(out+24)==cap,"gfx capset index");
        request(0x109,0,cap,0,0x1103);
        require(get<U>(out+24)==1,"gfx protocol");
        request(0x200,1,0,cap,0x1100);
        put(in+32,0xf002u);
        request(0x207,1,4,0,0x1100);
        put(in+32,1u);
        put(in+48,1060864ull);
        request(0x10c,1,2,2,0x1100);
        request(0x102,0,2,0,0x1100);
        request(0x201,1,0,0,0x1100);
    }
    gpu.stop();
}
#endif
static void testRam() {
    for (bool gpu : {false, true}) {
        Q minimum = (gpu ? 1792ull : 1024ull) * MiB;
        for (Q mb : {4096ull, 3584ull, 3072ull, 2560ull, 2048ull}) {
            Q size = mb * MiB, edge = minimum + size, preferred = edge + 1024ull * MiB;
            auto full = Machine::chooseRam(0, preferred, gpu);
            auto next = Machine::chooseRam(0, preferred - 1, gpu);
            require(full.bytes == size && !full.warning, "auto RAM edge");
            require(next.bytes == (mb == 2048 ? size : size - 512 * MiB) &&
                        next.warning == (mb == 2048), "auto RAM downshift");
            require(!Machine::chooseRam(size, edge - 1, gpu).bytes &&
                    Machine::chooseRam(size, edge, gpu).warning &&
                    Machine::chooseRam(size, preferred - 1, gpu).warning &&
                    !Machine::chooseRam(size, preferred, gpu).warning, "explicit RAM edges");
        }
        require(!Machine::chooseRam(0, minimum + 2048ull * MiB - 1, gpu).bytes &&
                Machine::chooseRam(0, minimum + 2048ull * MiB, gpu).warning, "auto RAM minimum");
    }
    constexpr Q lo = Machine::lowEnd, hi = Machine::highBase;
    auto backing = static_cast<B *>(VirtualAlloc(nullptr, Machine::maxRam, MEM_RESERVE, PAGE_NOACCESS));
    require(backing, "reserve address space for RAM tests");
    for (Q total : {lo, hi, Q(6) << 30, Machine::maxRam}) {
        Memory m{backing, total};
        require(m.at(lo - 1, 1) == backing + lo - 1, "low end");
        rejected([&] { m.at(lo - 1, 2); });
        rejected([&] { m.at(lo, 1); });
        rejected([&] { m.at(hi - 1, 2); });
        rejected([&] { m.at(~Q(0), 2); });
        rejected([&] { m.at(hi, ~Q(0)); });
        const Q end = hi + total - lo;
        rejected([&] { m.at(end, 1); });
        rejected([&] { m.at(end - 1, 2); });
        if (total > lo) {
            require(m.at(hi, total - lo) == backing + lo, "high base");
            require(m.at(end - 1, 1) == backing + total - 1, "high end");
        }
    }
    VirtualFree(backing, 0, MEM_RELEASE);
}
int main(int argc, char **argv) {
    if (argc == 2 && !strcmp(argv[1], "--flicker-test")) {
        try {
            testFlicker();
            return 0;
        } catch (const std::exception &e) {
            std::cerr << e.what() << "\n";
            return 1;
        }
    }
    if (argc == 4 && !strcmp(argv[1], "--ui-pictures")) {
        try {
            uiPictures(argv[2], argv[3]);
            return 0;
        } catch (const std::exception &e) {
            std::cerr << e.what() << "\n";
            return 1;
        }
    }
    if (argc == 3 && !strcmp(argv[1], "--window-test"))
        return exerciseWindow(strtoul(argv[2], nullptr, 10));
    try {
#ifdef EMU_GFXSTREAM
        if (argc == 2 && !strcmp(argv[1], "--gpu-transport")) {
            testGfxTransport();
            return 0;
        }
#endif
        testRam();
        testPreferences();
        testToolbar();
        testLook();
        testViewer();
        testFps();
        testKeymap();
        testAiming();
        testAdb();
        testDisplay();
        testUart();
        testNetwork();
        testVsock();
        testSensors();
        testLargeBlock();
        testPci();
        std::vector<B> ram(65536);
        Bus bus;
        bus.memory = {ram.data()};
        bus.configure();
        U tested = 0;
        for (U i = 0; i < _countof(bus.dev); i++) {
            auto &d = bus.dev[i];
            auto write = [&](U off, U value) {
                WHV_EMULATOR_MEMORY_ACCESS_INFO a{};
                a.GpaAddress = base + 4096 * i + off;
                a.Direction = 1;
                a.AccessSize = 4;
                put(a.Data, value);
                bus.access(a);
            };
            for (U pass = 0; pass < 2; pass++) {
                write(0x70, 1);
                write(0x70, 3);
                write(0x24, 1);
                write(0x20, 1);
                write(0x70, 11);
                for (U j = 0; j < d.queues; j++) {
                    write(0x30, j);
                    write(0x38, 128);
                    write(0x80, 4096);
                    write(0x90, 8192);
                    write(0xa0, 12288);
                    write(0x44, 1);
                    auto &q = d.rings[j];
                    require(q.enabled && !q.done && !q.last, "fresh queue");
                    q.last = q.done = 65535;
                    put(ram.data() + 8192 + 4 + 127 * 2, H(0));
                    put(ram.data() + 4096, Descriptor{16384, 8, 2, 0});
                    auto handle = [](Chain &chain) {
                        require(chain.size() == 1, "chain");
                        return 8u;
                    };
                    require(q.consume(bus.memory, handle) && !q.last && !q.done, "index wrap");
                    put(ram.data() + 4096, Descriptor{16384, 8, 1, 0});
                    rejected([&] { q.chain(bus.memory, 0); });
                    rejected([&] { q.chain(bus.memory, 128); });
                    write(0x50, j);
                    tested++;
                }
                write(0x70, 15);
                bus.routes[2 * d.irq] = 0x10000;
                d.interrupt = 1;
                bus.deliver(d);
                require(d.interrupt == 1, "masked completion lost");
                write(0x70, 0);
                require(!d.interrupt && !d.status && !bus.pending, "reset");
                for (auto &q : d.rings)
                    require(!q.enabled && !q.desc && !q.count, "queue retained");
            }
        }
        rejected([&] { bus.memory.at(sizeRam - 1, 2); });
        rejected([&] { bus.memory.at(~0ull, 1); });
        B header[16]{1}, data[512]{}, status = 0;
        Chain c = {{header, 16, false}, {data, 512, false}, {&status, 1, true}};
        bus.system.ro = true;
        bus.system.capacity = 2;
        require(bus.system.request(c) == 1 && status == 1, "read-only");
        put(header + 8, Q(2));
        bus.data.capacity = 2;
        require(bus.data.request(c) == 1 && status == 1, "past end");
        Console con;
        Input input;
        B frame[29]{};
        Chain msg = {{frame, 29, false}};
        rejected([&] { con.transfer(msg, 1, input); });
        msg.front().len = 28;
        rejected([&] { con.transfer(msg, 1, input); });
        printf("PASS %u queue exercises, reset, bounds, wrap, read-only, framing, PCI, MSI-X, GPU, "
               "UART, sensors, vsock, net\n",
               tested);
        return 0;
    } catch (std::exception &ex) {
        fprintf(stderr, "%s\n", ex.what());
        return 1;
    }
}
