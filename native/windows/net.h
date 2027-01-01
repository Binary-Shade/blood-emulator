// IPv4 user networking. The bus worker serializes slirp_input and WSAPoll.
struct UserNet {
    static constexpr U header = 12, mtu = 1500;
    using Packet = std::vector<B>;
    HMODULE library{};
    Slirp *stack{};
    SlirpCb cb{};
    SlirpConfig cfg{};
    decltype(&slirp_new) create{};
    decltype(&slirp_cleanup) destroy{};
    decltype(&slirp_input) input{};
    decltype(&slirp_pollfds_fill_socket) fill{};
    decltype(&slirp_pollfds_poll) process{};
    bool winsock = false;
    std::deque<Packet> received;
    std::vector<WSAPOLLFD> sockets;
    Q tx = 0, rx = 0, blocked = 0, dropped = 0;
    template <class F> void bindSymbol(F &fn, const char *name) {
        auto p = GetProcAddress(library, name);
        require(p != nullptr, name);
        static_assert(sizeof p == sizeof fn);
        memcpy(&fn, &p, sizeof fn);
    }
    static slirp_ssize_t enqueue(const void *data, size_t len, void *ctx) {
        auto &net = *static_cast<UserNet *>(ctx);
        if (len < 14 || len > mtu + 14 || net.received.size() >= 256) {
            ++net.dropped;
            return slirp_ssize_t(len);
        }
        try {
            Packet p(header + len);
            memcpy(p.data() + header, data, len);
            net.received.push_back(std::move(p));
        } catch (...) {
            ++net.dropped;
            return -1;
        }
        return slirp_ssize_t(len);
    }
    static int add(SOCKET fd, int flags, void *ctx) {
        auto &s = static_cast<UserNet *>(ctx)->sockets;
        short mask = 0;
        if (flags & SLIRP_POLL_IN)
            mask |= POLLRDNORM;
        if (flags & SLIRP_POLL_OUT)
            mask |= POLLWRNORM;
        if (flags & SLIRP_POLL_PRI)
            mask |= POLLRDBAND;
        try {
            s.push_back({fd, mask, 0});
        } catch (...) {
            return -1;
        }
        return int(s.size() - 1);
    }
    static int events(int idx, void *ctx) {
        auto &s = static_cast<UserNet *>(ctx)->sockets;
        if (idx < 0 || size_t(idx) >= s.size())
            return SLIRP_POLL_ERR;
        auto mask = s[idx].revents;
        int result = 0;
        if (mask & POLLRDNORM)
            result |= SLIRP_POLL_IN;
        if (mask & POLLWRNORM)
            result |= SLIRP_POLL_OUT;
        if (mask & POLLRDBAND)
            result |= SLIRP_POLL_PRI;
        if (mask & (POLLERR | POLLNVAL))
            result |= SLIRP_POLL_ERR;
        if (mask & POLLHUP)
            result |= SLIRP_POLL_HUP;
        return result;
    }
    void start() {
        wchar_t exe[MAX_PATH]{};
        U n = GetModuleFileNameW(nullptr, exe, MAX_PATH);
        require(n && n < MAX_PATH, "network runtime path");
        auto path = std::filesystem::path(exe).parent_path() / "net" / "libslirp-0.dll";
        library = LoadLibraryExW(path.c_str(), nullptr,
                                 LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
        require(library, "load net/libslirp-0.dll (run net-setup.js)");
        bindSymbol(create, "slirp_new");
        bindSymbol(destroy, "slirp_cleanup");
        bindSymbol(input, "slirp_input");
        bindSymbol(fill, "slirp_pollfds_fill_socket");
        bindSymbol(process, "slirp_pollfds_poll");
        WSADATA w{};
        require(!WSAStartup(MAKEWORD(2, 2), &w), "network Winsock");
        winsock = true;
        cb.send_packet = enqueue;
        cb.guest_error = [](const char *msg, void *) { fprintf(stderr, "net: %s\n", msg); };
        cb.clock_get_ns = [](void *) -> int64_t {
            return std::chrono::duration_cast<std::chrono::nanoseconds>(
                       std::chrono::steady_clock::now().time_since_epoch())
                .count();
        };
        cb.register_poll_socket = cb.unregister_poll_socket = [](SOCKET, void *) {};
        cb.notify = [](void *) {};
        cfg.version = 6;
        cfg.in_enabled = true;
        cfg.vnetwork.s_addr = htonl(0x0a000200);
        cfg.vnetmask.s_addr = htonl(0xffffff00);
        cfg.vhost.s_addr = htonl(0x0a000202);
        cfg.vdhcp_start.s_addr = htonl(0x0a00020f);
        cfg.vnameserver.s_addr = htonl(0x0a000203);
        cfg.if_mtu = cfg.if_mru = mtu;
        cfg.disable_host_loopback = true;
        reset();
    }
    void reset() {
        if (stack)
            destroy(stack);
        received.clear();
        stack = create(&cfg, &cb, this);
        require(stack != nullptr, "initialize libslirp");
    }
    ~UserNet() {
        if (stack)
            destroy(stack);
        if (library)
            FreeLibrary(library);
        if (winsock)
            WSACleanup();
    }
    void poll() {
        sockets.clear();
        U timeout = 0;
        fill(stack, &timeout, add, this);
        int n = sockets.empty() ? 0 : WSAPoll(sockets.data(), ULONG(sockets.size()), 0);
        process(stack, n == SOCKET_ERROR, events, this);
    }
    static bool allowed(const B *frame, U n) {
        if (n < 14 || n > mtu + 14 || frame[12] != 8)
            return false;
        if (frame[13] == 6)
            return n >= 42; // ARP
        if (frame[13] != 0 || n < 34 || frame[14] != 0x45)
            return false;
        auto ip = frame + 30;
        if (ip[0] == 127 || ip[0] == 0)
            return false;
        if (ip[0] == 10 && ip[1] == 0 && ip[2] == 2) {
            // Do not expose the gateway as a proxy to host services.
            if (ip[3] == 2)
                return n >= 42 && frame[23] == 17 && frame[36] == 0 && frame[37] == 67;
            if (ip[3] == 3)
                return n >= 42 && (frame[23] == 17 || frame[23] == 6) && frame[36] == 0 &&
                       frame[37] == 53;
            return ip[3] == 255;
        }
        return true;
    }
    U transmit(Chain &c) {
        B packet[header + 14 + mtu];
        U size = 0;
        for (auto s : c) {
            if (s.write || s.len > sizeof packet - size) {
                ++dropped;
                return 0;
            }
            memcpy(packet + size, s.data, s.len);
            size += s.len;
        }
        if (size < header || packet[0] || packet[1] || !allowed(packet + header, size - header)) {
            ++blocked;
            return 0;
        }
        ++tx;
        input(stack, packet + header, int(size - header));
        return 0;
    }
    U receive(Chain &c) {
        if (received.empty())
            return ~0u;
        auto &frame = received.front();
        U count = 0;
        for (auto s : c) {
            require(s.write, "net RX direction");
            U len = std::min(U(frame.size()) - count, s.len);
            memcpy(s.data, frame.data() + count, len);
            count += len;
            if (count == frame.size())
                break;
        }
        if (count != frame.size()) {
            count = 0;
            ++dropped;
        } else
            ++rx;
        received.pop_front();
        return count;
    }
};
