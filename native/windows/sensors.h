// Single-port virtio consoles. All state belongs to the bus worker and its mutex.
struct Sensors {
    using Clock = std::chrono::steady_clock;
    struct Port {
        U slot = 0;
        std::array<B, 4104> frame{};
        U used = 0, want = 8;
        std::deque<B> output;
        void reset() {
            used = 0;
            want = 8;
            output.clear();
        }
        void reply(const char *text) {
            U size = U(strlen(text));
            if (output.size() + 8 + size > 4096)
                return;
            B header[8];
            put(header, 0x80000002u);
            put(header + 4, size);
            output.insert(output.end(), header, header + 8);
            output.insert(output.end(), text, text + size);
        }
        U receive(Chain &chain) {
            if (output.empty())
                return ~0u;
            U n = 0;
            for (auto &s : chain) {
                require(s.write, "sensor RX direction");
                for (U i = 0; i < s.len && !output.empty(); i++) {
                    s.data[i] = output.front();
                    output.pop_front();
                    ++n;
                }
            }
            return n;
        }
    } control, data;
    Clock::time_point next = Clock::time_point::max();
    Port *port(U slot) {
        if (!slot)
            return nullptr;
        return slot == control.slot ? &control : slot == data.slot ? &data : nullptr;
    }
    void reset() {
        control.reset();
        data.reset();
        next = Clock::time_point::max();
    }
    void submit(Port &p, const B *src, U len) {
        while (len) {
            U take = std::min(len, p.want - p.used);
            memcpy(p.frame.data() + p.used, src, take);
            p.used += take;
            src += take;
            len -= take;
            if (p.used < p.want)
                continue;
            U size = get<U>(p.frame.data() + 4);
            require(size <= 4096, "sensor payload exceeds 4096 bytes");
            p.want = 8 + size;
            if (p.used < p.want)
                continue;
            if (&p == &control && !(get<U>(p.frame.data()) & 0x80000000u) && size >= 12 &&
                !memcmp(p.frame.data() + 8, "list-sensors", 12)) {
                if (next == Clock::time_point::max()) {
                    fprintf(stderr, "sensors: list-sensors, mask 503\n");
                    if (data.slot)
                        next = Clock::now() + std::chrono::seconds(1);
                }
                control.reply("503\n");
            }
            p.used = 0;
            p.want = 8;
        }
    }
    bool tick(Clock::time_point now) {
        if (now < next || !data.slot)
            return false;
        next = now + std::chrono::seconds(1);
        for (auto text : {"acceleration:0:9.80665:0\n", "gyroscope:0:0:0\n", "magnetic:0:5.9:-48.4\n",
                          "light:1000\n", "pressure:1013.25\n"})
            data.reply(text);
        return true;
    }
};
