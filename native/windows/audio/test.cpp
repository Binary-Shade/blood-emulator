// No VM, disks or guest image. --wasapi and --latency output silence only.
#include "../virtio.h"
#include <cmath>
using namespace vio;

struct Guest {
    Bus bus;
    std::vector<B> bytes = std::vector<B>(256 * 1024);
    Device &device = bus.functions[5];
    Pci &pci = bus.pci[5];
    Sound &sound = bus.sound;
    Ring &tx = device.rings[2];

    Guest() {
        bus.memory = {bytes.data(), U(bytes.size())};
        device.type = 25;
        device.queues = 4;
        device.status = 15;
        pci.init(9, 25);
        pci.cfg[4] = 6;
        require(get<U>(pci.cfg) == 0x10591af4 && pci.vectors == 5 && get<U>(pci.cfg + 0x6c) == 16,
                "sound PCI identity");
        WHV_EMULATOR_MEMORY_ACCESS_INFO io{};
        io.AccessSize = 4;
        pci.access(nullptr, device, bus.memory, 0x2104, io);
        require(get<U>(io.Data) == 1, "playback stream count");
        io.Direction = 1;
        put(io.Data, 3u);
        require(pci.access(nullptr, device, bus.memory, 0x100c, io), "fourth queue notification");
        for (U i = 0; i < 4; i++) {
            Ring &q = device.rings[i];
            q.desc = 4096 + 4096 * i;
            q.avail = q.desc + 1024;
            q.used = q.desc + 2048;
            q.enabled = true;
            q.count = 16;
        }
    }
    void submit(Ring &q, H head) {
        put(bytes.data() + q.avail + 4 + 2 * (q.last % q.count), head);
        put(bytes.data() + q.avail + 2, H(q.last + 1));
        bus.service(device, &pci);
    }
    B *control(U op, U arg = 0, U expected = Sound::ok) {
        auto &q = device.rings[0];
        B *p = bytes.data() + 24576, *r = p + 128;
        memset(p, 0, 256);
        put(p, op);
        if (op == 0x100 || op == 0x200) {
            put(p + 8, 1u);
            put(p + 12, op == 0x100 ? 32u : 24u);
        } else if (op == 0x101) {
            put(p + 8, arg * 4);
            put(p + 12, arg);
            p[20] = 2;
            p[21] = 5;
            p[22] = 7;
        }
        put(bytes.data() + q.desc, Descriptor{24576, 24, 1, 1});
        put(bytes.data() + q.desc + 16, Descriptor{24576 + 128, 4, 3, 2});
        put(bytes.data() + q.desc + 32, Descriptor{24576 + 132, 32, 2, 0});
        submit(q, 0);
        require(q.done == q.last && get<U>(r) == expected, "sound control reply");
        return r + 4;
    }
    B *queue(U index, const B *samples, U size) {
        const U pos = 32768 + index * 32768;
        B *p = bytes.data() + pos;
        memset(p, 0, 4);
        memcpy(p + 4, samples, size);
        B *reply = p + size + 4;
        memset(reply, 0xff, 8);
        H head = H(index * 4);
        B *d = bytes.data() + tx.desc + head * 16;
        put(d, Descriptor{pos, 4, 1, H(head + 1)});
        put(d + 16, Descriptor{pos + 4, size / 2, 1, H(head + 2)});
        put(d + 32, Descriptor{pos + 4 + size / 2, size - size / 2, 1, H(head + 3)});
        put(d + 48, Descriptor{pos + 4 + size, 8, 2, 0});
        submit(tx, head);
        return reply;
    }
    void pump() { bus.service(device, &pci); }
};

