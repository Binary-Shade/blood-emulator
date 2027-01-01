#pragma once
// Owned by the settings thread. The live board retains its immutable startup settings.
struct Preferences {
    std::filesystem::path dir;
    std::string original, slot = "09";
    static std::string read(const std::filesystem::path &path) {
        std::ifstream f(path, std::ios::binary);
        require(f.good(), "Cannot read settings");
        return std::string(std::istreambuf_iterator<char>(f), {});
    }
    explicit Preferences(std::filesystem::path path) : dir(path), original(read(dir / "machine.cfg")) {
        std::istringstream stream(original);
        for (std::string line; std::getline(stream, line);) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (line.rfind("#audio_slot=", 0) == 0) slot = line.substr(12);
            if (line.rfind("audio=", 0) == 0 && line != "audio=none") slot = line.substr(6);
        }
        Machine::number(slot, 1, 31, 16);
    }
    using Values = std::array<std::string, 5>;
    void save(const Values &values) {
        auto file = dir / "machine.cfg", backup = dir / "machine.cfg.bak";
        std::string next, line;
        const std::string bom = "\xef\xbb\xbf";
        bool prefix = original.rfind(bom, 0) == 0;
        if (prefix) next = bom;
        std::istringstream in(original.substr(prefix ? 3 : 0));
        const std::string nl = original.find("\r\n") == original.npos ? "\n" : "\r\n";
        while (std::getline(in, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            auto k = line.substr(0, line.find('='));
            if (k != "display" && k != "width" && k != "height" && k != "refresh" && k != "cpus" &&
                k != "ram_mib" && k != "audio" && k != "#audio_slot" && k != "density")
                next += line + nl;
        }
        auto &resolution = values[0];
        U dpi = resolution == "1280x720" ? 160 : resolution == "1600x900" ? 200 : 240;
        next += "display=" + resolution + nl + "density=" + std::to_string(dpi) + nl +
                "refresh=" + values[1] + nl + "cpus=" + values[2] + nl + "ram_mib=" + values[3] + nl;
        next += values[4] == "On" ? "audio=" + slot + nl : "#audio_slot=" + slot + nl + "audio=none" + nl;
        wchar_t temp[MAX_PATH]{};
        require(GetTempFileNameW(dir.c_str(), L"cfg", 0, temp) != 0, "Cannot create temporary file");
        try {
            std::ofstream out(temp, std::ios::binary);
            out << next;
            out.close();
            require(out.good(), "Cannot write settings");
            Machine validated(dir, temp);
            require(read(file) == original, "Settings changed elsewhere. Reopen settings.");
            require(ReplaceFileW(file.c_str(), temp, backup.c_str(), 0, nullptr, nullptr) != 0,
                    "Cannot replace machine.cfg");
        } catch (...) {
            DeleteFileW(temp);
            throw;
        }
    }
};

