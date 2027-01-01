// Virtio stream transport. Sockets and guest queues share the serialized bus worker.
struct Vsock {
    enum : H { Request = 1, Response, Reset, Shutdown, Rw, CreditUpdate, CreditRequest };
    static constexpr U capacity = 256 * 1024, maxPacket = 65536, adb = 5555;
#pragma pack(push, 1)
    struct Header {
        Q src, dst;
        U sport, dport, len;
        H type, op;
        U flags, alloc, fwd;
    };
#pragma pack(pop)
    static_assert(sizeof(Header) == 44);
    struct Stream {
        SOCKET socket = INVALID_SOCKET;
        U port = 0, sent = 0, peerFwd = 0, peerAlloc = 0, delivered = 0, advertised = 0;
        bool requested = false, established = false, reset = false, credit = false, waiting = false;
        bool eof = false, peerSendClosed = false, peerReceiveClosed = false, finSent = false;
        Q deadline = 0;
        std::vector<B> pending;
        size_t offset = 0;
        U space() const {
            U inFlight = sent - peerFwd;
            return inFlight >= peerAlloc ? 0 : peerAlloc - inFlight;
        }
        ~Stream() {
            if (socket != INVALID_SOCKET)
                closesocket(socket);
        }
        void flush() {
            if (reset)
                return;
            if (offset < pending.size()) {
                int n = send(socket, reinterpret_cast<const char *>(pending.data() + offset),
                             int(pending.size() - offset), 0);
                if (n > 0) {
                    offset += n;
                    delivered += n;
                    credit = true;
                } else if (n == 0 || WSAGetLastError() != WSAEWOULDBLOCK) {
                    reset = true;
                    return;
                }
            }
            if (offset == pending.size()) {
                offset = 0;
                pending.clear();
                if (peerSendClosed && !finSent) {
                    shutdown(socket, SD_SEND);
                    finSent = true;
                }
                if (peerSendClosed && (peerReceiveClosed || eof))
                    reset = true;
            }
        }
    };
    U cid = 0, nextPort = 49152, roundRobin = 0;
    SOCKET listener = INVALID_SOCKET;
    bool started = false;
    std::map<U, Stream> clients;
    std::deque<Header> resets;
    Q tx = 0, rx = 0, accepted = 0, connected = 0;
    void reset() {
        clients.clear();
        resets.clear();
    }
    ~Vsock() {
        reset();
        if (listener != INVALID_SOCKET)
            closesocket(listener);
        if (started)
            WSACleanup();
    }
    void start(U guest, U port) {
        cid = guest;
        if (!port)
            return;
        WSADATA w{};
        require(WSAStartup(MAKEWORD(2, 2), &w) == 0, "WSAStartup");
        started = true;
        listener = WSASocketW(AF_INET, SOCK_STREAM, IPPROTO_TCP, nullptr, 0, WSA_FLAG_NO_HANDLE_INHERIT);
        require(listener != INVALID_SOCKET, "vsock TCP socket");
        BOOL exclusive = TRUE;
        u_long nonblocking = 1;
        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        addr.sin_port = htons(H(port));
        require(setsockopt(listener, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, (char *)&exclusive,
                           sizeof exclusive) == 0 &&
                    ioctlsocket(listener, FIONBIO, &nonblocking) == 0 &&
                    bind(listener, reinterpret_cast<sockaddr *>(&addr), sizeof addr) == 0 &&
                    listen(listener, 8) == 0,
                "cannot bind exclusive loopback listener");
        fprintf(stderr, "vsock: 127.0.0.1:%u -> %u:5555\n", port, cid);
    }
    void poll() {
        if (listener == INVALID_SOCKET)
            return;
        Q now = GetTickCount64();
        if (clients.size() < 16) {
            SOCKET sock = accept(listener, nullptr, nullptr);
            if (sock != INVALID_SOCKET) {
                u_long nb = 1;
                BOOL yes = TRUE;
                if (ioctlsocket(sock, FIONBIO, &nb)) {
                    closesocket(sock);
                    return;
                }
                setsockopt(sock, IPPROTO_TCP, TCP_NODELAY, (char *)&yes, sizeof yes);
                while (nextPort < 49152 || clients.count(nextPort))
                    nextPort = nextPort < 49152 ? 49152 : nextPort + 1;
                auto &s = clients[nextPort];
                s.socket = sock;
                s.port = nextPort++;
                s.deadline = now + 15000;
                ++accepted;
            }
        }
        for (auto &[id, s] : clients) {
            if (s.deadline && now >= s.deadline)
                s.reset = true;
            s.flush();
        }
    }
    void reject(const Header &h) {
        if (h.op != Reset && resets.size() < 32)
            resets.push_back({2, cid, h.dport, h.sport, 0, h.type, Reset, 0, 0, 0});
    }
    U transmit(const Chain &chain) {
        std::vector<B> bytes;
        for (auto span : chain) {
            require(!span.write && bytes.size() + span.len <= maxPacket + sizeof(Header),
                    "vsock TX length");
            bytes.insert(bytes.end(), span.data, span.data + span.len);
        }
        if (bytes.size() < sizeof(Header))
            return 0;
        auto h = get<Header>(bytes.data());
        if (h.src != cid || h.dst != 2)
            return 0;
        auto it = clients.find(h.dport);
        if (h.type != 1 || h.sport != adb || it == clients.end() || h.op == Request) {
            reject(h);
            return 0;
        }
        auto &s = it->second;
        if (h.op == Reset) {
            clients.erase(it);
            return 0;
        }
        if (h.len != bytes.size() - sizeof(Header) || (h.op != Rw && h.len) || !s.requested ||
            (!s.established && h.op != Response) || (h.fwd - s.peerFwd) > (s.sent - s.peerFwd)) {
            s.reset = true;
            return 0;
        }
        s.peerFwd = h.fwd;
        s.peerAlloc = h.alloc;
        if (s.space())
            s.waiting = false;
        switch (h.op) {
        case Response:
            if (s.established) {
                s.reset = true;
                break;
            }
            s.established = true;
            s.deadline = 0;
            ++connected;
            fprintf(stderr, "vsock: connected host port %u to guest %u:5555\n", s.port, cid);
            break;
        case Rw:
            if (s.peerSendClosed || h.len > capacity - (s.pending.size() - s.offset)) {
                s.reset = true;
                break;
            }
            if (s.offset && s.pending.size() + h.len > capacity) {
                s.pending.erase(s.pending.begin(), s.pending.begin() + s.offset);
                s.offset = 0;
            }
            s.pending.insert(s.pending.end(), bytes.begin() + sizeof(Header), bytes.end());
            tx += h.len;
            s.flush();
            break;
        case Shutdown:
            if (h.flags & 1)
                s.peerReceiveClosed = true;
            if (h.flags & 2)
                s.peerSendClosed = true;
            s.deadline = GetTickCount64() + 30000;
            s.flush();
            break;
        case CreditRequest:
            s.credit = true;
            break;
        case CreditUpdate:
            break;
        default:
            s.reset = true;
            break;
        }
        return 0;
    }
    U receive(Chain &chain) {
        if (resets.empty() && clients.empty())
            return ~0u;
        U room = 0;
        for (auto span : chain) {
            require(span.write, "vsock RX direction");
            room += span.len;
        }
        require(room >= sizeof(Header), "vsock RX header");
        B buffer[sizeof(Header) + 4096];
        auto emit = [&](const Header &h) {
            put(buffer, h);
            U len = sizeof(Header) + h.len, done = 0;
            for (auto span : chain) {
                U n = std::min(span.len, len - done);
                memcpy(span.data, buffer + done, n);
                done += n;
                if (done == len)
                    break;
            }
            return len;
        };
        if (!resets.empty()) {
            U n = emit(resets.front());
            resets.pop_front();
            return n;
        }
        auto it = clients.upper_bound(roundRobin);
        for (size_t i = 0; i < clients.size(); ++i, ++it) {
            if (it == clients.end())
                it = clients.begin();
            auto &s = it->second;
            Header h{2, cid, s.port, adb, 0, 1, 0, 0, capacity, s.delivered};
            if (s.reset)
                h.op = Reset;
            else if (!s.requested) {
                h.op = Request;
                s.requested = true;
            } else if (!s.established)
                continue;
            else if (!s.eof && !s.peerReceiveClosed) {
                U want = std::min({U(room - sizeof(Header)), 4096u, s.space()});
                if (want) {
                    int n =
                        recv(s.socket, reinterpret_cast<char *>(buffer + sizeof(Header)), int(want), 0);
                    if (n > 0) {
                        h.op = Rw;
                        h.len = U(n);
                        s.sent += n;
                        rx += n;
                    } else if (n == 0) {
                        h.op = Shutdown;
                        h.flags = 2;
                        s.eof = true;
                        s.deadline = GetTickCount64() + 30000;
                    } else if (WSAGetLastError() != WSAEWOULDBLOCK)
                        h.op = Reset;
                } else if (!s.space() && !s.waiting) {
                    h.op = CreditRequest;
                    s.waiting = true;
                }
            }
            if (!h.op && s.credit)
                h.op = CreditUpdate;
            if (!h.op)
                continue;
            roundRobin = s.port;
            s.credit = false;
            s.advertised = s.delivered;
            if (h.op == Reset)
                clients.erase(it);
            return emit(h);
        }
        return ~0u;
    }
};
