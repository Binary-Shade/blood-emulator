// 16550 diagnostic port. Transmit drains synchronously, receive uses a bounded FIFO.
struct Uart {
    B ier = 0, lcr = 3, mcr = 0, fcr = 0, scratch = 0, dll = 1, dlm = 0;
    bool thre = false, asserted = false;
    std::deque<B> rx;
    U interrupts = 0;
    B cause() const {
        if ((ier & 1) && !rx.empty())
            return 4;
        if ((ier & 2) && thre)
            return 2;
        return 1;
    }
    template <class Raise> void update(Raise raise) {
        if (!(mcr & 8) || cause() == 1) {
            asserted = false;
            return;
        }
        if (!asserted && raise()) {
            asserted = true;
            ++interrupts;
        }
    }
    template <class Output> B access(U reg, bool write, B value, Output output) {
        if (lcr & 128) {
            if (reg == 0) {
                if (write)
                    dll = value;
                return dll;
            }
            if (reg == 1) {
                if (write)
                    dlm = value;
                return dlm;
            }
        }
        switch (reg) {
        case 0:
            if (write) {
                if (mcr & 16) {
                    if (rx.size() < 256)
                        rx.push_back(value);
                } else
                    output(value);
                thre = true;
            } else if (!rx.empty()) {
                B b = rx.front();
                rx.pop_front();
                return b;
            }
            return 0;
        case 1:
            if (write) {
                if ((value & 2) && !(ier & 2))
                    thre = true;
                ier = value & 15;
            }
            return ier;
        case 2: {
            if (write) {
                fcr = value & 0xc9;
                if (value & 2)
                    rx.clear();
                if (value & 4)
                    thre = true;
                return 0;
            }
            B id = cause();
            if (id == 2)
                thre = false;
            return id | ((fcr & 1) ? 0xc0 : 0);
        }
        case 3:
            if (write)
                lcr = value;
            return lcr;
        case 4:
            if (write)
                mcr = value & 31;
            return mcr;
        case 5:
            return rx.empty() ? 0x60 : 0x61;
        case 6:
            return (mcr & 16) ? B(((mcr & 2) << 3) | ((mcr & 1) << 5) | ((mcr & 12) << 4)) : 0xb0;
        case 7:
            if (write)
                scratch = value;
            return scratch;
        }
        return 0;
    }
};
