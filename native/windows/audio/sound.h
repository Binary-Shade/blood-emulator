// Included in namespace vio. Only the bus accesses guest memory and used rings.
// WASAPI consumes private PCM copies and marks periods ready for the bus.
struct Sound {
    using Clock = std::chrono::steady_clock;
    using Time = Clock::time_point;
    static constexpr U ok = 0x8000, bad = 0x8001, unsupported = 0x8002;
    static constexpr U frameBytes = 4, rate = 48000, maxBytes = MiB;
    enum State { idle, configured, prepared, playing, stopped };
    struct Packet {
        U head = 0, cursor = 0, latency = 0;
        Chain chain;
        std::vector<B> bytes;
    };
    std::mutex guard;
    State state = idle;
    U buffer = 0, period = 0;
    std::deque<Packet> packets;
    Q frames = 0, underruns = 0, fallbackFrames = 0, completions = 0;
    bool starving = false;
    Time lastEvent{}, clockBase{};
    std::atomic<bool> ready{false};
    std::condition_variable *wake = nullptr;
    WasapiOutput output;

    static U read(const Chain &chain, B *to, U limit) {
        U n = 0;
        for (auto &s : chain)
            if (!s.write) {
                require(s.len <= limit - n, "sound request too large");
                memcpy(to + n, s.data, s.len);
                n += s.len;
            }
        return n;
    }
    static U send(const Chain &chain, const B *from, U size) {
        U n = 0;
        for (auto &s : chain)
            if (s.write) {
                U len = std::min(size - n, s.len);
                memcpy(s.data, from + n, len);
                n += len;
            }
        require(n == size, "short sound response");
        return n;
    }
    static U status(const Chain &chain, U code, U latency = 0) {
        B reply[8];
        put(reply, code);
        put(reply + 4, latency);
        return send(chain, reply, 8);
    }
    void reset() {
        std::lock_guard<std::mutex> lock(guard);
        packets.clear();
        ready = false;
        state = idle;
        starving = false;
        buffer = period = 0;
    }
    U control(const Chain &c, Time now = Clock::now()) {
        B req[64]{}, reply[36]{};
        U n = read(c, req, sizeof req);
        U op = get<U>(req), id = get<U>(req + 4);
        auto respond = [&](U code, U length = 4) {
            put(reply, code);
            return send(c, reply, length);
        };
        if (n < 4)
            return respond(bad);
        if (op == 0x100 || op == 0x200) {
            const U size = op == 0x100 ? 32 : 24;
            if (n < 16 || id || get<U>(req + 8) != 1 || get<U>(req + 12) != size)
                return respond(bad);
            B *info = reply + 4;
            // HDA node 0, output direction 0, no optional PCM features.
            if (op == 0x100) {
                put(info + 8, Q(1) << 5);
                put(info + 16, Q(1) << 7);
                info[25] = info[26] = 2;
            } else {
                info[5] = 2;
                info[6] = 3; // FL
                info[7] = 4; // FR
            }
            return respond(ok, size + 4);
        }
        if (op < 0x101 || op > 0x105)
            return respond(unsupported);
        if (n < 8 || id)
            return respond(bad);
        std::lock_guard<std::mutex> lock(guard);
        switch (op) {
        case 0x101: {
            if (n < 24 || state == playing || !packets.empty())
                return respond(bad);
            U bytes = get<U>(req + 8), chunk = get<U>(req + 12);
            if (get<U>(req + 16) || req[20] != 2 || req[21] != 5 || req[22] != 7)
                return respond(unsupported);
            if (!chunk || chunk % frameBytes || bytes < chunk || bytes > maxBytes || bytes % chunk)
                return respond(bad);
            buffer = bytes;
            period = chunk;
            state = configured;
            fprintf(stderr, "virtio-snd params buffer=%u period=%u frames\n", bytes / 4, chunk / 4);
            break;
        }
        case 0x102:
            if (!buffer || state == playing || !packets.empty())
                return respond(bad);
            state = prepared;
            break;
        case 0x103:
            if (state == playing)
                return respond(bad);
            // Linux sync_stop waits for all outstanding TX messages on RELEASE.
            for (auto &p : packets) {
                p.cursor = U(p.bytes.size());
                p.latency = 0;
            }
            ready = !packets.empty();
            state = buffer ? configured : idle;
            break;
        case 0x104:
            if (state != prepared && state != stopped)
                return respond(bad);
            state = playing;
            starving = false;
            clockBase = now;
            break;
        case 0x105:
            if (state != playing)
                return respond(bad);
            state = stopped;
            break;
        }
        return respond(ok);
    }
    U transmit(const Chain &c, U head) {
        U readable = 0, writable = 0;
        for (auto &s : c)
            (s.write ? writable : readable) += s.len;
        require(writable >= 8, "sound TX status");
        if (readable < 8 || readable > maxBytes + 4 || readable % frameBytes)
            return status(c, bad);
        Packet p;
        p.head = head;
        p.chain = c;
        p.bytes.resize(readable);
        read(c, p.bytes.data(), readable);
        if (get<U>(p.bytes.data()))
            return status(c, bad);
        p.cursor = 4;
        std::lock_guard<std::mutex> lock(guard);
        if ((state != prepared && state != playing && state != stopped) || readable - 4 > buffer ||
            packets.size() >= depth)
            return status(c, bad);
        packets.push_back(std::move(p));
        return ~1u;
    }
    // Called under guard. A period is returned only after all of it has entered
    // the engine. The remaining engine padding is reported in guest PCM bytes.
    void consume(B *dest, U count, U padding) {
        U copied = 0;
        for (auto &p : packets) {
            U len = std::min(U(p.bytes.size()) - p.cursor, count * frameBytes - copied);
            if (!len)
                continue;
            if (dest)
                memcpy(dest + copied, p.bytes.data() + p.cursor, len);
            p.cursor += len;
            copied += len;
            if (p.cursor == p.bytes.size()) {
                p.latency = dest ? padding * frameBytes + copied : 0;
                ready = true;
            }
            if (copied == count * frameBytes)
                break;
        }
        frames += copied / frameBytes;
        bool empty = copied != count * frameBytes;
        if (empty && (!starving || copied))
            ++underruns;
        starving = empty;
        if (ready && wake)
            wake->notify_one();
    }
    bool render(B *dest, U count, U padding, Time now = Clock::now()) {
        memset(dest, 0, count * frameBytes);
        std::lock_guard<std::mutex> lock(guard);
        lastEvent = clockBase = now;
        if (state == playing)
            consume(dest, count, padding);
        return underruns != 0;
    }
    // The bus also acts as a clock if endpoint activation stalls or the default
    // device disappears. Keep fractional frame time between wakeups.
    void tick(Time now) {
        std::lock_guard<std::mutex> lock(guard);
        if (state != playing || now - lastEvent < std::chrono::milliseconds(30) || now <= clockBase)
            return;
        auto us = std::chrono::duration_cast<std::chrono::microseconds>(now - clockBase).count();
        U count = U(std::min<long long>(rate, us * rate / 1000000));
        if (count) {
            consume(nullptr, count, 0);
            fallbackFrames += count;
            clockBase += std::chrono::nanoseconds(1000000000ull * count / rate);
        }
    }
    bool running() {
        std::lock_guard<std::mutex> lock(guard);
        return state == playing;
    }
    bool publish(Ring &q, Memory m) {
        if (!ready)
            return false;
        std::deque<Packet> done;
        {
            std::lock_guard<std::mutex> lock(guard);
            while (!packets.empty() && packets.front().cursor == packets.front().bytes.size()) {
                done.push_back(std::move(packets.front()));
                packets.pop_front();
            }
            ready = false;
        }
        if (done.empty())
            return false;
        q.validate(m);
        B *used = m.at(q.used, 6 + 8 * q.count);
        for (auto &p : done) {
            U n = status(p.chain, ok, p.latency);
            B *slot = used + 4 + 8 * (q.done % q.count);
            put(slot, p.head);
            put(slot + 4, n);
            ++q.done;
            ++completions;
        }
        MemoryBarrier();
        put(used + 2, q.done);
        MemoryBarrier();
        return !(get<H>(m.at(q.avail, 2)) & 1);
    }
    void finish() {
        output.stop();
        fprintf(stderr, "virtio-snd frames=%llu tx=%llu underruns=%llu fallback_frames=%llu\n", frames,
                completions, underruns, fallbackFrames);
    }
};
