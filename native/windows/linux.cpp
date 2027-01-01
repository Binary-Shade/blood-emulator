#include "machine.h"
#include <chrono>
#include <conio.h>
static std::vector<B> readFile(std::filesystem::path name, U limit = 64 * MiB) {
    wchar_t exe[MAX_PATH];
    auto n = GetModuleFileNameW(nullptr, exe, MAX_PATH);
    require(n && n < MAX_PATH, "path");
    std::ifstream f(name.is_absolute() ? name : std::filesystem::path(exe).parent_path() / name,
                    std::ios::binary | std::ios::ate);
    auto len = f.tellg();
    require(len > 0 && len < limit, "missing or invalid image");
    std::vector<B> data(static_cast<size_t>(len));
    f.seekg(0);
    require(bool(f.read((char *)data.data(), len)), "short read");
    return data;
}
static void checksum(B *p, int len, int offset = 9) {
    B sum = 0;
    for (int i = 0; i < len; i++)
        sum += p[i];
    p[offset] -= sum;
    sum = 0;
    for (int i = 0; i < len; i++)
        sum += p[i];
    require(sum == 0, "ACPI checksum");
}
static void table(B *p, const char *sig, U len, B revision = 1) {
    memcpy(p, sig, 4);
    put(p + 4, len);
    p[8] = revision;
    memcpy(p + 10, "BLOOD M2BOARD ", 14);
    checksum(p, len);
}
static void acpi(B *m, U cpus, U mode, bool accelerated = false) {
    auto r = m + 0xe0000, x = m + 0xe0100, f = m + 0xe0200, d = m + 0xe0400, a = m + 0xe0500;
    memcpy(r, "RSD PTR ", 8);
    memcpy(r + 9, "BLOOD ", 6);
    r[15] = 2;
    put(r + 20, 36u);
    put(r + 24, Q(0xe0100));
    checksum(r, 20, 8);
    checksum(r, 36, 32);
    put(x + 36, Q(0xe0200));
    put(x + 44, Q(0xe0500));
    table(x, "XSDT", 52);
    // DSDT Name(_S5_, Package(2){5,5})
    B aml[] = {8, '_', 'S', '5', '_', 0x12, 6, 2, 10, 5, 10, 5};
    memcpy(d + 36, aml, sizeof aml);
    U dsdt = 36 + sizeof aml;
    if (mode == 7) {
        // Device(VBLn) with _HID LNRO0005 and _CRS Memory32Fixed + IRQNoFlags.
        for (U i = 0; i < 2; i++) {
            B device[] = {0x5b, 0x82, 0,          'V',
                          'B',  'L',  B('0' + i), 8,
                          '_',  'H',  'I',        'D',
                          13,   'L',  'N',        'R',
                          'O',  '0',  '0',        '0',
                          '5',  0,    8,          '_',
                          'U',  'I',  'D',        10,
                          B(i), 8,    '_',        'C',
                          'R',  'S',  0x11,       20,
                          10,   17,   0x86,       9,
                          0,    1,    0,          B(16 * i),
                          0,    0xd0, 0,          16,
                          0,    0,    0x22,       B(1u << (5 + i)),
                          0,    0x79, 0};
            device[2] = sizeof device - 2;
            memcpy(d + dsdt, device, sizeof device);
            dsdt += sizeof device;
        }
    }
    if (mode == 8) {
        // PCI0 root bridge, PNP0A03, bus 0, 256 MiB non-prefetchable memory.
        B root[] = {0x5b, 0x82, 0,   'P', 'C',  'I', '0',  8,  '_',  'H',  'I',  'D', 13,
                    'P',  'N',  'P', '0', 'A',  '0', '3',  0,  8,    '_',  'B',  'B', 'N',
                    0,    8,    '_', 'C', 'R',  'S', 0x11, 17, 10,   14,   0x86, 9,   0,
                    1,    0,    0,   0,   0xd0, 0,   0,    0,  0x10, 0x79, 0};
        root[2] = sizeof root - 2;
        memcpy(d + dsdt, root, sizeof root);
        if (accelerated) {
            // Extend PCI0._CRS with a fixed, prefetchable QWordMemory range.
            B *p = d + dsdt;
            memmove(p + 4, p + 3, sizeof root - 3);
            U len = sizeof root - 2 + 1 + 46;
            p[2] = B(0x40 | (len & 15));
            p[3] = B(len >> 4);
            auto end = p + sizeof root - 1;
            end[-15] = 63; // Buffer package with 60 resource bytes
            end[-13] = 60;
            B range[46] = {0x8a, 43, 0, 0, 12, 7};
            put(range + 14, Machine::gpuBase);
            put(range + 22, Machine::gpuBase + Machine::gpuSize - 1);
            put(range + 38, Machine::gpuSize);
            memcpy(end, range, sizeof range);
            end[46] = 0x79;
            end[47] = 0;
            dsdt += 47;
        }
        dsdt += sizeof root;
    }
    table(d, "DSDT", dsdt, 2);
    put(f + 36, 0xe0600u);
    put(f + 40, 0xe0400u);
    put(f + 46, uint16_t(9));
    put(f + 56, 0x600u);
    put(f + 64, 0x604u);
    put(f + 76, 0x608u);
    f[88] = 4;
    f[89] = 2;
    f[91] = 4;
    put(f + 96, uint16_t(0xffff));
    put(f + 98, uint16_t(0xffff));
    table(f, "FACP", 116);
    memcpy(m + 0xe0600, "FACS", 4);
    put(m + 0xe0604, 64u);
    put(a + 36, 0xfee00000u);
    put(a + 40, 1u);
    for (U i = 0; i < cpus; i++) {
        auto t = a + 44 + 8 * i;
        t[1] = 8;
        t[2] = t[3] = B(i);
        t[4] = 1;
    }
    U len = 44 + 8 * cpus;
    if (mode) {
        auto t = a + len;
        t[0] = 1;
        t[1] = 12;
        t[2] = 8;
        put(t + 4, 0xfec00000u);
        len += 12;
        if (mode == 8) {
            B iso[] = {2, 10, 0, 0, 2, 0, 0, 0, 0, 0};
            memcpy(a + len, iso, sizeof iso);
            len += sizeof iso;
        }
    }
    table(a, "APIC", len);
}
static void load(B *ram, U cpus, U mode, const Machine *cfg, Q total) {
    const U ramBytes = Machine::lowBytes(total); // Boot payloads stay below PCI.
    auto k = cfg ? readFile(cfg->kernel, ramBytes)
                 : readFile(mode == 7 ? L"m4.kernel"
                            : mode    ? L"m3.kernel"
                                      : L"bzImage"),
         init = cfg ? readFile(cfg->initrd, ramBytes)
                    : readFile(mode == 7 ? L"m4.initrd"
                               : mode    ? L"m3.initrd"
                                         : L"initrd");
    auto h = k.data(), p = ram + params;
    require(k.size() > 0x270 && get<uint16_t>(h + 510) == 0xaa55 && !memcmp(h + 514, "HdrS", 4) &&
                get<uint16_t>(h + 518) >= 0x20c && (h[0x211] & 1) && h[0x234] && (h[0x236] & 1),
            "bzImage format");
    U setup = ((h[497] ? h[497] : 4) + 1) * 512;
    U align = get<U>(h + 0x230), need = get<U>(h + 0x260);
    Q len = Q(get<U>(h + 500)) * 16;
    require(len && setup + len <= k.size() && len <= need && align && !(align & (align - 1)) &&
                entry % align == 0 && need < ramBytes - entry &&
                Q(get<U>(h + 0x248)) + get<U>(h + 0x24c) <= len,
            "kernel bounds");
    U end = U(std::min<Q>(ramBytes, Q(get<U>(h + 0x22c)) + 1));
    require(init.size() < end, "initrd bounds");
    U rd = (end - U(init.size())) & ~4095u;
    require(rd >= entry + need, "initrd overlap");
    memcpy(ram + rd, init.data(), init.size());
    memcpy(ram + entry, h + setup, size_t(len));
    U headerEnd = 0x202 + h[0x201];
    require(headerEnd >= 0x264 && headerEnd <= setup, "setup header");
    memcpy(p + 497, h + 497, headerEnd - 497);
    p[0x210] = 0xff;
    put(p + 0x214, entry);
    put(p + 0x218, rd);
    put(p + 0x21c, U(init.size()));
    put(p + 0x228, cmd);
    std::string args = "console=ttyS0,115200 earlyprintk=serial,ttyS0,115200 nokaslr noapic pci=off "
                       "i8042.noaux i8042.nokbd loglevel=7 panic=0";
    if (cfg) {
        args = cfg->cmdline;
        auto pos = args.find("{tsc_khz}");
        if (pos != args.npos) {
            Q hz = 0;
            wh(WHvGetCapability(WHvCapabilityCodeProcessorClockFrequency, &hz, sizeof hz, nullptr),
               "TSC frequency");
            require(hz >= 1000000, "invalid TSC frequency");
            args.replace(pos, 9, std::to_string(hz / 1000));
        }
    } else if (mode) {
        args.replace(args.find("noapic"), 6, "no_timer_check");
        if (mode != 7)
            args += " virtio_mmio.device=4K@0xd0000000:5 virtio_mmio.device=4K@0xd0001000:6 "
                    "virtio_mmio.device=4K@0xd0002000:7 "
                    "virtio_mmio.device=4K@0xd0003000:10 virtio_mmio.device=4K@0xd0004000:11 "
                    "virtio_mmio.device=4K@0xd0005000:12";
        args += mode == 7   ? " hostname=android"
                : mode == 6 ? " hostname=xcut"
                : mode % 2  ? " hostname=create"
                            : " hostname=verify";
    }
    require(args.size() + 1 <= get<U>(h + 0x238), "cmdline");
    memcpy(ram + cmd, args.c_str(), args.size() + 1);
    auto region = [&](Q addr, Q size, U type) {
        B *t = p + 0x2d0 + 20 * p[0x1e8]++;
        put(t, addr);
        put(t + 8, size);
        put(t + 16, type);
    };
    region(0, 0x9f000, 1);
    region(0x9f000, MiB - 0x9f000, 2);
    region(MiB, ramBytes - MiB, 1);
    if (const Q high = Machine::highBytes(total))
        region(Machine::highBase, high, 1); // PCI0._CRS already starts high MMIO at gpuBase.
    acpi(ram, cpus, mode, cfg && cfg->accelerated);
    put(p + 0x70, Q(0xe0000));
    put(ram + 0x510, Q(0xcf9b000000ffff));
    put(ram + 0x518, Q(0xcf93000000ffff));
}
static void initial(WHV_PARTITION_HANDLE part) {
    WHV_REGISTER_NAME names[] = {
        WHvX64RegisterCs,     WHvX64RegisterDs,   WHvX64RegisterEs,   WHvX64RegisterSs,
        WHvX64RegisterFs,     WHvX64RegisterGs,   WHvX64RegisterGdtr, WHvX64RegisterCr0,
        WHvX64RegisterCr4,    WHvX64RegisterEfer, WHvX64RegisterRip,  WHvX64RegisterRsi,
        WHvX64RegisterRflags, WHvX64RegisterRbx,  WHvX64RegisterRbp,  WHvX64RegisterRdi};
    constexpr U n = _countof(names);
    WHV_REGISTER_VALUE reg[n]{}, back[n]{};
    for (int i = 0; i < 6; i++) {
        auto &s = reg[i].Segment;
        s.Limit = 0xffffffff;
        s.Selector = i ? 24 : 16;
        s.Attributes = i ? 0xc093 : 0xc09b;
    }
    reg[6].Table.Base = 0x500;
    reg[6].Table.Limit = 31;
    reg[7].Reg64 = 0x11;
    reg[10].Reg64 = entry;
    reg[11].Reg64 = params;
    reg[12].Reg64 = 2;
    wh(WHvSetVirtualProcessorRegisters(part, 0, names, n, reg), "set");
    wh(WHvGetVirtualProcessorRegisters(part, 0, names, n, back), "read");
    for (U i = 0; i < n; i++)
        require(!memcmp(reg + i, back + i, i < 7 ? 16 : 8), "register check");
    fprintf(stderr, "CS:RIP 10:%x ESI %x CR0 11\n", entry, params);
}

