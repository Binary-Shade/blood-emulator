#define PROBE_FAILURE "BOARD_FAIL"
#include "../../guest/boot.h"

static void pause_ms(long ms) {
    struct time t = {ms / 1000, (ms % 1000) * 1000000};
    call(35, (U)&t, 0, 0, 0);
}
static long raw_port(const char *path) {
    long fd = openfile(path, 2 | 0x100 | 0x800);
    unsigned term[16] = {0};
    if (fd < 0 || call(16, fd, 0x5401, (U)term, 0))
        return -1;
    term[0] = term[1] = term[3] = 0;
    return call(16, fd, 0x5402, (U)term, 0) ? -1 : fd;
}
static int expect_frame(long fd, const char *text) {
    union {
        unsigned words[16];
        char bytes[64];
    } msg;
    unsigned len = 0, got = 0;
    while (text[len])
        len++;
    for (int i = 0; i < 180 && got < 8 + len; i++) {
        long n = call(0, fd, (U)msg.bytes + got, 8 + len - got, 0);
        if (n > 0)
            got += n;
        else
            pause_ms(10);
    }
    if (got != 8 + len || msg.words[0] != 0x80000002u || msg.words[1] != len)
        return 0;
    for (unsigned i = 0; i < len; i++)
        if (msg.bytes[8 + i] != text[i])
            return 0;
    return 1;
}
static int test(void) {
    CHECK(setup_guest());
    pause_ms(250);
    for (int i = 0; i < 3; i++) {
        char name[] = "/dev/hvc0", message[] = "HVC0!";
        name[8] += i;
        message[3] += i;
        long fd = openfile(name, 2 | 0x100 | 0x800);
        CHECK(fd >= 0);
        CHECK(call(1, fd, (U)message, 5, 0) == 5);
        closefile(fd);
    }
    logline("BOARD_CONSOLES");
    long serial = openfile("/dev/ttyS0", 2 | 0x100 | 0x800);
    CHECK(serial >= 0);
    unsigned term[16] = {0};
    CHECK(!call(16, serial, 0x5401, (U)term, 0));
    term[0] = term[1] = term[3] = 0;
    CHECK(!call(16, serial, 0x5402, (U)term, 0));
    static char payload[256];
    for (int i = 0; i < 256; i++)
        payload[i] = 'a' + i % 26;
    CHECK(call(1, serial, (U)payload, 256, 0) == 256);
    char value = 0;
    for (int attempt = 0; attempt < 200; attempt++) {
        if (call(0, serial, (U)&value, 1, 0) == 1)
            break;
        pause_ms(10);
    }
    CHECK(value == 'Q');
    pause_ms(100);
    closefile(serial);
    logline("BOARD_UART");
    long ctl = raw_port("/dev/hvc3"), data = raw_port("/dev/hvc4");
    CHECK(ctl >= 0 && data >= 0);
    static const struct {
        unsigned cmd, size;
        char payload[12];
    } request = {2, 12, "list-sensors"};
    CHECK(call(1, ctl, (U)&request, 5, 0) == 5);
    pause_ms(30);
    CHECK(call(1, ctl, (U)&request + 5, sizeof request - 5, 0) == sizeof request - 5);
    CHECK(expect_frame(ctl, "503\n"));
    CHECK(expect_frame(data, "acceleration:0:9.80665:0\n"));
    CHECK(expect_frame(data, "gyroscope:0:0:0\n"));
    CHECK(expect_frame(data, "magnetic:0:5.9:-48.4\n"));
    CHECK(expect_frame(data, "light:1000\n"));
    CHECK(expect_frame(data, "pressure:1013.25\n"));
    closefile(ctl);
    closefile(data);
    logline("BOARD_SENSORS_PASS");
    long vt = openfile("/dev/tty1", 2 | 0x100);
    CHECK(vt >= 0 && !call(16, vt, 0x4b3a, 1, 0)); // KD_GRAPHICS disables the text cursor.
    long fb = openfile("/dev/fb0", 2);
    CHECK(fb >= 0);
    static unsigned pixels[1280 * 720];
    for (unsigned i = 0; i < 1280 * 720; i++)
        pixels[i] = ((i % 1280) & 255) << 16 | ((i / 1280) & 255) << 8 | 0x5a;
    CHECK(call(1, fb, (U)pixels, sizeof pixels, 0) == sizeof pixels);
#ifdef WINDOW_TEST
    int fd = -1;
    for (int i = 0; i < 10; i++) {
        char path[] = "/dev/input/event0";
        path[16] += i;
        long candidate = openfile(path, 0x800);
        if (candidate < 0)
            continue;
        char name[64] = {0};
        if (call(16, candidate, 0x80404506, (U)name, 0) > 0 && name[0] == 'B' && name[1] == 'l') {
            fd = candidate;
            break;
        }
        closefile(candidate);
    }
    CHECK(fd >= 0);
    logline("BOARD_INPUT_READY");
    unsigned seen = 0;
    struct {
        long sec, usec;
        unsigned short type, code;
        int value;
    } event;
    for (int i = 0; i < 400 && seen != 63; i++) {
        if (call(0, fd, (U)&event, sizeof event, 0) != sizeof event) {
            pause_ms(10);
            continue;
        }
        if (event.type == 1 && event.code == 30)
            seen |= event.value ? 1 : 2;
        if (event.type == 1 && event.code == 330)
            seen |= event.value ? 4 : 8;
        if (event.type == 3 && event.code == 53 && event.value >= 637 && event.value <= 643)
            seen |= 16;
        if (event.type == 3 && event.code == 54 && event.value >= 357 && event.value <= 363)
            seen |= 32;
    }
    CHECK(seen == 63);
    logline("BOARD_INPUT_PASS");
    closefile(fd);
#endif
    pause_ms(2500);
    closefile(fb);
    return 1;
}
__attribute__((force_align_arg_pointer, noreturn)) void _start(void) {
    if (test())
        logline("BOARD_PASS");
    call(169, 0xfee1dead, 672274793, 0x4321fedc, 0);
    for (;;)
        call(34, 0, 0, 0, 0);
}