static void fakeGuest() {
    Guest g;
    auto &s = g.sound;
    B *info = g.control(0x100);
    require(get<Q>(info + 8) == 32 && get<Q>(info + 16) == 128 && !info[24] && info[25] == 2 &&
                info[26] == 2,
            "S16 stereo 48kHz");
    info = g.control(0x200);
    require(!info[4] && info[5] == 2 && info[6] == 3 && info[7] == 4, "FL FR");
    g.control(0x104, 0, Sound::bad);
    g.control(0x101, 11, Sound::bad);
    constexpr U frames = 480, bytes = frames * 4;
    g.control(0x101, bytes);
    g.control(0x102);
    std::vector<B> tone(48000 * 4), sink(tone.size());
    for (U i = 0; i < 48000; i++) {
        auto sample = int16_t(8000 * std::sin(i * 2 * 3.141592653589793 * 440 / 48000));
        put(tone.data() + 4 * i, sample);
        put(tone.data() + 4 * i + 2, int16_t(-sample));
    }
    B *first = g.queue(0, tone.data(), bytes);
    require(!g.tx.done && get<U>(first) == ~0u, "prestart completion");
    g.control(0x104);
    auto start = Sound::Clock::now();
    for (U i = 0; i < 100; i++) {
        B *reply = i ? g.queue(i % 4, tone.data() + bytes * i, bytes) : first;
        for (U half = 0; half < 2; half++) {
            const U at = i * bytes + half * bytes / 2;
            s.render(sink.data() + at, 240, 120,
                     start + std::chrono::milliseconds(i * 10 + 5 * half + 5));
            g.pump();
            require(g.tx.done == i + half, "completion rate");
        }
        require(get<U>(reply) == Sound::ok && get<U>(reply + 4) == (240 + 120) * 4, "latency bytes");
        B *used = g.bytes.data() + g.tx.used + 4 + (i % 16) * 8;
        require(get<U>(used) == 4 * (i % 4) && get<U>(used + 4) == 8, "used order");
    }
    require(sink == tone && s.frames == 48000 && !s.underruns, "memory sink signal");
    B silence[bytes];
    memset(silence, 0xff, bytes);
    BufferPolicy policy;
    require(policy.select(576, 1126) == 576, "initial buffer");
    policy.observe(s.render(silence, 480, 0));
    require(policy.select(576, 1126) == 1126, "first underrun fallback");
    policy.observe(false);
    require(policy.select(576, 960) == 960, "fallback survives endpoint change");
    s.render(silence, 480, 0);
    require(s.underruns == 1 && std::all_of(silence, silence + bytes, [](B b) { return b == 0; }),
            "silence on underrun");
    B *paused = g.queue(0, tone.data(), bytes);
    g.control(0x105);
    s.render(silence, 480, 0);
    g.pump();
    require(get<U>(paused) == ~0u && s.frames == 48000, "stop");
    g.control(0x103);
    require(get<U>(paused) == Sound::ok && g.tx.done == 101, "release drains TX");
    g.control(0x101, 4096);
    g.control(0x102);
    g.queue(0, tone.data(), 4096);
    g.queue(1, tone.data() + 4096, 4096);
    g.control(0x104);
    auto t = s.clockBase;
    s.tick(t + std::chrono::milliseconds(40));
    g.pump();
    require(g.tx.done == 102 && s.fallbackFrames == 1920, "fallback rate");
    s.tick(t + std::chrono::milliseconds(45));
    g.pump();
    require(g.tx.done == 103 && s.fallbackFrames == 2160, "fallback order");
    auto stale = g.queue(0, tone.data(), 4096);
    s.reset();
    g.device.reset();
    s.render(silence, 480, 0);
    require(!s.ready && !s.running() && s.packets.empty() && get<U>(stale) == ~0u, "reset");
    puts("PASS synthetic PCI guest: 48000 stereo frames, 100 ordered 10 ms periods, latency, underrun, "
         "stop, release, fallback, reset");
}

struct SilentSink {
    std::atomic<U> events{0}, frames{0};
    bool render(B *out, U count, U) {
        memset(out, 0, 4 * count);
        frames += count;
        ++events;
        return false;
    }
};
#include "latency_test.h"
int main(int argc, char **argv) {
    try {
        if (argc >= 2 && !strcmp(argv[1], "--latency")) {
            U goal = argc > 2 ? Machine::number(argv[2], 480, 48000) : ~0u;
            U period = argc > 3 ? Machine::number(argv[3], 320, 4096) : 1024;
            testLatency(goal, period);
            return 0;
        }
        if (argc == 2 && !strcmp(argv[1], "--wasapi")) {
            SilentSink sink;
            WasapiOutput out;
            out.start(sink);
            for (int i = 0; i < 150 && sink.events < 3; i++)
                Sleep(10);
            require(sink.events >= 3, "no WASAPI render events");
            auto start = Sound::Clock::now();
            U before = sink.frames;
            Sleep(500);
            U frames = sink.frames - before;
            double seconds = std::chrono::duration<double>(Sound::Clock::now() - start).count();
            out.stop();
            printf("WASAPI silence: %u events, %u frames in %.3f seconds\n", sink.events.load(), frames,
                   seconds);
            require(std::abs(double(frames) - seconds * 48000) < 1920, "WASAPI clock");
        } else
            fakeGuest();
        return 0;
    } catch (const std::exception &e) {
        fprintf(stderr, "FAIL %s\n", e.what());
        return 1;
    }
}
