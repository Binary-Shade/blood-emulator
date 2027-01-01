// Native buttons live beside the swapchain and never paint over guest pixels.
struct Toolbar {
    static constexpr int first = 4300;
    int width = 48, dpi = 96;
    enum Action { Back, Home, Recent, Louder, Softer, Capture, Fullscreen, Keys, Install, Options, Count };
    HWND buttons[Count]{}, tip{};
    std::deque<Action> requests;
    std::vector<int> lines; // Positions of the lines between the groups
    bool enabled = false, keysOn = false;
    int hot = -1, down = -1;
    RECT picture(RECT r, bool fullscreen) const {
        if (enabled && !fullscreen)
            r.right = std::max(0L, r.right - width);
        return r;
    }
    void setDpi(int value) {
        dpi = value > 0 ? value : 96;
        width = ui::scaled(48, dpi);
    }
    void layout(HWND parent, bool fullscreen) {
        if (!buttons[0]) return;
        RECT r{};
        GetClientRect(parent, &r);
        const int gap = std::min<int>(ui::scaled(11, dpi), r.bottom / 40);
        const int h = std::max<int>(1, std::min<int>(ui::scaled(44, dpi), (r.bottom - 5 * gap) / Count));
        int y = gap / 2;
        lines.clear();
        for (int i = 0; i < Count; ++i) {
            if (i == Louder || i == Capture || i == Keys || i == Options) {
                lines.push_back(y + gap / 2);
                y += gap;
            }
            SetWindowPos(buttons[i], HWND_TOP, r.right - width, y, width, h,
                         SWP_NOACTIVATE | (fullscreen ? SWP_HIDEWINDOW : SWP_SHOWWINDOW));
            InvalidateRect(buttons[i], nullptr, FALSE);
            y += h;
        }
    }
    // The part of the bar that no button covers.
    void paint(HDC dc, const RECT &client) const {
        RECT bar{std::max(0L, client.right - width), 0, client.right, client.bottom};
        ui::fill(dc, bar, ui::surface);
        for (int y : lines) {
            RECT l{bar.left + ui::scaled(10, dpi), y, bar.right - ui::scaled(10, dpi), y + 1};
            ui::fill(dc, l, ui::line);
        }
    }
    void draw(const DRAWITEMSTRUCT &item) const {
        int id = int(item.CtlID) - first;
        if (id < 0 || id >= Count) return;
        ui::Canvas c(item.rcItem.right, item.rcItem.bottom);
        ui::fill(c.dc, item.rcItem, ui::surface);
        bool on = id == Keys && keysOn;
        int side = std::min(ui::scaled(38, dpi), c.height - 2);
        RECT box{(c.width - side) / 2, (c.height - side) / 2, (c.width + side) / 2, (c.height + side) / 2};
        if (on || id == down || id == hot)
            c.box(box, ui::scaled(3, dpi), on ? (id == down ? ui::redDown : id == hot ? ui::redHot : ui::red)
                                              : id == down ? ui::redDown : ui::fieldHot);
        ui::Symbols::draw(c, on ? 10 : id, std::min(ui::scaled(24, dpi), std::max(24, side - 4)), ui::text);
        c.show(item.hDC);
    }
    // Handles the mouse without taking the keyboard from the game.
    static LRESULT CALLBACK mouse(HWND win, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR id, DWORD_PTR data) {
        auto &bar = *reinterpret_cast<Toolbar *>(data);
        int me = int(id);
        auto change = [&](int &what, int value) {
            if (what != value) {
                // The next button reports the mouse before this one hears that it left.
                if (what >= 0) InvalidateRect(bar.buttons[what], nullptr, FALSE);
                what = value;
                InvalidateRect(win, nullptr, FALSE);
            }
        };
        switch (msg) {
        case WM_ERASEBKGND:
            return 1;
        case WM_MOUSEMOVE: {
            TRACKMOUSEEVENT track{sizeof track, TME_LEAVE, win, 0};
            TrackMouseEvent(&track);
            change(bar.hot, me);
            return 0;
        }
        case WM_MOUSELEAVE:
            if (bar.hot == me) change(bar.hot, -1);
            return 0;
        case WM_LBUTTONDOWN:
        case WM_LBUTTONDBLCLK:
            SetCapture(win);
            change(bar.down, me);
            return 0;
        case WM_LBUTTONUP: {
            bool mine = bar.down == me;
            RECT r{};
            GetClientRect(win, &r);
            change(bar.down, -1);
            if (GetCapture() == win) ReleaseCapture();
            if (mine && PtInRect(&r, POINT{short(LOWORD(lp)), short(HIWORD(lp))}))
                SendMessageW(GetParent(win), WM_COMMAND, MAKEWPARAM(first + me, BN_CLICKED), LPARAM(win));
            return 0;
        }
        case WM_CAPTURECHANGED:
            if (bar.down == me) change(bar.down, -1);
            return 0;
        case WM_NCDESTROY:
            RemoveWindowSubclass(win, mouse, id);
            break;
        }
        return DefSubclassProc(win, msg, wp, lp);
    }
    void create(HWND parent) {
        const wchar_t *labels[Count] = {L"Back", L"Home", L"Recent apps", L"Volume up", L"Volume down",
                                        L"Screenshot", L"Full screen (F11)", L"Keyboard controls on or off (F9)",
                                        L"Install APK", L"Settings"};
        INITCOMMONCONTROLSEX use{sizeof use, ICC_WIN95_CLASSES};
        InitCommonControlsEx(&use);
        tip = CreateWindowExW(WS_EX_TOPMOST | WS_EX_NOACTIVATE, TOOLTIPS_CLASSW, nullptr, WS_POPUP | TTS_NOPREFIX | TTS_ALWAYSTIP,
                              0, 0, 0, 0, parent, nullptr, GetModuleHandleW(nullptr), nullptr);
        if (tip) SetWindowTheme(tip, L"DarkMode_Explorer", nullptr);
        for (int i = 0; i < Count; ++i) {
            buttons[i] = CreateWindowExW(0, L"BUTTON", labels[i], WS_CHILD | BS_OWNERDRAW,
                0, 0, 0, 0, parent, reinterpret_cast<HMENU>(INT_PTR(first + i)), GetModuleHandleW(nullptr), nullptr);
            require(buttons[i] != nullptr, "toolbar button");
            require(SetWindowSubclass(buttons[i], mouse, UINT_PTR(i), DWORD_PTR(this)) != 0, "toolbar button mouse");
            TTTOOLINFOW info{};
            info.cbSize = TTTOOLINFOW_V1_SIZE;
            info.uFlags = TTF_IDISHWND | TTF_SUBCLASS;
            info.hwnd = parent;
            info.uId = UINT_PTR(buttons[i]);
            info.lpszText = const_cast<wchar_t *>(labels[i]);
            if (tip) SendMessageW(tip, TTM_ADDTOOLW, 0, LPARAM(&info));
        }
        layout(parent, false);
    }
};

