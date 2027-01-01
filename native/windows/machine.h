#pragma once
#include "board.h"
#include <charconv>
#include <algorithm>
struct Machine {
    static constexpr Q gpuBase = 8ull << 30, gpuSize = 2ull << 30;
    static constexpr Q lowEnd = 3ull << 30, highBase = 4ull << 30;
    static constexpr Q maxRam = lowEnd + gpuBase - highBase;
    static constexpr U lowBytes(Q total) { return U(total < lowEnd ? total : lowEnd); }
    static constexpr Q highBytes(Q total) { return total - lowBytes(total); }
    struct Choice { Q bytes; bool warning; };
    static Choice chooseRam(Q requested, Q available, bool gpu) {
        const Q minimum = (1024ull + (gpu ? 768 : 0)) * MiB;
        const Q preferred = minimum + 1024ull * MiB;
        if (!requested) {
            for (Q size : {4096ull, 3584ull, 3072ull, 2560ull, 2048ull})
                if (available >= size * MiB + preferred)
                    return {size * MiB, false};
            requested = 2048ull * MiB;
        }
        if (requested > maxRam || available < requested + minimum)
            return {0, false};
        return {requested, available < requested + preferred};
    }
    bool accelerated = false;
    struct Drive {
        U slot;
        std::filesystem::path path;
        bool ro;
    };
    U vsockSlot = 0, guestCid = 0, forwardPort = 0, audioSlot = 0;
    static U parseForward(const std::string &value) {
        constexpr char prefix[] = "127.0.0.1:", suffix[] = ",vsock:5555";
        auto comma = value.find(',');
        require(value.compare(0, sizeof(prefix) - 1, prefix) == 0 && comma != value.npos &&
                    value.substr(comma) == suffix,
                "forward must be 127.0.0.1:PORT,vsock:5555");
        return number(value.substr(sizeof(prefix) - 1, comma - (sizeof(prefix) - 1)), 1, 65535);
    }
    std::vector<Drive> disks;
    U sensorControl = 0, sensorData = 0;
    std::vector<std::pair<U, std::filesystem::path>> consoles;
    Q bytes = 4096ull * MiB;
    U cpus = 2, timeout = 120000;
    std::filesystem::path kernel, initrd, keymaps, adb;
    U width = 1280, height = 720;
    U userNet = 0, refresh = 0, density = 0;
    std::vector<U> adapters;
    bool window = true, serialInput = false, rgba = false, fps = false;
    std::filesystem::path logs;
    std::string cmdline, ready;
    static U number(const std::string &s, U min, U max, int radix = 10) {
        U value = 0;
        auto end = s.data() + s.size();
        auto r = std::from_chars(s.data(), end, value, radix);
        require(r.ec == std::errc{} && r.ptr == end && value >= min && value <= max, "machine number");
        return value;
    }
    explicit Machine(const std::filesystem::path &dir, const std::filesystem::path &name = "machine.cfg") {
        logs = dir / "logs";
        std::ifstream file(dir / name);
        require(file.good(), "open machine.cfg");
        auto path = [&](const std::string &s) {
            auto p = std::filesystem::u8path(s);
            require(!p.empty() && !p.has_root_path(), "relative path required");
            for (auto &part : p)
                require(part != "..", "parent path");
            return dir / p;
        };
        std::set<std::string> keys;
        std::set<U> slots;
        std::string s;
        while (std::getline(file, s)) {
            if (s.compare(0, 3, "\xef\xbb\xbf") == 0)
                s.erase(0, 3);
            if (s.empty() || s[0] == '#')
                continue;
            auto pos = s.find('=');
            require(pos != s.npos && s.find('\0') == s.npos, "machine syntax");
            auto key = s.substr(0, pos), v = s.substr(pos + 1);
            require(key == "net" || key == "disk" || key == "console" || keys.insert(key).second,
                    "duplicate machine key");
            if (key == "ram_mib")
                bytes = v == "auto" ? 0 : Q(number(v, 128, U(maxRam / MiB))) * MiB;
            else if (key == "cpus")
                cpus = number(v, 1, 8);
            else if (key == "timeout_s")
                timeout = number(v, 1, 86400) * 1000;
            else if (key == "gpu") {
#ifdef EMU_GFXSTREAM
                require(v == "gfxstream", "gpu must be gfxstream");
                accelerated = true;
#else
                throw std::runtime_error("requires EMU_GFXSTREAM build");
#endif
            } else if (key == "display_order") {
                require(v == "rgba" || v == "bgra", "display_order must be rgba or bgra");
                rgba = v == "rgba";
            } else if (key == "display") {
                auto x = v.find('x');
                require(x != v.npos, "display syntax");
                width = number(v.substr(0, x), 64, 4096);
                height = number(v.substr(x + 1), 64, 4096);
            } else if (key == "console") {
                auto comma = v.find(',');
                require(comma != v.npos, "console syntax");
                U slot = number(v.substr(0, comma), 12, 31, 16);
                require(slots.insert(slot).second, "duplicate console slot");
                auto dest = v.substr(comma + 1);
                if (!dest.empty() && dest.front() == '@') {
                    require(dest == "@sensors-control" || dest == "@sensors-data",
                            "unknown console service");
                    U &service = dest == "@sensors-control" ? sensorControl : sensorData;
                    require(!service, "duplicate console service");
                    service = slot;
                    dest.clear();
                }
                consoles.emplace_back(slot, dest.empty() ? std::filesystem::path{} : path(dest));
            } else if (key == "width")
                width = number(v, 64, 4096);
            else if (key == "height")
                height = number(v, 64, 4096);
            else if (key == "serial_input")
                serialInput = number(v, 0, 1) != 0;
            else if (key == "density")
                density = number(v, 160, 240);
            else if (key == "refresh")
                refresh = number(v, 60, 240);
            else if (key == "adb")
                adb = std::filesystem::absolute(std::filesystem::u8path(v));
            else if (key == "keymaps")
                keymaps = std::filesystem::absolute(std::filesystem::u8path(v));
            else if (key == "fps")
                fps = number(v, 0, 1) != 0;
            else if (key == "window")
                window = number(v, 0, 1) != 0;
            else if (key == "kernel")
                kernel = path(v);
            else if (key == "initrd")
                initrd = path(v);
            else if (key == "cmdline")
                cmdline = v;
            else if (key == "ready")
                ready = v;
            else if (key == "net") {
                auto sep = v.find(',');
                require(sep != v.npos, "net syntax");
                U slot = number(v.substr(0, sep), 1, 6, 16);
                require(slots.insert(slot).second, "duplicate disk or NIC slot");
                auto kind = v.substr(sep + 1);
                if (kind == "user") {
                    require(!userNet, "only one user-mode NAT adapter");
                    userNet = slot;
                } else
                    require(kind == "none", "net mode must be user or none");
                adapters.push_back(slot);
            } else if (key == "audio") {
                if (v != "none")
                    audioSlot = number(v, 1, 31, 16);
            } else if (key == "vsock") {
                auto comma = v.find(',');
                require(comma != v.npos, "vsock syntax");
                vsockSlot = number(v.substr(0, comma), 7, 7, 16);
                guestCid = number(v.substr(comma + 1), 3, 0xfffffffeu);
            } else if (key == "forward")
                forwardPort = parseForward(v);
            else if (key == "disk") {
                auto a = v.find(','), b = v.rfind(',');
                require(a < b, "disk syntax");
                U slot = number(v.substr(0, a), 3, 6, 16);
                auto flags = v.substr(b + 1);
                require(slots.insert(slot).second && (flags == "ro" || flags == "rw"),
                        "disk slot or flags");
                disks.push_back({slot, path(v.substr(a + 1, b - a - 1)), flags == "ro"});
            } else
                throw std::runtime_error("unknown machine key");
        }
        require(!forwardPort || vsockSlot, "forward requires vsock");
        if (consoles.empty())
            consoles = {{9, logs / "hvc0.log"}, {12, logs / "hvc1.log"}, {13, logs / "hvc2.log"}};
        if (audioSlot) {
            require(std::find(adapters.begin(), adapters.end(), audioSlot) == adapters.end() &&
                        !slots.count(audioSlot) && audioSlot != vsockSlot && audioSlot != 8 &&
                        audioSlot != 10 && audioSlot != 11, "occupied audio slot");
            for (const auto &port : consoles)
                require(port.first != audioSlot, "audio slot occupied by console");
        }
        require(file.eof() && !kernel.empty() && !initrd.empty() && keys.count("cmdline"),
                "incomplete machine");
    }
};