struct Settings {
    std::thread thread;
    std::atomic<bool> stop{false}, finished{false};
    std::atomic<HWND> window{};
    std::filesystem::path dir;
    HWND boxes[5]{}, note{}, heads[3]{}, hot{};
    HFONT font{}, bold{};
    HBRUSH back{};
    int dpi = 96;
    bool failed = false;
    std::vector<int> lines;
    int px(int x) const { return ui::scaled(x, dpi); }
    Preferences *prefs = nullptr;
    // What the user reads. The list itself keeps the values of machine.cfg.
    static std::wstring label(int box, std::wstring v) {
        if (box == 0) {
            auto x = v.find(L'x');
            return x == v.npos ? v : v.substr(0, x) + L" \x00d7 " + v.substr(x + 1);
        }
        if (box == 1) return v + L" Hz";
        if (box == 3 && v != L"Auto") {
            int mb = _wtoi(v.c_str());
            return mb % 1024 ? v + L" MB" : std::to_wstring(mb / 1024) + L" GB";
        }
        return v;
    }
    std::wstring choice(int box) const {
        wchar_t value[48]{};
        GetWindowTextW(boxes[box], value, 48);
        return label(box, value);
    }
    void textAt(HDC dc, RECT r, const std::wstring &value, UINT how) const {
        auto old = SelectObject(dc, font);
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, ui::text);
        DrawTextW(dc, value.c_str(), -1, &r, how | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
        SelectObject(dc, old);
    }
    void paintBox(HDC dc, HWND w, int box) const {
        RECT r{};
        GetClientRect(w, &r);
        ui::Canvas c(r.right, r.bottom);
        ui::fill(c.dc, r, ui::panel);
        bool focus = GetFocus() == w;
        if (focus) c.box(r, px(3), ui::dim);
        RECT inner{r.left + focus, r.top + focus, r.right - focus, r.bottom - focus};
        c.box(inner, px(3), hot == w ? ui::fieldHot : ui::field);
        RECT text{px(12), 0, r.right - px(30), r.bottom};
        textAt(c.dc, text, choice(box), DT_LEFT);
        auto pen = CreatePen(PS_SOLID, std::max(1, px(1)), ui::text);
        auto old = SelectObject(c.dc, pen);
        int x = r.right - px(18), y = r.bottom / 2 - px(2), d = px(4);
        POINT arrow[] = {{x - d, y}, {x, y + d}, {x + d + 1, y - 1}};
        Polyline(c.dc, arrow, 3);
        SelectObject(c.dc, old);
        DeleteObject(pen);
        c.show(dc);
    }
    static LRESULT CALLBACK part(HWND w, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR id, DWORD_PTR data) {
        auto &self = *reinterpret_cast<Settings *>(data);
        if (msg == WM_MOUSEMOVE && self.hot != w) {
            TRACKMOUSEEVENT track{sizeof track, TME_LEAVE, w, 0};
            TrackMouseEvent(&track);
            if (self.hot) InvalidateRect(self.hot, nullptr, FALSE);
            self.hot = w;
            InvalidateRect(w, nullptr, FALSE);
        } else if (msg == WM_MOUSELEAVE) {
            if (self.hot == w) self.hot = nullptr;
            InvalidateRect(w, nullptr, FALSE);
        } else if (msg == WM_NCDESTROY)
            RemoveWindowSubclass(w, part, id);
        else if (id < 5 && msg == WM_ERASEBKGND)
            return 1;
        else if (id < 5 && msg == WM_PAINT) {
            PAINTSTRUCT ps{};
            auto dc = BeginPaint(w, &ps);
            self.paintBox(dc, w, int(id));
            EndPaint(w, &ps);
            return 0;
        }
        return DefSubclassProc(w, msg, wp, lp);
    }
    void drawItem(const DRAWITEMSTRUCT &item) const {
        if (item.CtlType == ODT_COMBOBOX) {
            int box = int(item.CtlID) - 100;
            if (box < 0 || box > 4) return;
            if (item.itemState & ODS_COMBOBOXEDIT) {
                InvalidateRect(boxes[box], nullptr, FALSE);
                return;
            }
            ui::fill(item.hDC, item.rcItem, item.itemState & ODS_SELECTED ? ui::red : ui::field);
            if (item.itemID == UINT(-1)) return;
            wchar_t value[48]{};
            SendMessageW(item.hwndItem, CB_GETLBTEXT, item.itemID, LPARAM(value));
            RECT text = item.rcItem;
            text.left += px(12);
            textAt(item.hDC, text, label(box, value), DT_LEFT);
            return;
        }
        ui::Canvas c(item.rcItem.right, item.rcItem.bottom);
        ui::fill(c.dc, item.rcItem, ui::panel);
        bool save = item.CtlID == IDOK, down = item.itemState & ODS_SELECTED, over = hot == item.hwndItem;
        RECT r = item.rcItem;
        if (item.itemState & ODS_FOCUS) {
            c.box(r, px(3), ui::text);
            InflateRect(&r, -px(1), -px(1));
        }
        c.box(r, px(3), save ? down ? ui::redDown : over ? ui::redHot : ui::red
                             : down ? ui::line : over ? ui::fieldHot : ui::field);
        textAt(c.dc, item.rcItem, save ? L"Save" : L"Cancel", DT_CENTER);
        c.show(item.hDC);
    }
    static LRESULT CALLBACK proc(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
        if (msg == WM_NCCREATE)
            SetWindowLongPtrW(w, GWLP_USERDATA, LONG_PTR(reinterpret_cast<CREATESTRUCTW *>(lp)->lpCreateParams));
        auto self = reinterpret_cast<Settings *>(GetWindowLongPtrW(w, GWLP_USERDATA));
        if (!self) return DefWindowProcW(w, msg, wp, lp);
        switch (msg) {
        case WM_COMMAND:
            if (LOWORD(wp) >= 100 && LOWORD(wp) < 105) {
                InvalidateRect(HWND(lp), nullptr, FALSE);
                return 0;
            }
            if (LOWORD(wp) == IDCANCEL) { DestroyWindow(w); return 0; }
            if (LOWORD(wp) == IDOK) {
                try {
                    Preferences::Values v;
                    for (int i = 0; i < 5; ++i) {
                        wchar_t value[48]{};
                        require(GetWindowTextW(self->boxes[i], value, 48) > 0, "Choose all five settings");
                        v[i] = std::filesystem::path(value).u8string();
                    }
                    if (v[3] == "Auto") v[3] = "auto";
                    self->prefs->save(v);
                    DestroyWindow(w);
                } catch (const std::exception &e) {
                    self->failed = true;
                    SetWindowTextA(self->note, (std::string("Not saved: ") + e.what()).c_str());
                }
                return 0;
            }
            break;
        case WM_MEASUREITEM:
            reinterpret_cast<MEASUREITEMSTRUCT *>(lp)->itemHeight = UINT(self->px(28));
            return TRUE;
        case WM_DRAWITEM:
            self->drawItem(*reinterpret_cast<const DRAWITEMSTRUCT *>(lp));
            return TRUE;
        case WM_CTLCOLORSTATIC: {
            auto dc = reinterpret_cast<HDC>(wp);
            auto child = HWND(lp);
            bool head = std::find(std::begin(self->heads), std::end(self->heads), child) != std::end(self->heads);
            SetBkColor(dc, ui::panel);
            SetTextColor(dc, child == self->note ? (self->failed ? RGB(0xff, 0x8a, 0x96) : ui::dim)
                             : GetDlgCtrlID(child) == 90 ? ui::dim : head ? RGB(255, 255, 255) : ui::text);
            return LRESULT(self->back);
        }
        case WM_CTLCOLORLISTBOX:
            SetBkColor(reinterpret_cast<HDC>(wp), ui::field);
            return LRESULT(self->back);
        case WM_ERASEBKGND: {
            RECT r{};
            GetClientRect(w, &r);
            auto dc = reinterpret_cast<HDC>(wp);
            ui::fill(dc, r, ui::panel);
            for (int y : self->lines) {
                RECT l{self->px(24), y, r.right - self->px(24), y + 1};
                ui::fill(dc, l, ui::line);
            }
            return 1;
        }
        case WM_TIMER:
            if (self->stop) DestroyWindow(w);
            return 0;
        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;
        }
        return DefWindowProcW(w, msg, wp, lp);
    }
    void release() {
        for (HGDIOBJ item : {HGDIOBJ(font), HGDIOBJ(bold), HGDIOBJ(back)})
            if (item) DeleteObject(item);
        font = bold = nullptr;
        back = nullptr;
    }
    void run(bool show) {
        Preferences config(dir);
        Machine current(dir);
        prefs = &config;
        failed = false;
        hot = nullptr;
        WNDCLASSW cls{};
        cls.lpfnWndProc = proc;
        cls.hInstance = GetModuleHandleW(nullptr);
        cls.lpszClassName = L"BloodSettings";
        cls.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
        require(RegisterClassW(&cls) || GetLastError() == ERROR_CLASS_ALREADY_EXISTS, "settings class");
        release();
        dpi = int(GetDpiForSystem());
        font = ui::font(15, dpi);
        bold = ui::font(16, dpi, FW_SEMIBOLD);
        back = CreateSolidBrush(ui::panel);
        const DWORD style = WS_CAPTION | WS_SYSMENU | WS_CLIPCHILDREN;
        RECT size{0, 0, px(448), px(520)}, over{};
        AdjustWindowRectExForDpi(&size, style, FALSE, WS_EX_CONTROLPARENT, dpi);
        int width = size.right - size.left, height = size.bottom - size.top;
        if (!show || !GetWindowRect(GetForegroundWindow(), &over))
            SystemParametersInfoW(SPI_GETWORKAREA, 0, &over, 0);
        HWND w = CreateWindowExW(WS_EX_CONTROLPARENT, cls.lpszClassName, L"Emulator settings", style,
                                 std::max(0L, (over.left + over.right - width) / 2), std::max(0L, (over.top + over.bottom - height) / 2),
                                 width, height, nullptr, nullptr, cls.hInstance, this);
        require(w, "settings window");
        ui::darkCaption(w);
        HICON icon = ui::icon(GetSystemMetricsForDpi(SM_CXSMICON, dpi));
        SendMessageW(w, WM_SETICON, ICON_SMALL, LPARAM(icon));
        auto control = [&](const wchar_t *kind, const wchar_t *text, int id, DWORD how, int x, int y, int cx, int cy) {
            auto child = CreateWindowW(kind, text, WS_CHILD | WS_VISIBLE | how, px(x), px(y), px(cx), px(cy), w,
                                       HMENU(INT_PTR(id)), cls.hInstance, nullptr);
            require(child, "settings control");
            SendMessageW(child, WM_SETFONT, WPARAM(font), TRUE);
            return child;
        };
        MEMORYSTATUSEX mem{sizeof(mem)};
        GlobalMemoryStatusEx(&mem);
        wchar_t memory[128]{};
        swprintf_s(memory, L"Free PC memory now: %.1f GB. Auto takes what fits.", double(mem.ullAvailPhys) / (1ull << 30));
        const wchar_t *titles[] = {L"Display", L"Performance", L"Sound"};
        const wchar_t *labels[] = {L"Resolution", L"Refresh rate", L"Processors", L"Memory", L"Audio output"};
        const int tops[] = {18, 176, 332}, rows[] = {50, 92, 208, 250, 364};
        lines = {px(162), px(318), px(410)};
        std::vector<std::wstring> choices[] = {{L"1280x720", L"1600x900", L"1920x1080"},
            {L"60", L"90", L"120"}, {L"2", L"4", L"6", L"8"}, {L"Auto", L"2048", L"3072", L"4096"}, {L"On", L"Off"}};
        std::wstring selected[] = {std::to_wstring(current.width) + L"x" + std::to_wstring(current.height),
            std::to_wstring(current.refresh ? current.refresh : 60), std::to_wstring(current.cpus),
            current.bytes ? std::to_wstring(current.bytes / MiB) : L"Auto", current.audioSlot ? L"On" : L"Off"};
        for (int i = 0; i < 3; ++i) {
            heads[i] = control(L"STATIC", titles[i], 0, 0, 24, tops[i], 300, 24);
            SendMessageW(heads[i], WM_SETFONT, WPARAM(bold), TRUE);
        }
        for (int i = 0; i < 5; ++i) {
            control(L"STATIC", labels[i], 0, SS_CENTERIMAGE, 24, rows[i], 180, 34);
            boxes[i] = control(L"COMBOBOX", L"", 100 + i, WS_TABSTOP | WS_VSCROLL | CBS_DROPDOWNLIST | CBS_OWNERDRAWFIXED | CBS_HASSTRINGS,
                               250, rows[i], 174, 240);
            SendMessageW(boxes[i], CB_SETITEMHEIGHT, WPARAM(-1), px(28));
            SendMessageW(boxes[i], CB_SETITEMHEIGHT, 0, px(30));
            SetWindowTheme(boxes[i], L"DarkMode_CFD", nullptr);
            for (auto &v : choices[i])
                SendMessageW(boxes[i], CB_ADDSTRING, 0, LPARAM(v.c_str()));
            // A value that was written by hand stays available.
            if (SendMessageW(boxes[i], CB_FINDSTRINGEXACT, WPARAM(-1), LPARAM(selected[i].c_str())) == CB_ERR)
                SendMessageW(boxes[i], CB_ADDSTRING, 0, LPARAM(selected[i].c_str()));
            SendMessageW(boxes[i], CB_SETCURSEL,
                         SendMessageW(boxes[i], CB_FINDSTRINGEXACT, WPARAM(-1), LPARAM(selected[i].c_str())), 0);
            SetWindowSubclass(boxes[i], part, UINT_PTR(i), DWORD_PTR(this));
        }
        control(L"STATIC", L"Lower values run faster on a busy PC.", 90, 0, 24, 134, 400, 22);
        control(L"STATIC", memory, 90, 0, 24, 290, 400, 22);
        note = control(L"STATIC", L"Changes apply the next time you start the emulator. Text size follows the resolution.",
                       0, 0, 24, 420, 400, 44);
        int id = 5;
        for (auto button : {control(L"BUTTON", L"Cancel", IDCANCEL, WS_TABSTOP | BS_OWNERDRAW, 212, 470, 100, 34),
                            control(L"BUTTON", L"Save", IDOK, WS_TABSTOP | BS_OWNERDRAW, 324, 470, 100, 34)})
            SetWindowSubclass(button, part, UINT_PTR(id++), DWORD_PTR(this));
        require(SetTimer(w, 1, 150, nullptr) != 0, "settings shutdown timer");
        if (show) {
            ShowWindow(w, SW_SHOW);
            SetForegroundWindow(w);
            SetFocus(boxes[0]);
        }
        window = w;
        MSG m{};
        while (GetMessageW(&m, nullptr, 0, 0) > 0)
            if (!IsDialogMessageW(w, &m)) {
                TranslateMessage(&m);
                DispatchMessageW(&m);
            }
        if (icon) DestroyIcon(icon);
    }
    void open(bool show = true) {
        if (thread.joinable()) {
            if (!finished) { if (window) SetForegroundWindow(window); return; }
            thread.join();
        }
        finished = false;
        thread = std::thread([this, show] {
            try { run(show); }
            catch (const std::exception &ex) { fprintf(stderr, "settings: %s\n", ex.what()); }
            window = nullptr;
            finished = true;
        });
    }
    ~Settings() {
        stop = true;
        if (thread.joinable()) thread.join();
        release();
    }
};