#include "virtio.h"
struct Board {
    vio::Bus bus;
    U mode = 0;
    Q ramBytes = sizeRam;
    const Machine *cfg = nullptr;
    WHV_PARTITION_HANDLE part{};
    B *ram{};
    bool mapped = false, highMapped = false;
    U created = 0;
    std::atomic<bool> stop{}, failed{};
    std::mutex lock;
    std::string line;
    bool ready = false, power = false;
    Q idleBegin[8]{};
    ULONGLONG idleStart{};
    unsigned idleMs = 0, peakBusy = 0;
    Q runtime(U id) {
        WHV_PROCESSOR_RUNTIME_COUNTERS c{};
        wh(WHvGetVirtualProcessorCounters(part, id, WHvProcessorCounterSetRuntime, &c, sizeof c,
                                          nullptr),
           "runtime");
        return c.TotalRuntime100ns;
    }
    void marker() {
        if (mode) {
            ready |= line.find(mode == 7 ? "M4_PROBE_READY" : "M3_READY") != std::string::npos;
            return;
        }
        if (line == "M2_IDLE") {
            for (U i = 0; i < created; i++)
                idleBegin[i] = runtime(i);
            idleStart = GetTickCount64();
        }
        if (idleStart && line == "M2_READY cpus=" + std::to_string(created)) {
            idleMs = U(GetTickCount64() - idleStart);
            require(idleMs >= 150 && idleMs < 2000, "idle timer");
            for (U i = 0; i < created; i++) {
                Q busy = runtime(i) - idleBegin[i];
                fprintf(stderr, "vp%u idle runtime %llu us / %u ms\n", i, busy / 10, idleMs);
                peakBusy = std::max(peakBusy, U(busy / (100 * idleMs)));
            }
            require(peakBusy < 50, "idle spin");
            ready = true;
        }
    }
    B pic[2]{255, 255};
    B pitMode = 0, pitLow = 0;
    bool pitHigh = false;
    std::atomic<U> pitPeriod{};
    U pmEnable = 0;
    // Keep individual port exits off the host's stderr pipe. Board::lock protects the partial line.
    std::array<B, 4096> serialLine{};
    size_t serialUsed = 0;
    void flushSerial() {
        if (!serialUsed)
            return;
        fwrite(serialLine.data(), 1, serialUsed, stderr);
        fflush(stderr);
        serialUsed = 0;
    }
    void flushIfIdle() {
        std::unique_lock<std::mutex> guard(lock, std::try_to_lock);
        if (guard)
            flushSerial();
    }
    B lcr = 3, ier = 0, scratch = 0, rtc = 0;
    std::set<unsigned> unknown;
    bool cleanup() {
        flushSerial();
        bus.finish();
        bool ok = true;
        while (created)
            ok &= SUCCEEDED(WHvDeleteVirtualProcessor(part, --created));
        if (highMapped)
            ok &= SUCCEEDED(WHvUnmapGpaRange(part, Machine::highBase, Machine::highBytes(ramBytes)));
        if (mapped)
            ok &= SUCCEEDED(WHvUnmapGpaRange(part, 0, Machine::lowBytes(ramBytes)));
        if (part)
            ok &= SUCCEEDED(WHvDeletePartition(part));
        if (ram)
            ok &= VirtualFree(ram, 0, MEM_RELEASE) != 0;
        part = nullptr;
        ram = nullptr;
        highMapped = mapped = false;
        return ok;
    }
    ~Board() { cleanup(); }
    void serialInput() {
        HANDLE in = GetStdHandle(STD_INPUT_HANDLE);
        std::unique_lock<std::mutex> guard(bus.mutex, std::try_to_lock);
        if (!guard || !(bus.uart.ier & 1) || bus.uart.rx.size() >= 256)
            return;
        DWORD kind = GetFileType(in);
        if (kind == FILE_TYPE_PIPE) {
            DWORD available = 0, got = 0;
            B buf[256];
            if (PeekNamedPipe(in, nullptr, 0, nullptr, &available, nullptr) && available &&
                ReadFile(in, buf, std::min<DWORD>(available, 256 - DWORD(bus.uart.rx.size())), &got,
                         nullptr))
                bus.uart.rx.insert(bus.uart.rx.end(), buf, buf + got);
        } else if (kind == FILE_TYPE_CHAR && _kbhit()) {
            int ch = _getch();
            if (ch == 0 || ch == 224)
                (void)_getch();
            else
                bus.uart.rx.push_back(B(ch));
        }
        bus.serialIrq();
    }
    U io(unsigned port, bool write, U v, U width) {
        std::lock_guard<std::mutex> guard(lock);
        if (cfg && port >= 0xcf8 && port < 0xd00)
            return bus.port(port, width, write, v);
        if (cfg && port >= 0x3f8 && port <= 0x3ff) {
            std::lock_guard<std::mutex> serial(bus.mutex);
            auto value = bus.uart.access(port - 0x3f8, write, B(v), [&](B b) {
                serialLine[serialUsed++] = b;
                if (b == '\n' || serialUsed == serialLine.size())
                    flushSerial();
                if (!cfg->ready.empty()) {
                    line += char(b);
                    if (line.size() > cfg->ready.size())
                        line.erase(0, 1);
                    if (line == cfg->ready) {
                        ready = true;
                        stop = true;
                    }
                }
            });
            bus.serialIrq();
            return value;
        }
        switch (port) {
        case 0x21:
        case 0xa1: {
            auto &mask = pic[port >> 7];
            if (write && cfg)
                mask = B(v);
            return mask;
        }
        case 0x43:
            if (cfg && write && v < 64) {
                pitMode = B(v);
                pitHigh = false;
                pitPeriod = 0;
            }
            return 0;
        case 0x40:
            if (cfg && write && (pitMode & 0x30) == 0x30) {
                if (pitHigh) {
                    U count = (v << 8) | pitLow;
                    if ((pitMode & 14) == 4 || (pitMode & 14) == 6)
                        pitPeriod = U(Q(count ? count : 65536) * 1000000 / 1193182);
                } else
                    pitLow = B(v);
                pitHigh = !pitHigh;
            }
            return 0;
        case 0x3f8:
            if (lcr & 128)
                return 1;
            if (write) {
                if (v == 10) {
                    fprintf(stderr, "%s\n", line.c_str());
                    marker();
                    line.clear();
                } else if (v != 13 && line.size() < 512)
                    line += char(v);
            }
            return 0;
        case 0x3f9:
            if (lcr & 128)
                return 0;
            if (write)
                ier = B(v);
            return ier;
        case 0x3fa:
            return 0xc1;
        case 0x3fb:
            if (write)
                lcr = B(v);
            return lcr;
        case 0x3fc:
            return 0;
        case 0x3fd:
            return 0x60;
        case 0x3fe:
            return 0xb0;
        case 0x3ff:
            if (write)
                scratch = B(v);
            return scratch;
        case 0x600:
            return 0;
        case 0x602:
            if (write)
                pmEnable = v;
            return pmEnable;
        case 0x604:
            if (write && (v & 0x3c00) == 0x3400) {
                power = true;
                stop = true;
            }
            return 1;
        case 0x608: {
            LARGE_INTEGER t, hz;
            QueryPerformanceCounter(&t);
            QueryPerformanceFrequency(&hz);
            return U(Q(double(t.QuadPart) * 3579545 / hz.QuadPart)) & 0xffffff;
        }
        case 0x61:
            return 0x20;
        case 0x70:
            if (write)
                rtc = v & 127;
            return rtc;
        case 0x71:
            return rtc == 11 ? 2 : rtc == 9 ? 0x26 : rtc == 7 || rtc == 8 ? 1 : 0;
        case 0x80:
        case 0x20:
        case 0xa0:
            return 0;
        default:
            unknown.insert(port);
            return ~0u;
        }
    }
    void run(U id) {
        WHV_RUN_VP_EXIT_CONTEXT e{};

        try {
            vio::Emulator mmio{bus, id};
            while (!stop) {
                wh(WHvRunVirtualProcessor(part, id, &e, sizeof e), "run");
                if (e.ExitReason == WHvRunVpExitReasonCanceled)
                    continue;
                if (e.ExitReason == WHvRunVpExitReasonX64Halt) {
                    Sleep(1);
                    continue;
                }
                if (mode && e.ExitReason == WHvRunVpExitReasonMemoryAccess) {
#ifdef EMU_FRAME_TRACE
                    Q begin = vio::Gfx::ns();
#endif
                    mmio.emulate(e);
#ifdef EMU_FRAME_TRACE
                    bus.gfx.exitTime += vio::Gfx::ns() - begin;
                    ++bus.gfx.exits;
#endif
                    continue;
                }
                require(e.ExitReason == WHvRunVpExitReasonX64IoPortAccess, "unexpected exit");
                auto &i = e.IoPortAccess;
                auto info = i.AccessInfo;
                require(!info.StringOp && !info.RepPrefix && e.VpContext.InstructionLength,
                        "unsupported I/O");
                U mask = info.AccessSize == 1 ? 255 : info.AccessSize == 2 ? 65535 : ~0u;
                U value = io(i.PortNumber, info.IsWrite, U(i.Rax) & mask, info.AccessSize);
                WHV_REGISTER_NAME names[] = {WHvX64RegisterRip, WHvX64RegisterRax};
                WHV_REGISTER_VALUE regs[2]{};
                regs[0].Reg64 = e.VpContext.Rip + e.VpContext.InstructionLength;
                regs[1].Reg64 = (mask == ~0u ? 0 : i.Rax & ~Q(mask)) | (value & mask);
                wh(WHvSetVirtualProcessorRegisters(part, id, names, info.IsWrite ? 1 : 2, regs),
                   "advance");
            }
        } catch (std::exception &ex) {
            flushIfIdle();
            fprintf(stderr, "vp %u %s exit %x RIP %llx GPA %llx\n", id, ex.what(), e.ExitReason,
                    e.VpContext.Rip, e.MemoryAccess.Gpa);
            failed = true;
            stop = true;
        }
    }
    void boot(U n) {
        if (cfg)
            ramBytes = cfg->bytes;
        ram = (B *)VirtualAlloc(nullptr, ramBytes, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        require(ram, "Windows failed to allocate guest RAM");
        load(ram, n, mode, cfg, ramBytes);
        wh(WHvCreatePartition(&part), "create");
        auto apic = WHvX64LocalApicEmulationModeXApic;
        wh(WHvSetPartitionProperty(part, WHvPartitionPropertyCodeProcessorCount, &n, 4), "processors");
        wh(WHvSetPartitionProperty(part, WHvPartitionPropertyCodeLocalApicEmulationMode, &apic, 4),
           "lapic");
        // Advertise a VM while preserving WHP's per-CPU APIC IDs and feature set.
        WHV_X64_CPUID_RESULT2 leaf{};
        leaf.Function = 1;
        leaf.Mask.Ecx = leaf.Output.Ecx = 1u << 31;
        wh(WHvSetPartitionProperty(part, WHvPartitionPropertyCodeCpuidResultList2, &leaf, sizeof leaf),
           "cpuid");
        // WHP handles MSRs with its architectural defaults.
        wh(WHvSetupPartition(part), "setup");
        const auto flags = WHvMapGpaRangeFlagRead | WHvMapGpaRangeFlagWrite | WHvMapGpaRangeFlagExecute;
        const U low = Machine::lowBytes(ramBytes);
        wh(WHvMapGpaRange(part, ram, 0, low, flags), "map low RAM");
        mapped = true;
        if (const Q high = Machine::highBytes(ramBytes)) {
            wh(WHvMapGpaRange(part, ram + low, Machine::highBase, high, flags), "map high RAM");
            highMapped = true;
        }
        for (; created < n; created++)
            wh(WHvCreateVirtualProcessor(part, created, 0), "vp");
        initial(part);
        if (mode) {
            wchar_t exe[MAX_PATH]{};
            require(GetModuleFileNameW(nullptr, exe, MAX_PATH) < MAX_PATH, "path");
            bus.start(part, ram, std::filesystem::path(exe).parent_path() / "instances", mode, cfg);
        }
        WHV_REGISTER_NAME activity = WHvRegisterInternalActivityState;
        WHV_REGISTER_VALUE suspended{};
        suspended.InternalActivity.StartupSuspend = 1;
        for (U i = 1; i < n; i++)
            wh(WHvSetVirtualProcessorRegisters(part, i, &activity, 1, &suspended), "wait SIPI");
        vio::Viewer viewer;
        viewer.toolbar.enabled = cfg && cfg->forwardPort && !cfg->adb.empty();
        viewer.showFps = cfg && cfg->fps;
        viewer.starting = cfg && cfg->window;
        if (cfg)
            viewer.keys.folder = cfg->keymaps;
        if (cfg && cfg->window)
#ifdef EMU_FRAME_TRACE
            viewer.open(cfg->width, cfg->height, false);
#else
            viewer.open(cfg->width, cfg->height);
#endif
#ifdef EMU_GFXSTREAM
        if (cfg && cfg->accelerated && viewer.hwnd) {
            viewer.nativeGpu = true;
            viewer.setupWindow = gfxstream_backend_setup_window;
            viewer.syncNativeWindow();

        }
#endif
        vio::Adb adb;
        vio::ToolbarCommands tools;
        if (cfg) tools.settings.dir = cfg->logs.parent_path();
        vio::Adb density;
        ULONGLONG retryDensity = GetTickCount64() + 8000;
        bool applying = false;
        vio::Shutdown shutdown;
        vio::Installer installer;
        if (cfg && cfg->forwardPort) {
            adb.program = cfg->adb;
            adb.serial = "127.0.0.1:" + std::to_string(cfg->forwardPort);
        }
        if (viewer.hwnd && adb.available())
            DragAcceptFiles(viewer.hwnd, TRUE);
        ULONGLONG nextPump = 0, nextSnapshot = 0;
        Q saved = 0;
        auto snapshot = [&] {
            vio::Scanout image;
            {
                std::lock_guard<std::mutex> guard(bus.mutex);
                auto &screen = bus.display.screen;
                if (screen.pixels.empty() || saved == screen.generation)
                    return;
                image = screen;
            }
            image.save(cfg->logs / "scanout.ppm");
            saved = image.generation;
        };
        std::vector<std::thread> workers;
        workers.reserve(n);
        try {
            for (U i = 0; i < n; i++)
                workers.emplace_back([&, i] { run(i); });
        } catch (...) {
            failed = true;
            stop = true;
        }
        auto start = GetTickCount64();
        auto flushAt = start + 250;
        HANDLE tick =
            cfg ? CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,
                                         TIMER_ALL_ACCESS)
                : nullptr;
        auto next = std::chrono::steady_clock::now();
        while (!stop && !bus.broken &&
               GetTickCount64() - start < (cfg    ? cfg->timeout + (shutdown.asked ? 30000ull : 0)
                                           : mode ? 15000
                                                  : 10000)) {
            U period = pitPeriod;
            if (!cfg) {
                Sleep(5);
                continue;
            }
            if (GetTickCount64() >= flushAt) {
                flushIfIdle();
                flushAt = GetTickCount64() + 250;
            }
            if (GetTickCount64() >= nextPump) {
                nextPump = GetTickCount64() + 8;
                try {
                    if (viewer.hwnd)
                        viewer.pump(bus.display.screen, bus.mutex, &bus.focus.app);
                    if (!viewer.controls.events.empty()) {
                        std::lock_guard<std::mutex> guard(bus.mutex);
                        auto &queue = bus.input.events;
                        if (queue.size() + viewer.controls.events.size() <= 4096) {
                            queue.insert(queue.end(), viewer.controls.events.begin(),
                                         viewer.controls.events.end());
                            viewer.controls.events.clear();
                            bus.pending |= 1u << 7;
                            bus.changed.notify_one();
                        }
                    }
                    if (!shutdown.asked && cfg->density && adb.available() && !density.busy &&
                        retryDensity && GetTickCount64() >= retryDensity) {
                        if (applying && !density.failed) {
                            fprintf(stderr, "Android density applied %u\n", cfg->density);
                            retryDensity = 0;
                        } else if (GetTickCount64() - start > 90000) {
                            fprintf(stderr, "Android density update timed out\n");
                            retryDensity = 0;
                        } else {
                            density.program = adb.program;
                            density.serial = adb.serial;
                            applying = density.run({{L"shell", L"test $(getprop sys.boot_completed) = 1 && wm density " +
                                                   std::to_wstring(cfg->density)}}, 5000);
                            retryDensity = GetTickCount64() + 2000;
                        }
                    }
                    if (!shutdown.asked && viewer.toolbar.enabled)
                        tools.update(viewer, adb, installer);
                    for (auto &file : viewer.dropped)
                        installer.add(file);
                    viewer.dropped.clear();
                    if (!shutdown.asked && viewer.hwnd && installer.update(adb, GetTickCount64())) {
                        viewer.status = installer.text;
                        viewer.retitle();
                    }
                    bool late = cfg->timeout > 60000 && GetTickCount64() - start + 1000 >= cfg->timeout;
                    if (viewer.closed || (late && !shutdown.asked)) {
                        viewer.closed = false;
                        viewer.keys.clear(viewer.controls);
                        viewer.controls.release();
                        if (shutdown.request(adb, GetTickCount64())) {
                            stop = true;
                            break;
                        }
                        viewer.status = "Saving and shutting down...";
                        if (viewer.hwnd)
                            viewer.retitle();
                    }
                    if (shutdown.expired(adb, GetTickCount64())) {
                        fprintf(stderr, "Android did not shut down in time\n");
                        stop = true;
                        break;
                    }
                    if (cfg->serialInput)
                        serialInput();
                    if (GetTickCount64() >= nextSnapshot) {
                        nextSnapshot = GetTickCount64() + 2000;
                        snapshot();
                    }
                } catch (const std::exception &e) {
                    fprintf(stderr, "host I/O: %s\n", e.what());
                    failed = true;
                    stop = true;
                }
            }
            if (period) {
                auto now = std::chrono::steady_clock::now();
                if (next <= now) {
                    next += std::chrono::microseconds(std::max(500u, period));
                    if (next < now)
                        next = now;
                    std::lock_guard<std::mutex> guard(bus.mutex);
                    vio::Device timer;
                    timer.irq = 2;
                    try {
                        bus.deliver(timer);
                    } catch (...) {
                        failed = true;
                        stop = true;
                    }
                }
            }
            LARGE_INTEGER due{};
            due.QuadPart = -5000;
            if (tick && SetWaitableTimer(tick, &due, 0, nullptr, nullptr, FALSE))
                WaitForSingleObject(tick, 10);
            else
                Sleep(1);
        }
        const bool timeout = cfg && !stop && !bus.broken;
        if (tick)
            CloseHandle(tick);
        stop = true;
        for (int retry = 0; retry < 100; retry++) {
            bool pending = false;
            for (U i = 0; i < workers.size(); i++) {
                if (WaitForSingleObject(workers[i].native_handle(), 0) != WAIT_OBJECT_0) {
                    pending = true;
                    WHvCancelRunVirtualProcessor(part, i, 0);
                }
            }
            if (!pending)
                break;
            Sleep(10);
            if (retry == 99) {
                flushIfIdle();
                TerminateProcess(GetCurrentProcess(), 124);
            }
        }
        for (auto &w : workers)
            w.join();
        flushSerial();
        if (cfg) {
            bus.finish();
            snapshot();
        }
        fprintf(stderr, "\nports:");
        for (auto port : unknown)
            fprintf(stderr, " %x", port);
        fprintf(stderr, "\n");
        if (cfg) {
            require(!timeout, "machine timeout");
            require((cfg->ready.empty() ? power : ready) && !failed && !bus.broken,
                    "machine stopped without success");
        } else
            require(ready && power && !failed && !bus.broken, "incomplete boot");
    }
};
int32_t emu_machine(const wchar_t *dir) {
    try {
        Machine cfg(std::filesystem::absolute(dir));
        MEMORYSTATUSEX host{sizeof(host)};
        require(GlobalMemoryStatusEx(&host), "Cannot query Windows memory");
        auto choice = Machine::chooseRam(cfg.bytes, std::min(host.ullAvailPhys, host.ullAvailPageFile),
                                         cfg.accelerated);
        fprintf(stderr, "%sRAM selected=%llu MiB available=%llu MiB commit=%llu MiB\n",
                choice.warning ? "Warning: low Windows memory. " : "", choice.bytes / MiB,
                host.ullAvailPhys / MiB, host.ullAvailPageFile / MiB);
        if (!choice.bytes) {
            auto message = "Not enough Windows memory for " +
                std::to_string(cfg.bytes ? cfg.bytes / MiB : 2048) + " MiB guest plus " +
                std::to_string(cfg.accelerated ? 1792 : 1024) + " MiB reserve. Free physical " +
                std::to_string(host.ullAvailPhys / MiB) + " MiB, commit " +
                std::to_string(host.ullAvailPageFile / MiB) + " MiB. Reduce ram_mib or close other apps.";
            if (cfg.window)
                MessageBoxW(nullptr, std::wstring(message.begin(), message.end()).c_str(), L"Blood Emulator", MB_ICONERROR);
            throw std::runtime_error(message);
        }
        cfg.bytes = choice.bytes;
        Board board;
        board.cfg = &cfg;
        board.mode = 8;
        board.boot(cfg.cpus);
        require(board.cleanup(), "machine teardown");
        return 0;
    } catch (std::exception &e) {
        fprintf(stderr, "machine: %s\n", e.what());
        return E_FAIL;
    }
}
int32_t emu_android_probe() {
    try {
        Board board;
        board.mode = 7;
        board.boot(2);
        require(board.cleanup(), "teardown");
        require(!board.bus.data.writes && !board.bus.system.writes, "unexpected writes");
        return 0;
    } catch (std::exception &e) {
        fprintf(stderr, "%s\n", e.what());
        return E_FAIL;
    }
}
int32_t emu_devices(uint32_t mode) {
    if (!mode || (mode > 4 && mode != 6))
        return E_INVALIDARG;
    bool ok = false;
    try {
        Board board;
        board.mode = mode;
        board.boot(2);
        require(board.cleanup(), "teardown");
        require(board.bus.data.writes && board.bus.data.flushes, "durability");
        require(board.bus.frames == 2 && board.bus.exchangeSeen && board.bus.eventsSent, "peripherals");
        ok = true;
    } catch (std::exception &e) {
        fprintf(stderr, "%s\n", e.what());
    }
    printf("{\"backend\":\"whp\",\"case\":\"devices\",\"status\":\"%s\"}\n", ok ? "PASS" : "FAIL");
    fflush(stdout);
    return ok ? 0 : E_FAIL;
}
int32_t emu_linux(uint32_t cpus) {
    if (cpus != 1 && cpus != 2 && cpus != 4)
        return E_INVALIDARG;
    bool ok = false;
    unsigned idle = 0, busy = 0;
    try {
        Board board;
        board.boot(cpus);
        idle = board.idleMs;
        busy = board.peakBusy;
        require(board.cleanup(), "teardown");
        ok = true;
    } catch (std::exception &e) {
        fprintf(stderr, "%s\n", e.what());
    }
    printf("{\"backend\":\"whp\",\"case\":\"linux\",\"cpus\":%u,\"idle_ms\":%u,\"max_busy_pct\":%u,"
           "\"status\":\"%s\"}\n",
           cpus, idle, busy, ok ? "PASS" : "FAIL");
    fflush(stdout);
    return ok ? 0 : E_FAIL;
}
