// Runs adb commands one after another on its own thread, so the window never waits for them.
struct Adb {
    std::filesystem::path program;
    std::string serial;
    std::thread worker;
    std::atomic<bool> cancel{}, busy{}, failed{};
    std::string output; // Of the last command. Read it only while not busy.
    bool available() const {
        return !program.empty() && !serial.empty();
    }
    // Quotes one argument the way CommandLineToArgvW and the C runtime read it back.
    static std::wstring quote(const std::wstring &text) {
        std::wstring out = L"\"";
        size_t slashes = 0;
        for (wchar_t c : text) {
            if (c == L'\\') {
                ++slashes;
                continue;
            }
            out.append(c == L'"' ? 2 * slashes + 1 : slashes, L'\\');
            slashes = 0;
            out.push_back(c);
        }
        out.append(2 * slashes, L'\\');
        return out + L"\"";
    }
    bool call(const std::vector<std::wstring> &args, DWORD limit, bool capture = false, HANDLE png = nullptr) {
        auto line = quote(program.wstring()) + L" -P 5047";
        for (auto &arg : args)
            line += L" " + quote(arg);
        STARTUPINFOW start{};
        start.cb = sizeof start;
        HANDLE read = nullptr, write = nullptr;
        output.clear();
        if (capture) {
            SECURITY_ATTRIBUTES inherit{sizeof inherit, nullptr, TRUE};
            if (!CreatePipe(&read, &write, &inherit, 1 << 16))
                return false;
            SetHandleInformation(read, HANDLE_FLAG_INHERIT, 0);
            start.dwFlags = STARTF_USESTDHANDLES;
            start.hStdOutput = png ? png : write;
            start.hStdError = write;
        }
        auto drain = [&] {
            DWORD ready = 0, got = 0;
            char text[512];
            while (read && PeekNamedPipe(read, nullptr, 0, nullptr, &ready, nullptr) && ready &&
                   ReadFile(read, text, std::min<DWORD>(ready, sizeof text), &got, nullptr) && got)
                if (output.size() < 8192)
                    output.append(text, got);
        };
        PROCESS_INFORMATION process{};
        // No inherited handles: the adb server stays behind and would keep our log files open.
        // "connect" always runs first and starts the server, so a captured command never does.
        bool started = CreateProcessW(program.c_str(), line.data(), nullptr, nullptr, capture, CREATE_NO_WINDOW,
                                      nullptr, nullptr, &start, &process);
        if (write)
            CloseHandle(write);
        if (!started) {
            if (read)
                CloseHandle(read);
            return false;
        }
        auto end = GetTickCount64() + limit;
        DWORD state;
        while ((state = WaitForSingleObject(process.hProcess, 50)) == WAIT_TIMEOUT && !cancel &&
               GetTickCount64() < end)
            drain();
        drain();
        if (read)
            CloseHandle(read);
        DWORD code = 1;
        if (state == WAIT_OBJECT_0)
            GetExitCodeProcess(process.hProcess, &code);
        else
            { TerminateProcess(process.hProcess, 1); WaitForSingleObject(process.hProcess, 1000); }
        CloseHandle(process.hThread);
        CloseHandle(process.hProcess);
        return code == 0;
    }
    // Each command goes to this virtual machine. Stops at the first one that fails.
    bool run(std::vector<std::vector<std::wstring>> commands, DWORD limit) {
        if (!available() || busy)
            return false;
        if (worker.joinable())
            worker.join();
        busy = true;
        failed = false;
        worker = std::thread([this, commands = std::move(commands), limit] {
            std::wstring device(serial.begin(), serial.end());
            bool ok = call({L"connect", device}, 5000);
            for (auto &command : commands) {
                if (!ok || cancel)
                    break;
                std::vector<std::wstring> args = {L"-s", device};
                args.insert(args.end(), command.begin(), command.end());
                ok = call(args, limit, true);
            }
            failed = !ok;
            busy = false;
        });
        return true;
    }
    bool screenshot(const std::filesystem::path &path) {
        if (!available() || busy) return false;
        if (worker.joinable()) worker.join();
        busy = true;
        worker = std::thread([this, path] {
            std::wstring device(serial.begin(), serial.end());
            failed = true;
            if (call({L"connect", device}, 5000) && !cancel) {
                SECURITY_ATTRIBUTES attr{sizeof attr, nullptr, TRUE};
                HANDLE file = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, 0, &attr,
                                          CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
                if (file != INVALID_HANDLE_VALUE) {
                    bool ok = call({L"-s", device, L"exec-out", L"screencap", L"-p"}, 15000, true, file);
                    B end[12]{};
                    constexpr B trailer[] = {0,0,0,0,73,69,78,68,174,66,96,130};
                    DWORD got = 0;
                    ok = ok && SetFilePointer(file, -12, nullptr, FILE_END) != INVALID_SET_FILE_POINTER &&
                         ReadFile(file, end, sizeof end, &got, nullptr) && got == sizeof end &&
                         !memcmp(end, trailer, sizeof end);
                    CloseHandle(file);
                    if (!ok) DeleteFileW(path.c_str());
                    failed = !ok;
                }
            }
            busy = false;
        });
        return true;
    }
    void stop() {
        cancel = true;
        if (worker.joinable())
            worker.join();
        cancel = false;
    }
    ~Adb() {
        stop();
    }
};
// Installs APK files that were dropped on the window, one after another.
struct Installer {
    std::deque<std::filesystem::path> files;
    std::string current, text;
    ULONGLONG until = 0, next = 0;
    static std::string reason(const std::string &output) {
        auto at = output.find("INSTALL_");
        if (at == output.npos)
            return "Android did not answer";
        auto end = output.find_first_of(" ]:\r\n", at);
        auto code = output.substr(at, end == output.npos ? end : end - at);
        if (code == "INSTALL_FAILED_NO_MATCHING_ABIS")
            return "this game is 32-bit, only 64-bit games work";
        if (code == "INSTALL_FAILED_INSUFFICIENT_STORAGE")
            return "not enough space in Android";
        if (code == "INSTALL_FAILED_UPDATE_INCOMPATIBLE")
            return "a version with a different signature is installed, remove it first";
        if (code == "INSTALL_FAILED_VERSION_DOWNGRADE")
            return "a newer version is installed";
        if (code == "INSTALL_FAILED_MISSING_SPLIT")
            return "this APK is only one part of the game";
        return code;
    }
    void add(const std::filesystem::path &file) {
        auto ending = file.extension().wstring();
        if (_wcsicmp(ending.c_str(), L".apk"))
            show("Only .apk files can be installed", GetTickCount64());
        else if (files.size() < 32)
            files.push_back(file);
    }
    void show(const std::string &message, ULONGLONG now) {
        text = message;
        until = now + 10000;
        next = now + 3000; // Keep each result readable before the next install starts
    }
    // Returns true when the text changed.
    bool update(Adb &adb, ULONGLONG now) {
        auto before = text;
        if (!current.empty() && !adb.busy) {
            bool ok = !adb.failed && adb.output.find("Success") != std::string::npos;
            show(ok ? "Installed " + current : "Could not install " + current + ": " + reason(adb.output), now);
            current.clear();
        }
        if (current.empty() && !files.empty() && !adb.busy && now >= next) {
            auto file = files.front();
            files.pop_front();
            if (adb.run({{L"install", L"-r", file.wstring()}}, 300000)) {
                current = file.filename().u8string();
                text = "Installing " + current + "...";
            } else
                show("Installing is not set up", now);
        } else if (current.empty() && !text.empty() && now >= until)
            text.clear();
        return text != before;
    }
};
// Lets Android save and switch itself off before the virtual machine stops.
struct Shutdown {
    bool asked = false;
    ULONGLONG deadline = 0;
    // Returns true when the machine must stop now: the second request, or no way to ask Android.
    bool request(Adb &adb, ULONGLONG now) {
        if (asked || !adb.available())
            return true;
        asked = true;
        deadline = now + 20000;
        adb.stop(); // For example a running install
        // Going to the home screen first makes the game save.
        return !adb.run({{L"shell", L"input keyevent KEYCODE_HOME; sleep 1; sync; reboot -p"}}, 15000);
    }
    bool expired(const Adb &adb, ULONGLONG now) {
        if (asked && adb.failed)
            deadline = std::min(deadline, now + 8000); // adb also reports a failure when Android went away
        return asked && now >= deadline;
    }
};
