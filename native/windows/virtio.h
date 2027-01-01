// Modern virtio-mmio v2. One serialized, bounded split-ring consumer.
#pragma once
#include "machine.h"
#include <shlobj.h>
#include <commdlg.h>
#include <commctrl.h>
#include <dwmapi.h>
#include <uxtheme.h>

#include <WinHvEmulation.h>
#include <libslirp.h>
#include <bcrypt.h>
#include <array>
#include <chrono>
#include <cmath>
#include <deque>
#include <atomic>
#include <map>
#include <thread>
#include <sstream>
#include <condition_variable>
#include "audio/wasapi.h"
#ifdef EMU_GFXSTREAM
#include <gfxstream/virtio-gpu-gfxstream-renderer-unstable.h>
#endif
namespace vio {
using H = uint16_t;
constexpr Q base = 0xd0000000;
constexpr U depth = 128;
struct Memory {
    B *ram;
    Q limit = sizeRam;
    B *at(Q offset, Q len) const {
        // Host backing is contiguous. Guest RAM skips PCI space from 3 to 4 GiB.
        const Q low = Machine::lowBytes(limit);
        if (offset < low) {
            require(offset >= 4096 && len <= low - offset, "low DMA range");
            return ram + offset;
        }
        require(offset >= Machine::highBase && limit <= Machine::maxRam, "DMA hole");
        const Q index = offset - Machine::highBase, high = limit - low;
        require(index < high && len <= high - index, "high DMA range");
        return ram + low + index;
    }
};
struct Descriptor {
    Q address;
    U size;
    H flags, next;
};
static_assert(sizeof(Descriptor) == 16);
struct Span {
    B *data;
    U len;
    bool write;
};
using Chain = std::vector<Span>;
constexpr U smallChain = 2 * MiB;
constexpr U blockChain = 8 * MiB + 16 + 1; // Payload plus request header and status.
struct Ring {
    U current = ~0u, remaining = 0, highWater = 0;
    Descriptor currentDesc{};
    Q firstHighDma = 0;
    U count = 0;
    Q desc = 0, avail = 0, used = 0;
    H last = 0, done = 0, currentHead = 0;
    bool enabled = false;
    void validate(Memory m) const {
        require(count && count <= depth && !(count & (count - 1)) && !(desc % 16) && !(avail % 2) &&
                    !(used % 4),
                "ring geometry");
        m.at(desc, 16 * count);
        m.at(avail, 6 + 2 * count);
        m.at(used, 6 + 8 * count);
    }
    Chain chain(Memory m, H head, U limit = smallChain) {
        Chain list;
        H pos = head;
        bool writing = false;
        U left = limit;
        for (U i = 0; i < count; i++) {
            current = pos;
            currentDesc = {};
            remaining = left;
            require(pos < count, "descriptor index");
            auto d = get<Descriptor>(m.at(desc + 16 * pos, 16));
            currentDesc = d;
            require(!(d.flags & ~3), "unsupported descriptor flags");
            require(d.size <= left, "descriptor chain too large");
            require(!writing || (d.flags & 2), "descriptor direction");
            left -= d.size;
            writing = (d.flags & 2) != 0;
            list.push_back({m.at(d.address, d.size), d.size, writing});
            if (!firstHighDma && d.size && d.address >= Machine::highBase)
                firstHighDma = d.address;
            if (!(d.flags & 1))
                return list;
            pos = d.next;
        }
        throw std::runtime_error("descriptor loop");
    }
    template <class Handler> bool consume(Memory m, Handler handle, U limit = smallChain) {
        current = ~0u;
        currentDesc = {};
        remaining = limit;
        validate(m);
        B *a = m.at(avail, 6 + 2 * count), *u = m.at(used, 6 + 8 * count);
        H pending = H(get<H>(a + 2) - last);
        H prior = done;
        require(pending <= count, "queue overflow");
        MemoryBarrier();
        for (U i = 0; i < pending; i++) {
            H head = get<H>(a + 4 + 2 * (last % count));
            currentHead = head;
            auto list = chain(m, head, limit);
            highWater = std::max(highWater, limit - remaining + currentDesc.size);
            U bytes = handle(list);
            if (bytes == ~1u) {
                ++last; // The renderer will publish this head after its fence signals.
                continue;
            }
            if (bytes == ~0u)
                return done != prior && !(get<H>(a) & 1);
            B *slot = u + 4 + 8 * (done % count);
            put(slot, U(head));
            put(slot + 4, bytes);
            ++last;
            ++done;
            MemoryBarrier();
            put(u + 2, done);
        }
        MemoryBarrier();
        return done != prior && !(get<H>(a) & 1);
    }
};
struct Disk {
    HANDLE file = INVALID_HANDLE_VALUE;
    bool ro = false;
    Q capacity = 0;
    U writes = 0, flushes = 0;
    Disk() = default;
    Disk(const Disk &) = delete;
    ~Disk() {
        if (file != INVALID_HANDLE_VALUE)
            CloseHandle(file);
    }
    void open(const std::filesystem::path &path, bool readonly, bool create, bool android = false,
              bool bundle = false) {
        ro = readonly;
        file =
            CreateFileW(path.c_str(), GENERIC_READ | (ro ? 0 : GENERIC_WRITE), ro ? FILE_SHARE_READ : 0,
                        nullptr, create ? CREATE_NEW : OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        require(file != INVALID_HANDLE_VALUE, "disk already exists, missing or locked");
        LARGE_INTEGER len{};
        if (create) {
            len.QuadPart = 32 * MiB;
            require(SetFilePointerEx(file, len, nullptr, FILE_BEGIN) && SetEndOfFile(file),
                    "allocate disk");
        }
        require(GetFileSizeEx(file, &len), "disk length");
        if (bundle)
            require(len.QuadPart > 0 && !(len.QuadPart % 512), "bundle disk geometry");
        else if (android)
            require(ro && len.QuadPart >= MiB && len.QuadPart <= 16LL * 1024 * MiB &&
                        len.QuadPart % 4096 == 0,
                    "Android system geometry");
        else
            require(len.QuadPart == (ro ? MiB : 32 * MiB), "disk geometry");
        capacity = len.QuadPart / 512;
    }
    U request(Chain &c) {
        require(!c.empty() && c.back().write && c.back().len == 1, "missing block status");
        if (c.size() < 2 || c.front().write || c.front().len != 16) {
            *c.back().data = 1;
            return 1;
        }
        U op = get<U>(c.front().data);
        Q sector = get<Q>(c.front().data + 8);
        B *status = c.back().data;
        *status = 1;
        if (op == 4) {
            if (!ro && c.size() == 2 && FlushFileBuffers(file)) {
                *status = 0;
                flushes++;
            }
            return 1;
        }
        if (op == 8 && c.size() == 3 && c[1].write && c[1].len >= 20) {
            memset(c[1].data, 0, 20);
            memcpy(c[1].data, ro ? "system" : "data", 4);
            *status = 0;
            return 21;
        }
        if (op > 1) {
            *status = 2;
            return 1;
        }
        if (op && ro)
            return 1;
        U total = 0;
        for (size_t j = 1; j + 1 < c.size(); j++) {
            if (c[j].write != (op == 0))
                return 1;
            total += c[j].len;
        }
        if (!total || total % 512 || sector >= capacity || total / 512 > capacity - sector)
            return 1;
        LARGE_INTEGER pos{};
        pos.QuadPart = sector * 512;
        if (!SetFilePointerEx(file, pos, nullptr, FILE_BEGIN))
            return 1;
        for (size_t j = 1; j + 1 < c.size(); j++) {
            auto s = c[j];
            DWORD n = 0;
            BOOL ok = op ? WriteFile(file, s.data, s.len, &n, nullptr)
                         : ReadFile(file, s.data, s.len, &n, nullptr);
            if (!ok || n != s.len)
                return 1;
        }
        if (op)
            writes++;
        *status = 0;
        return op ? 1 : total + 1;
    }
};
struct Device {
    U type = 0, irq = 0, status = 0, interrupt = 0, featureSel = 0, driverSel = 0, selected = 0;
    U features = 0, driver[2]{};
    U cid = 0;
    Ring rings[4]{};
    U queues = 1;
    Disk *disk = nullptr;
    void reset() {
        status = interrupt = featureSel = driverSel = selected = driver[0] = driver[1] = 0;
        for (auto &q : rings)
            q = {};
    }
    U read(U off) {
        switch (off) {
        case 0:
            return 0x74726976;
        case 4:
            return 2;
        case 8:
            return type;
        case 12:
            return 0x554d45;
        case 16:
            return featureSel == 0 ? features : featureSel == 1 ? 1 : 0;
        case 0x34:
            return selected < queues ? depth : 0;
        case 0x44:
            return selected < queues && rings[selected].enabled;
        case 0x60:
            return interrupt;
        case 0x70:
            return status;
        case 0xb0:
        case 0xb4:
            return ~0u;
        case 0x100:
            return disk ? U(disk->capacity) : 0;
        case 0x104:
            return disk ? U(disk->capacity >> 32) : 0;
        case 0x10c:
            return depth - 2;
        default:
            return 0;
        }
    }
    void write(U off, U v, Memory m) {
        switch (off) {
        case 0xac:
            return;
        case 0x14:
            featureSel = v;
            return;
        case 0x20:
            if (driverSel < 2)
                driver[driverSel] = v;
            return;
        case 0x24:
            driverSel = v;
            return;
        case 0x30:
            selected = v;
            return;
        case 0x64:
            interrupt &= ~v;
            return;
        case 0x70:
            if (!v) {
                reset();
                return;
            }
            v |= status & 0x40; // Only reset clears DEVICE_NEEDS_RESET.
            require((v & status) == status, "status regression");
            require(!(v & 4) || (status & 8), "driver before features");
            if ((v & 8) && ((driver[0] & ~features) || driver[1] != 1))
                v &= ~8u;
            status = v;
            return;
        }
        require(selected < queues, "queue selection");
        auto &q = rings[selected];
        if (off == 0x44) {
            if (v) {
                require(v == 1 && !q.enabled, "queue ready");
                q.validate(m);
                q.enabled = true;
            } else
                q = {};
            return;
        }
        require(!q.enabled, "live ring modification");
        switch (off) {
        case 0x38:
            q.count = v;
            break;
        case 0x80:
        case 0x84:
        case 0x90:
        case 0x94:
        case 0xa0:
        case 0xa4: {
            Q &address = off < 0x90 ? q.desc : off < 0xa0 ? q.avail : q.used;
            const U shift = (off & 4) ? 32 : 0;
            address = (address & ~(Q(~0u) << shift)) | (Q(v) << shift);
            break;
        }
        default:
            throw std::runtime_error("unknown MMIO write");
        }
    }
};

#include "net.h"
#include "vsock.h"
#include "pci.h"
#include "audio/sound.h"
#include "uart.h"
#include "sensors.h"
#include "events.h"
#include "keymap.h"
#include "adb.h"
#include "display.h"
#ifdef EMU_GFXSTREAM
#include "gfxstream/transport.h"
#endif
struct Bus {
#ifdef EMU_GFXSTREAM
    Gfx gfx;
#endif
    Input input;
    Console console;
    Uart uart;
    Sensors sensors;
    std::ofstream hvc[32];
    FocusWatch focus;
    U logSlot = 0;
    Q rxBytes[32]{};
    Q consoleBytes[32]{};
    void serialIrq() {
        uart.update([&] {
            if (routes[8] & 0x10000 || (routes[8] & 255) < 16)
                return false;
            Device serial;
            serial.irq = 4;
            deliver(serial);
            return true;
        });
    }
    Display display;
    WHV_PARTITION_HANDLE part{};
    Memory memory{};
    Disk data, system;
    Device dev[6]{}, functions[31]{};
    Disk drives[4];
    Pci pci[31];
    U netIndex = ~0u;
    U soundIndex = ~0u;
    Sound sound;
    UserNet net;
    static constexpr U vsockIndex = 28;
    Vsock vsock;
    bool modern = false;
    U address = 0;
    U port(U port, U width, bool write, U value) {
        std::lock_guard<std::mutex> guard(mutex);
        if (port == 0xcf8 && width == 4) {
            if (write)
                address = value;
            return address;
        }
        if (port < 0xcfc || port + width > 0xd00 || (address & 0x80ff0700) != 0x80000000)
            return ~0u;
        U slot = (address >> 11) & 31, off = (address & 252) + (port & 3);
        if (!slot) {
            B host[256]{};
            put(host, 0x12378086u);
            host[11] = 6;
            U result = 0;
            memcpy(&result, host + off, width);
            return result;
        }
        for (auto &f : pci)
            if (f.slot == slot)
                return f.config(part, off, width, write, value);
        return ~0u;
    }
    void configurePci(const Machine &cfg) {
        modern = true;
        memory.limit = cfg.bytes;
        for (U slot : cfg.adapters) {
            const U i = slot < 3 ? 28 + slot : slot - 3;
            auto &d = functions[i];
            d.type = 1;
            d.queues = 2;
            d.features = (1u << 5) | (1u << 16);
            pci[i].init(slot, d.type);
            if (slot == cfg.userNet) {
                netIndex = i;
                pci[i].linkUp = true;
                net.start();
                fprintf(stderr, "net: PCI %02x user NAT 52:54:00:12:34:56 DHCP 10.0.2.15 DNS 10.0.2.3\n",
                        slot);
            }
        }
        if (cfg.vsockSlot) {
            auto &d = functions[vsockIndex];
            d.type = 19;
            d.queues = 3;
            d.cid = cfg.guestCid;
            pci[vsockIndex].init(cfg.vsockSlot, d.type);
            vsock.start(cfg.guestCid, cfg.forwardPort);
        }
        for (auto &spec : cfg.disks) {
            U i = spec.slot - 3;
            drives[i].open(spec.path, spec.ro, false, false, true);
            auto &d = functions[i];
            d.type = 2;
            d.features = 4 | (spec.ro ? 32 : 512);
            d.disk = &drives[i];
            pci[i].init(spec.slot, d.type);
        }
        sensors.control.slot = cfg.sensorControl;
        sensors.data.slot = cfg.sensorData;
        input.live = true;
        input.width = cfg.width;
        input.height = cfg.height;
        display.width = cfg.width;
        display.rgba = cfg.rgba;
        display.refreshRate = cfg.refresh;
        display.height = cfg.height;
        std::filesystem::create_directories(cfg.logs);
        for (auto &[slot, path] : cfg.consoles) {
            if (!path.empty()) {
                std::filesystem::create_directories(path.parent_path());
                hvc[slot].open(path, std::ios::binary | std::ios::app);
                require(bool(hvc[slot]), "console log");
                if (path.filename() == "logcat.log")
                    logSlot = slot;
            }
            functions[slot - 4].type = 3;
            functions[slot - 4].queues = 2;
            pci[slot - 4].init(slot, 3);
        }
        const U types[] = {4, 0, 16, 18};
        for (U i = 4; i < 8; i++) {
            if (i == 5)
                continue;
            functions[i].type = types[i - 4];
            functions[i].queues = i == 4 ? 1 : 2;
            pci[i].init(i + 4, types[i - 4]);
        }
        if (cfg.audioSlot) {
            U i = 0;
            while (i < _countof(pci) && pci[i].slot) ++i;
            require(i < _countof(pci), "no free sound function");
            soundIndex = i;
            functions[i].type = 25;
            functions[i].queues = 4;
            pci[i].init(cfg.audioSlot, 25);
            sound.wake = &changed;
            sound.output.start(sound);
            fprintf(stderr, "virtio-snd PCI %02x playback only\n", cfg.audioSlot);
        }
#ifdef EMU_GFXSTREAM
        if (cfg.accelerated) {
            gfx.wake = &changed;
            gfx.start(part, cfg.width, cfg.height);
            pci[6].hostVisible();
            gfx.refreshRate = cfg.refresh;
            functions[6].features = 1 | 8 | 16; // VIRGL, RESOURCE_BLOB and CONTEXT_INIT
        }
#endif
        if (cfg.refresh) {
            makeEdid(cfg.width, cfg.height, cfg.refresh);
            functions[6].features |= 2; // EDID
        }
    }
    std::mutex mutex;
    std::condition_variable changed;
    std::thread worker;
    U pending = 0;
    bool quit = false;
    std::atomic<bool> broken{};
    U frames = 0;
    bool exchangeSeen = false, eventsSent = false;
    U requests = 0, reg = 0, id = 8;
    U routes[48]{};
    void ioapic(WHV_EMULATOR_MEMORY_ACCESS_INFO &m) {
        U off = U(m.GpaAddress & 4095), v = get<U>(m.Data);
        require(m.AccessSize == 4 && (off == 0 || off == 16), "IOAPIC");
        if (!off) {
            if (m.Direction)
                reg = v & 255;
            else
                put(m.Data, reg);
            return;
        }
        if (m.Direction) {
            if (reg == 0)
                id = (v >> 24) & 15;
            if (reg >= 16 && reg < 64) {
                const U index = reg - 16;
                const bool unmasked = (routes[index] & 0x10000) && !(v & 0x10000);
                routes[index] = v;
                if (modern && index == 8) {
                    if (v & 0x10000)
                        uart.asserted = false;
                    serialIrq();
                }
                if (unmasked && !(index & 1))
                    for (auto &device : dev)
                        if (device.irq == index / 2 && device.interrupt)
                            deliver(device);
            }
        } else {
            U value = reg == 0                ? id << 24
                      : reg == 1              ? 0x170011
                      : reg == 2              ? id << 24
                      : reg >= 16 && reg < 64 ? routes[reg - 16]
                                              : 0;
            put(m.Data, value);
        }
    }
    void configure() {
        for (U i = 0; i < _countof(dev); i++) {
            auto &d = dev[i];
            d.type = i == 2 ? 4 : 2;
            d.irq = 5 + i;
            if (i < 2) {
                d.disk = i ? &system : &data;
                d.features = 4 | (i ? 32 : 512);
            }
        }
        dev[3].type = 3;
        dev[3].irq = 10;
        dev[4].type = 18;
        dev[4].irq = 11;
        dev[5].type = 16;
        dev[5].irq = 12;
        for (U i = 3; i < 6; i++)
            dev[i].queues = 2;
    }
    void start(WHV_PARTITION_HANDLE p, B *ram, const std::filesystem::path &dir, U mode,
               const Machine *cfg = nullptr) {
        part = p;
        memory.ram = ram;
        for (int i = 0; i < 48; i += 2)
            routes[i] = 1 << 16;
        if (cfg)
            configurePci(*cfg);
        else {
            system.open(dir / "system.raw", true, false, mode == 7);
            data.open(dir / (mode > 2 ? "b.raw" : "a.raw"), false, mode % 2 == 1);
            configure();
            display.output = dir / (mode > 2 ? "b.ppm" : "a.ppm");
        }
        worker = std::thread([this] {
            try {
                std::unique_lock<std::mutex> guard(mutex);
                auto nextSocket = Sensors::Clock::now();
                auto nextNet = net.stack ? nextSocket : Sensors::Clock::time_point::max();
                for (;;) {
                    if (!quit && !pending) {
                        auto wake = std::min(nextNet, sensors.next);
                        if (soundIndex != ~0u && sound.running())
                            wake = std::min(wake, Sensors::Clock::now() + std::chrono::milliseconds(5));
#ifdef EMU_GFXSTREAM
                        // Callback cannot take the bus lock (it can run inline).
                        // Keep a bounded timeout for a signal racing wait_until.
                        if (!gfx.waiting.empty())
                            wake = std::min(wake, Sensors::Clock::now() +
                                std::chrono::milliseconds(gfx.ready ? 0 : 1));
#endif
                        if (vsock.listener != INVALID_SOCKET)
                            wake = std::min(wake, nextSocket);
                        if (wake == Sensors::Clock::time_point::max())
                            changed.wait(guard, [&] { return quit || pending; });
                        else
                            changed.wait_until(guard, wake);
                    }
                    if (vsock.listener != INVALID_SOCKET && Sensors::Clock::now() >= nextSocket) {
                        vsock.poll();
                        if (!vsock.clients.empty() || !vsock.resets.empty())
                            pending |= 1u << vsockIndex;
                        nextSocket = Sensors::Clock::now() +
                                     std::chrono::milliseconds(vsock.clients.empty() ? 20 : 2);
                    }
                    if (net.stack && Sensors::Clock::now() >= nextNet) {
                        net.poll();
                        if (!net.received.empty())
                            pending |= 1u << netIndex;
                        nextNet = Sensors::Clock::now() +
                                  std::chrono::milliseconds(net.sockets.empty() ? 10 : 2);
                    }
                    if (sensors.tick(Sensors::Clock::now()))
                        pending |= 1u << (sensors.data.slot - 4);
                    if (quit)
                        return;
                    if (soundIndex != ~0u) {
                        sound.tick(Sound::Clock::now());
                        if (sound.ready)
                            pending |= 1u << soundIndex;
                    }
#ifdef EMU_GFXSTREAM
                    if (!gfx.waiting.empty())
                        pending |= 1u << 6;
#endif
                    for (U i = 0; i < (modern ? _countof(pci) : _countof(dev)); i++)
                        if (pending & (1u << i)) {
                            pending &= ~(1u << i);
                            service(modern ? functions[i] : dev[i], modern ? &pci[i] : nullptr);
                        }
                }
            } catch (std::exception &ex) {
                fprintf(stderr, "device: %s\n", ex.what());
                broken = true;
            }
        });
    }
    void finish() {
        if (worker.joinable()) {
            {
                std::lock_guard<std::mutex> guard(mutex);
                quit = true;
            }
            changed.notify_all();
            worker.join();
            if (soundIndex != ~0u)
                sound.finish();
#ifdef EMU_GFXSTREAM
            gfx.stop();
#endif
            if (net.stack)
                fprintf(stderr, "net tx=%llu rx=%llu blocked=%llu dropped=%llu\n", net.tx, net.rx,
                        net.blocked, net.dropped);
            if (vsock.cid)
                fprintf(stderr, "vsock accepted=%llu connected=%llu guest_tx=%llu guest_rx=%llu\n",
                        vsock.accepted, vsock.connected, vsock.tx, vsock.rx);
            if (modern) {
                for (auto &fn : pci)
                    if (fn.slot >= 9 && functions[fn.slot - 4].type == 3)
                        fprintf(stderr, "hvc PCI %02x tx=%llu bytes rx=%llu bytes\n", fn.slot,
                                consoleBytes[fn.slot], rxBytes[fn.slot]);
                fprintf(stderr, "UART IRQ4=%u scanout=%ux%u generation=%llu\n", uart.interrupts,
                        display.screen.width, display.screen.height, display.screen.generation);
                Q irq = 0, writes = 0, flushes = 0;
                for (auto &fn : pci)
                    irq += fn.delivered;
                for (auto &disk : drives) {
                    writes += disk.writes;
                    flushes += disk.flushes;
                }
                fprintf(stderr, "PCI requests=%u writes=%llu flushes=%llu MSI-X=%llu\n", requests,
                        writes, flushes, irq);
            } else
                fprintf(stderr, "M3 requests=%u writes=%u flushes=%u\n", requests, data.writes,
                        data.flushes);
        }
    }
    ~Bus() { finish(); }
    void service(Device &d, Pci *fn = nullptr) {
        auto port = fn ? sensors.port(fn->slot) : nullptr;
        // TX is processed before RX. Drop any unconsumed replies after this service pass.
        struct DropPending {
            Sensors::Port *port;
            ~DropPending() {
                if (port)
                    port->output.clear();
            }
        } drop{port};
        if ((d.status & 0xcf) != 15 || (fn && !(fn->cfg[4] & 4)))
            return;
        bool signal = false;
        for (U k = d.queues; k > 0; k--) {
            U index = k - 1;
            auto &q = d.rings[index];
            if (!q.enabled)
                continue;
            auto handle = [&](Chain &c) -> U {
                if (d.type == 25) {
                    if (index == 2)
                        return sound.transmit(c, q.currentHead);
                    if (index == 0) {
                        U bytes = sound.control(c);
                        // RELEASE must return all pending periods before the control reply.
                        if (sound.publish(d.rings[2], memory) && fn)
                            fn->fire(part, fn->vector[2]);
                        return bytes;
                    }
                    // Event descriptors stay posted. No optional events or capture stream.
                    return index == 1 ? ~0u : Sound::status(c, Sound::bad);
                }
                if (d.type == 1 && fn && !fn->linkUp)
                    return index ? 0u : ~0u;
                if (d.type == 1)
                    return index ? net.transmit(c) : net.receive(c);
                if (d.type == 19) {
                    if (index == 0)
                        return vsock.receive(c);
                    if (index == 1)
                        return vsock.transmit(c);
                    return ~0u; // No live migration or transport reset events.
                }
                if (d.type == 16) {
                    if (index)
                        return 0;
#ifdef EMU_GFXSTREAM
                    if (gfx.part) {
                        U result =
                            gfx.command(memory, c, q.currentHead, get<Q>(pci[6].cfg + 0x18) & ~15ull);
                        display.screen.frames = gfx.frames;
                        return result;
                    }
#endif
                    bool before = display.captured;
                    U result = display.command(memory, c);
                    if (!before && display.captured)
                        frames++;
                    return result;
                }
                if (d.type == 18)
                    return index ? 0 : input.send(c);
                if (d.type == 3) {
                    if (fn) {
                        if (!index) {
                            if (!port)
                                return ~0u;
                            U n = port->receive(c);
                            if (n != ~0u)
                                rxBytes[fn->slot] += n;
                            return n;
                        }
                        auto &stream = hvc[fn->slot];
                        for (auto s : c) {
                            require(!s.write, "console output direction");
                            consoleBytes[fn->slot] += s.len;
                            if (port)
                                sensors.submit(*port, s.data, s.len);
                            if (logSlot && fn->slot == logSlot)
                                focus.feed(s.data, s.len);
                            if (stream.is_open())
                                stream.write(reinterpret_cast<const char *>(s.data), s.len);
                        }
                        if (!stream.is_open())
                            return 0;
                        stream.flush();
                        require(bool(stream), "console write");
                        return 0;
                    }
                    auto n = console.transfer(c, index, input);
                    if (index && console.complete)
                        pending |= 1u << 4;
                    return n;
                }
                requests++;
                if (d.disk)
                    return d.disk->request(c);
                U bytes = 0;
                for (auto s : c) {
                    require(s.write && BCryptGenRandom(nullptr, s.data, s.len,
                                                       BCRYPT_USE_SYSTEM_PREFERRED_RNG) == 0,
                            "random");
                    bytes += s.len;
                }
                return bytes;
            };
            bool completed = false;
            const auto highDma = q.firstHighDma;
            U previous = q.highWater;
            U slot = fn ? fn->slot : U(&d - dev);
            try {
                completed = q.consume(memory, handle, d.disk ? blockChain : smallChain);
                if (d.type == 25 && index == 2)
                    completed |= sound.publish(q, memory);
#ifdef EMU_GFXSTREAM
                if (gfx.part && d.type == 16 && !index && !gfx.waiting.empty())
                    completed |= gfx.poll(q, memory);
#endif
            } catch (const std::runtime_error &ex) {
                fprintf(stderr,
                        "virtio %s slot=%02x type=%u queue=%u index=%u flags=0x%x size=%u remaining=%u: "
                        "%s; DEVICE_NEEDS_RESET\n",
                        fn ? "PCI" : "MMIO", slot, d.type, index, q.current, U(q.currentDesc.flags),
                        q.currentDesc.size, q.remaining, ex.what());
                d.status |= 0x40;
                d.interrupt |= 2;
                if (fn)
                    fn->fire(part, fn->configVector);
                else
                    deliver(d);
                return;
            }
            if (!highDma && q.firstHighDma)
                fprintf(stderr, "virtio slot=%02x type=%u queue=%u high DMA GPA=0x%llx\n",
                        slot, d.type, index, q.firstHighDma);
            if (previous <= smallChain && q.highWater > smallChain)
                fprintf(stderr,
                        "virtio slot=%02x type=%u queue=%u chain=%u exceeds previous 2 MiB limit\n",
                        slot, d.type, index, q.highWater);
            if (completed && fn)
                fn->fire(part, fn->vector[index]);
            else
                signal |= completed;
        }

        exchangeSeen |= console.complete;
        eventsSent |= console.complete && input.events.empty();
        if (signal) {
            d.interrupt |= 1;
            deliver(d);
        }
    }
    void deliver(const Device &d) {
        // A guest can mask the line during teardown while work is still completing.
        // Leave the ISR bit pending until unmask, acknowledgement or device reset.
        U route = routes[2 * d.irq];
        if (!(route & 0x10000)) {
            WHV_INTERRUPT_CONTROL irq{};
            irq.Vector = route & 255;
            irq.Destination = routes[2 * d.irq + 1] >> 24;
            irq.DestinationMode = (route >> 11) & 1;
            irq.Type = (route >> 8) & 7;
            wh(WHvRequestInterrupt(part, &irq, sizeof irq), "device interrupt");
        }
    }
    void access(WHV_EMULATOR_MEMORY_ACCESS_INFO &m) {
        std::lock_guard<std::mutex> guard(mutex);
        if ((m.GpaAddress & ~4095ull) == 0xfec00000) {
            ioapic(m);
            return;
        }
        if (modern) {
            for (U i = 0; i < _countof(pci); i++) {
                auto &f = pci[i];
                Q off = m.GpaAddress - get<U>(f.cfg + 16);
                if (!f.slot || !(f.cfg[4] & 2) || off >= 0x4000)
                    continue;
                if (i == 7 && off >= 0x2100 && off < 0x2188) {
                    input.config(m, U(off - 0x2100));
                    return;
                }
                if (f.access(part, functions[i], memory, U(off), m)) {
#ifdef EMU_FRAME_TRACE
                    ++gfx.notices;
#endif
                    pending |= 1u << i;
                    changed.notify_one();
                }
                if (m.Direction && off == 20 && !functions[i].status) {
                    pending &= ~(1u << i);
                    if (i == netIndex)
                        net.reset();
                    if (i == vsockIndex)
                        vsock.reset();
                    if (i == soundIndex)
                        sound.reset();
                    if (sensors.port(f.slot))
                        sensors.reset();
                    if (i == 6)
                        display.reset();
#ifdef EMU_GFXSTREAM
                    if (i == 6 && gfx.part)
                        gfx.waiting.clear();
#endif
                    if (i == 7) {
                        input = {};
                        input.live = true;
                        input.width = display.width;
                        input.height = display.height;
                    }
                }
                return;
            }
            if (!m.Direction)
                memset(m.Data, 255, sizeof m.Data);
            return;
        }
        Q addr = m.GpaAddress - base;
        require(addr < _countof(dev) * 4096 && m.AccessSize && m.AccessSize <= 8, "MMIO address");
        U i = U(addr >> 12), off = U(addr & 4095);
        auto &d = dev[i];
        if (d.type == 18 && off >= 256) {
            input.config(m, off - 256);
            return;
        }
        require(m.AccessSize == 4 && addr % 4 == 0, "MMIO width");
        if (d.type == 16 && off >= 256) {
            if (!m.Direction)
                put(m.Data, off == 264 ? 1u : 0u);
            return;
        }
        if (!m.Direction) {
            put(m.Data, d.read(off));
            return;
        }
        U v = get<U>(m.Data);
        if (off == 0x50) {
            require(v < d.queues, "notify queue");
            pending |= 1u << i;
            changed.notify_one();
        } else {
            // The same mutex covers request completion. Reset drains the old generation first.
            if (off == 0x70 && !v) {
                pending &= ~(1u << i);
                if (i == 3)
                    console = {};
                if (i == 4)
                    input = {};
                if (i == 5) {
                    display.active = 0;
                    display.surfaces.clear();
                    display.captured = false;
                }
            }
            d.write(off, v, memory);
            if (off == 0x70 && (v & 4)) {
                pending |= 1u << i;
                changed.notify_one();
            }
        }
    }
};
struct Emulator {
    Bus &bus;
    U id;
    WHV_EMULATOR_HANDLE handle{};
    static HRESULT CALLBACK mem(void *ctx, WHV_EMULATOR_MEMORY_ACCESS_INFO *m) {
        try {
            static_cast<Emulator *>(ctx)->bus.access(*m);
            return S_OK;
        } catch (std::exception &e) {
            fprintf(stderr, "MMIO %llx %u: %s\n", m->GpaAddress, m->AccessSize, e.what());
            return E_FAIL;
        }
    }
    static HRESULT CALLBACK io(void *, WHV_EMULATOR_IO_ACCESS_INFO *) { return E_NOTIMPL; }
    static HRESULT CALLBACK read(void *ctx, const WHV_REGISTER_NAME *names, U n,
                                 WHV_REGISTER_VALUE *values) {
        auto &e = *static_cast<Emulator *>(ctx);
        return WHvGetVirtualProcessorRegisters(e.bus.part, e.id, names, n, values);
    }
    static HRESULT CALLBACK write(void *ctx, const WHV_REGISTER_NAME *names, U n,
                                  const WHV_REGISTER_VALUE *values) {
        auto &e = *static_cast<Emulator *>(ctx);
        return WHvSetVirtualProcessorRegisters(e.bus.part, e.id, names, n, values);
    }
    static HRESULT CALLBACK translate(void *ctx, Q va, WHV_TRANSLATE_GVA_FLAGS flags,
                                      WHV_TRANSLATE_GVA_RESULT_CODE *code, Q *pa) {
        auto &e = *static_cast<Emulator *>(ctx);
        WHV_TRANSLATE_GVA_RESULT result{};
        auto hr = WHvTranslateGva(e.bus.part, e.id, va, flags, &result, pa);
        *code = result.ResultCode;
        return hr;
    }
    void emulate(WHV_RUN_VP_EXIT_CONTEXT &exit) {
        if (!handle) {
            WHV_EMULATOR_CALLBACKS cb{sizeof(cb), 0, io, mem, read, write, translate};
            wh(WHvEmulatorCreateEmulator(&cb, &handle), "MMIO emulator");
        }
        WHV_EMULATOR_STATUS result{};
        wh(WHvEmulatorTryMmioEmulation(handle, this, &exit.VpContext, &exit.MemoryAccess, &result),
           "MMIO access");
        require(result.EmulationSuccessful, "MMIO decode");
    }
    ~Emulator() {
        if (handle)
            WHvEmulatorDestroyEmulator(handle);
    }
};
} // namespace vio
