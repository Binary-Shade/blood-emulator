#define PROBE_FAILURE "M3_FAIL"
#include "boot.h"
static int format(const char *disk) {
    long pid = call(57, 0, 0, 0, 0);
    if (pid == 0) {
        const char *args[] = {
            "/mkfs", "-t", "ext4", "-q", "-F", "-E", "nodiscard,lazy_itable_init=0,lazy_journal_init=0",
            disk,    0};
        call(59, (U)args[0], (U)args, 0, 0);
        call(60, 1, 0, 0, 0);
    }
    int status = 0;
    return pid > 0 && call(61, pid, (U)&status, 0, 0) == pid && status == 0;
}
static void pause10(void) {
    struct time delay = {0, 10000000};
    call(35, (U)&delay, 0, 0, 0);
}
static int peripherals(void) {
    int input = openfile("/dev/input/event0", 0x800);
    CHECK(input >= 0);
    int tty = openfile("/dev/hvc0", 2 | 0x100 | 0x800);
    CHECK(tty >= 0);
    unsigned term[16] = {0};
    CHECK(call(16, tty, 0x5401, (U)term, 0) == 0);
    term[0] = term[1] = term[3] = 0;
    CHECK(call(16, tty, 0x5402, (U)term, 0) == 0);
    unsigned frame[] = {0x334d5545, 0x10001, 4, 1, 1, 0, 0x474e4950};
    CHECK(call(1, tty, (U)frame, 28, 0) == 28);
    unsigned reply[7] = {0};
    int got = 0;
    for (int i = 0; i < 100 && got < 28; i++) {
        long n = call(0, tty, (U)reply + got, 28 - got, 0);
        if (n > 0)
            got += n;
        else
            pause10();
    }
    frame[1] = 0x20001;
    frame[6] = 0x474e4f50;
    CHECK(got == 28);
    for (int i = 0; i < 7; i++)
        CHECK(frame[i] == reply[i]);
    logline("M3_CONSOLE");
    struct event {
        U sec, usec;
        unsigned short type, code;
        int value;
    } e;
    unsigned state = 0;
    int contacts = 0;
    for (int i = 0; i < 200 && state != 31; i++) {
        if (call(0, input, (U)&e, sizeof e, 0) != sizeof e) {
            pause10();
            continue;
        }
        if (e.type == 1 && e.code == 30)
            state |= e.value ? 1 : 2;
        if (e.type == 3 && e.code == 57) {
            contacts += e.value >= 0 ? 1 : -1;
            if (contacts == 2)
                state |= 4;
            if (!contacts && (state & 4))
                state |= 8;
        }
        if (e.type == 3 && e.code == 53 && e.value == 125)
            state |= 16;
    }
    CHECK(state == 31);
    logline("M3_INPUT");
    closefile(tty);
    closefile(input);
    int fb = openfile("/dev/fb0", 2);
    CHECK(fb >= 0);
    static unsigned pixels[640 * 480];
    for (int j = 0; j < 640 * 480; j++)
        pixels[j] = j % 640 < 320 ? 0xef4020 : 0x2070ef;
    CHECK(call(1, fb, (U)pixels, sizeof pixels, 0) == sizeof pixels);
    for (int j = 0; j < 15; j++)
        pause10();
    closefile(fb);
    return 1;
}
static int reconnect(void) {
    // Detach only after closing the handles and unmounting ext4.
    for (int step = 0; step < 2; step++) {
        const char *path = step ? "/sys/bus/platform/drivers/virtio-mmio/bind"
                                : "/sys/bus/platform/drivers/virtio-mmio/unbind";
        for (int i = 0; i < 6; i++) {
            char id[] = "virtio-mmio.0";
            id[12] = '0' + (step ? i : 5 - i);
            int fd = openfile(path, 1);
            CHECK(fd >= 0);
            CHECK(call(1, fd, (U)id, sizeof id - 1, 0) == sizeof id - 1);
            closefile(fd);
        }
    }
    return 1;
}
static int test(void) {
    CHECK(setup_guest());
    char mode[8] = {0}, ro[4] = {0}, bytes[32] = {0};
    CHECK(readfile("/proc/sys/kernel/hostname", mode, 7) > 0);
    CHECK(readfile("/sys/block/vda/ro", ro, 3) > 0);
    const char *disk = ro[0] == '1' ? "/dev/vdb" : "/dev/vda";
    const char *base = ro[0] == '1' ? "/dev/vda" : "/dev/vdb";
    CHECK(readfile(base, bytes, 4) == 4 && bytes[0] == 'B' && bytes[1] == 'A' && bytes[2] == 'S' &&
          bytes[3] == 'E');
    long fd = openfile(base, 1);
    if (fd >= 0) {
        CHECK(call(1, fd, (U) "NO", 2, 0) < 0);
        closefile(fd);
    }
    CHECK(readfile("/dev/hwrng", bytes, 32) == 32);
    logline("M3_RO_RNG\n");
    if (mode[0] == 'c')
        CHECK(format(disk));
    CHECK(!call(165, (U)disk, (U) "/data", (U) "ext4", 0));
    const char *path = "/data/probe";
    if (mode[0] == 'c') {
        fd = openfile(path, 1 | 64 | 128);
        CHECK(fd >= 0);
        CHECK(call(1, fd, (U)bytes, 32, 0) == 32);
        CHECK(!call(74, fd, 0, 0, 0));
        closefile(fd);
        call(162, 0, 0, 0, 0);
    } else
        CHECK(readfile(path, bytes, 32) == 32);
    // Force ENOSPC inside the disposable virtual disk, never on the host.
    fd = openfile("/data/full", 1 | 64 | 128);
    CHECK(fd >= 0);
    CHECK(call(285, fd, 0, 0, 64 * 1024 * 1024) == -28);
    closefile(fd);
    CHECK(!call(87, (U) "/data/full", 0, 0, 0));
    logline("M3_ENOSPC");
    char hex[74] = "M3_FILE ";
    for (int j = 0; j < 32; j++) {
        hex[8 + 2 * j] = "0123456789abcdef"[(unsigned char)bytes[j] >> 4];
        hex[9 + 2 * j] = "0123456789abcdef"[bytes[j] & 15];
    }
    hex[72] = '\n';
    logline(hex);
    if (mode[0] == 'x') {
        // The test harness interrupts this boot during uncommitted scratch writes.
        fd = openfile("/data/unfinished", 1 | 64 | 512);
        CHECK(fd >= 0);
        static char buf[4096];
        for (int i = 0; i < 128; i++)
            CHECK(call(1, fd, (U)buf, sizeof buf, 0) == sizeof buf);
        logline("M3_INTERRUPT");
        for (;;)
            pause10();
    }
    CHECK(!call(166, (U) "/data", 0, 0, 0));
    CHECK(peripherals());
    char original[32];
    for (int i = 0; i < 32; i++)
        original[i] = bytes[i];
    CHECK(reconnect());
    logline("M3_REBOUND");
    CHECK(readfile("/dev/hwrng", bytes, 32) == 32);
    CHECK(readfile(base, bytes, 4) == 4 && bytes[0] == 'B');
    CHECK(!call(165, (U)disk, (U) "/data", (U) "ext4", 0));
    CHECK(readfile(path, bytes, 32) == 32);
    for (int i = 0; i < 32; i++)
        CHECK(bytes[i] == original[i]);
    CHECK(!call(166, (U) "/data", 0, 0, 0));
    CHECK(peripherals());
    return 1;
}
__attribute__((force_align_arg_pointer, noreturn)) void _start(void) {
    if (test())
        logline("M3_READY\n");
    call(169, 0xfee1dead, 672274793, 0x4321fedc, 0);
    for (;;)
        call(34, 0, 0, 0, 0);
}
