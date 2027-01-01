// Included inside vio, after Device. PCI mechanism 1, single-function bus 0.
struct Pci {
    B cfg[256]{}, table[80]{};
    U slot = 0, pending = 0;
    bool linkUp = false;
    U vectors = 3;
    Q delivered = 0;
    H configVector = 0xffff, vector[4]{0xffff, 0xffff, 0xffff, 0xffff};
    void init(U number, U type) {
        slot = number;
        put(cfg, H(0x1af4));
        put(cfg + 2, H(0x1040 + type));
        cfg[6] = 16;
        cfg[8] = 1;
        cfg[11] = type == 1 ? 2 : type == 2 ? 1 : type == 16 ? 3 : type == 25 ? 4 : 0xff;
        cfg[10] = type == 25 ? 1 : type == 2 || type == 16 ? 0x80 : 0;
        put(cfg + 0x10, U(base) + slot * 0x4000);
        put(cfg + 0x2c, H(0x1af4));
        put(cfg + 0x2e, H(0x1040 + type));
        cfg[0x34] = 0x40;
        // One configuration vector plus one per queue.
        vectors = type == 25 ? 5 : type == 19 ? 4 : 3;
        cfg[0x40] = 0x11;
        cfg[0x41] = 0x50;
        cfg[0x42] = B(vectors - 1);
        put(cfg + 0x44, 0x3000u);
        put(cfg + 0x48, 0x3800u);
        for (U i = 0; i < vectors; i++)
            table[i * 16 + 12] = 1;
        auto cap = [&](U at, B next, B kind, U offset, U length) {
            auto c = cfg + at;
            c[0] = 9;
            c[1] = next;
            c[2] = kind == 2 ? 20 : 16;
            c[3] = kind;
            put(c + 8, offset);
            put(c + 12, length);
        };
        cap(0x50, 0x60, 1, 0, 56);
        cap(0x60, 0x74, 2, 0x1000, type == 25 ? 16 : 12);
        put(cfg + 0x70, 4u);
        cap(0x74, 0x84, 3, 0x2000, 1);
        cap(0x84, 0, 4, 0x2100, 256);
    }
    void hostVisible() {
        // BAR2/3, 64-bit prefetchable. The device registers remain in BAR0.
        put(cfg + 0x18, Machine::gpuBase | 12ull);
        cfg[0x85] = 0x94;
        B cap[24] = {9, 0, 24, 8, 2, 1};
        put(cap + 12, U(Machine::gpuSize));
        memcpy(cfg + 0x94, cap, sizeof cap);
    }
    void fire(WHV_PARTITION_HANDLE part, U index) {
        if (index >= vectors)
            return;
        B *t = table + 16 * index;
        if ((cfg[0x43] & 0xc0) != 0x80 || (t[12] & 1)) {
            pending |= 1u << index;
            return;
        }
        U addr = get<U>(t), data = get<U>(t + 8);
        require((addr & 0xfff00000) == 0xfee00000 && !get<U>(t + 4) && (data & 255) >= 16 &&
                    ((data >> 8) & 7) <= 1,
                "MSI-X message");
        WHV_INTERRUPT_CONTROL irq{};
        irq.Destination = (addr >> 12) & 255;
        irq.DestinationMode = (addr >> 2) & 1;
        irq.Vector = data & 255;
        irq.Type = (data >> 8) & 7;
        wh(WHvRequestInterrupt(part, &irq, sizeof irq), "PCI interrupt");
        ++delivered;
        pending &= ~(1u << index);
    }
    void replay(WHV_PARTITION_HANDLE part) {
        for (U i = 0; i < vectors; i++)
            if (pending & (1u << i))
                fire(part, i);
    }
    U config(WHV_PARTITION_HANDLE part, U off, U width, bool write, U v) {
        if (!write) {
            U result = 0;
            memcpy(&result, cfg + off, width);
            return result;
        }
        for (U i = 0; i < width; i++) {
            U a = off + i;
            B b = B(v >> (8 * i));
            if (a == 4)
                cfg[a] = b & 7;
            if (a == 5)
                cfg[a] = b & 4;
            if (a == 0x43)
                cfg[a] = b & 0xc0;
            if (a >= 0x11 && a <= 0x13)
                cfg[a] = a == 0x11 ? b & 0xc0 : b;
            if (cfg[0x85] && a >= 0x1b && a <= 0x1f)
                cfg[a] = a == 0x1b ? b & 0x80 : b;
        }
        replay(part);
        return 0;
    }
    // Return true when the worker needs to check for new descriptors.
    bool access(WHV_PARTITION_HANDLE part, Device &d, Memory mem, U a,
                WHV_EMULATOR_MEMORY_ACCESS_INFO &m) {
        U n = m.AccessSize;
        require((n == 1 || n == 2 || n == 4 || n == 8) && !(a % (n)) && a + n <= 0x4000,
                "PCI BAR width");
        Q v = 0;
        if (m.Direction)
            memcpy(&v, m.Data, n);
        else
            memset(m.Data, 0, n);
        if (a >= 0x3000 && a < 0x3000 + 16 * vectors) {
            auto t = table + (a - 0x3000);
            if (m.Direction) {
                memcpy(t, m.Data, n);
                replay(part);
            } else
                memcpy(m.Data, t, n);
        } else if (a == 0x3800 && !m.Direction)
            memcpy(m.Data, &pending, std::min<U>(4, n));
        else if (a == 0x2000 && !m.Direction) {
            m.Data[0] = B(d.interrupt);
            d.interrupt = 0;
        } else if (a >= 0x2100 && a < 0x2200 && !m.Direction) {
            U off = a - 0x2100;
            if (d.type == 25) {
                const U sound[4] = {0, 1, 1, 0}; // jacks, streams, channel maps, controls
                if (off < sizeof sound)
                    memcpy(m.Data, reinterpret_cast<const B *>(sound) + off, std::min<U>(n, 16 - off));
                return false;
            }
            if (d.type == 1) {
                // VIRTIO_NET_F_MAC and VIRTIO_NET_F_STATUS, little-endian link-up.
                const B config[8] = {0x52,      0x54, 0, 0x12, 0x34, B(linkUp ? 0x56 : 0x50 + slot - 1),
                                     B(linkUp), 0};
                if (off < sizeof config)
                    memcpy(m.Data, config + off, std::min<U>(n, 8 - off));
                return false;
            }
            Q result = d.type == 19 && off < 8 ? Q(d.cid) >> (8 * off)
                       : d.type == 16          ? (off == 8 ? 1 : off == 12 && cfg[0x85] ? 2 : 0)
                       : d.disk                ? (off < 8     ? d.disk->capacity >> (8 * off)
                                                  : off == 12 ? depth - 2
                                                              : 0)
                                               : 0;
            memcpy(m.Data, &result, n);
        } else if (a >= 0x1000 && a < (d.type == 25 ? 0x1010u : 0x100cu) && m.Direction) {
            require(v < d.queues && (cfg[4] & 4), "PCI queue notify");
            return true;
        } else if (a < 56) {
            U i = d.selected;
            Ring *q = i < d.queues ? &d.rings[i] : nullptr;
            if (!m.Direction) {
                B r[56]{};
                put(r, d.featureSel);
                put(r + 4, d.read(16));
                put(r + 8, d.driverSel);
                if (d.driverSel < 2)
                    put(r + 12, d.driver[d.driverSel]);
                put(r + 16, configVector);
                put(r + 18, H(d.queues));
                r[20] = B(d.status);
                put(r + 22, H(i));
                if (q) {
                    put(r + 24, H(q->count ? q->count : depth));
                    put(r + 26, vector[i]);
                    put(r + 28, H(q->enabled));
                    put(r + 30, H(i));
                    put(r + 32, q->desc);
                    put(r + 40, q->avail);
                    put(r + 48, q->used);
                }
                memcpy(m.Data, r + a, n);
            } else
                switch (a) {
                case 0:
                    d.featureSel = U(v);
                    break;
                case 8:
                    d.driverSel = U(v);
                    break;
                case 12:
                    d.write(0x20, U(v), mem);
                    break;
                case 16:
                    configVector = v < vectors ? H(v) : 0xffff;
                    break;
                case 20:
                    d.write(0x70, B(v), mem);
                    if (!d.status) {
                        pending = 0;
                        configVector = vector[0] = vector[1] = vector[2] = vector[3] = 0xffff;
                    }
                    return (d.status & 4) != 0;
                case 22:
                    d.selected = H(v);
                    break;
                case 24:
                    d.write(0x38, H(v), mem);
                    break;
                case 26:
                    if (q)
                        vector[i] = v < vectors ? H(v) : 0xffff;
                    break;
                case 28:
                    if (q && !q->count)
                        q->count = depth;
                    d.write(0x44, H(v), mem);
                    break;
                default:
                    if (a >= 32) {
                        require(n == 4 || n == 8, "PCI queue address");
                        require(!(a % n), "unaligned PCI queue address");
                        U reg = 0x80 + ((a - 32) / 8) * 16 + (a & 4);
                        d.write(reg, U(v), mem);
                        if (n == 8)
                            d.write(reg + 4, U(v >> 32), mem);
                    }
                }
        }
        return false;
    }
};