// The dialog owns its message pump. Its hook also handles cancellation during shutdown.
struct ApkPicker {
    std::thread worker;
    std::atomic<bool> closing{false}, done{false};
    std::filesystem::path result; // consumed only after joining the dialog thread
    static UINT_PTR CALLBACK hook(HWND win, UINT msg, WPARAM, LPARAM lp) {
        if (msg == WM_INITDIALOG) {
            SetWindowLongPtrW(win, GWLP_USERDATA, reinterpret_cast<OPENFILENAMEW *>(lp)->lCustData);
            SetTimer(win, 1, 100, nullptr);
        } else if (msg == WM_TIMER) {
            auto self = reinterpret_cast<ApkPicker *>(GetWindowLongPtrW(win, GWLP_USERDATA));
            if (self && self->closing)
                PostMessageW(GetParent(win), WM_COMMAND, IDCANCEL, 0);
        }
        return 0;
    }
    void open() {
        if (worker.joinable()) return;
        done = false;
        result.clear();
        worker = std::thread([this] {
            HRESULT init = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
            wchar_t path[32768]{};
            OPENFILENAMEW dialog{sizeof(dialog)};
            dialog.lpstrTitle = L"Install APK";
            dialog.lpstrFilter = L"Android packages (*.apk)\0*.apk\0";
            dialog.lpstrFile = path;
            dialog.nMaxFile = _countof(path);
            dialog.lpfnHook = hook;
            dialog.lCustData = LPARAM(this);
            dialog.Flags = OFN_EXPLORER | OFN_ENABLEHOOK | OFN_FILEMUSTEXIST | OFN_NOCHANGEDIR | OFN_PATHMUSTEXIST;
            if (!closing && GetOpenFileNameW(&dialog)) result = path;
            if (SUCCEEDED(init)) CoUninitialize();
            done = true;
        });
    }
    ~ApkPicker() {
        closing = true;
        if (worker.joinable()) worker.join();
    }
};
#include "settings.h"
struct ToolbarCommands {
    Settings settings;
    ApkPicker picker;
    Adb control;
    std::filesystem::path shot;
    bool pending = false;
    static std::filesystem::path screenshotPath() {
        wchar_t folder[MAX_PATH]{};
        if (FAILED(SHGetFolderPathW(nullptr, CSIDL_MYPICTURES | CSIDL_FLAG_CREATE, nullptr, 0, folder)))
            return {};
        auto dir = std::filesystem::path(folder) / L"Blood Emulator";
        std::error_code ec;
        std::filesystem::create_directories(dir, ec);
        if (ec) return {};
        SYSTEMTIME time{};
        GetLocalTime(&time);
        wchar_t file[96]{};
        swprintf_s(file, L"Screen-%04u%02u%02u-%02u%02u%02u-%03u.png", time.wYear, time.wMonth,
                   time.wDay, time.wHour, time.wMinute, time.wSecond, time.wMilliseconds);
        return dir / file;
    }
    template<class Window> void update(Window &win, const Adb &adb, Installer &installer) {
        if (picker.done && picker.worker.joinable()) {
            picker.worker.join();
            if (!picker.result.empty()) installer.add(picker.result);
        }
        auto &queue = win.toolbar.requests;
        if (control.busy) return;
        auto show = [&](const std::string &msg) {
            installer.show(msg, GetTickCount64());
            win.status = msg;
            win.retitle();
        };
        if (pending) {
            if (control.failed)
                show("Android command failed");
            else if (!shot.empty())
                show("Saved " + shot.u8string());
            pending = false;
            shot.clear();
        }
        if (queue.empty() || win.closed) return;
        auto action = queue.front();
        queue.pop_front();
        control.program = adb.program;
        control.serial = adb.serial;
        if (action == Toolbar::Options) { settings.open(); return; }
        if (action == Toolbar::Install) {
            picker.open();
            return;
        }
        if (action == Toolbar::Capture) {
            shot = screenshotPath();
            if (shot.empty()) {
                show("Cannot create screenshot folder");
                return;
            }
            pending = control.screenshot(shot);
        }
        if (!pending) show("Android controls unavailable");
    }
};
