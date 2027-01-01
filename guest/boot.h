#include "syscalls.h"
static void report(const char *s) {
    U n = 0;
    while (s[n])
        n++;
    long fd = call(2, (U) "/dev/kmsg", 1, 0, 0);
    if (fd >= 0) {
        call(1, fd, (U)s, n, 0);
        call(3, fd, 0, 0, 0);
    } else
        logline(s);
}
#define logline report
#define CHECK(x)                                                                                        \
    do {                                                                                                \
        if (!(x)) {                                                                                     \
            logline(PROBE_FAILURE " " #x "\n");                                                                \
            return 0;                                                                                   \
        }                                                                                               \
    } while (0)
static long openfile(const char *name, int mode) { return call(2, (U)name, mode, 0600, 0); }
static void closefile(long fd) { call(3, fd, 0, 0, 0); }
static int readfile(const char *path, char *buf, U n) {
    long fd = openfile(path, 0);
    if (fd < 0)
        return -1;
    long len = call(0, fd, (U)buf, n, 0);
    closefile(fd);
    return len;
}
static int setup_guest(void) {
    CHECK(!call(165, (U) "proc", (U) "/proc", (U) "proc", 0));
    CHECK(!call(165, (U) "sysfs", (U) "/sys", (U) "sysfs", 0));
    CHECK(!call(165, (U) "devtmpfs", (U) "/dev", (U) "devtmpfs", 0));
    for (int i = 0; i < 64; i++) {
        char id[] = "/mod00", name[96] = {0};
        id[4] = '0' + (i < 10 ? i : i / 10);
        id[5] = i < 10 ? 0 : '0' + i % 10;
        if (readfile(id, name, sizeof name - 1) < 1)
            break;

        long fd = openfile(name, 0);
        CHECK(fd >= 0 && !call(313, fd, (U) "", 0, 0));
        closefile(fd);
    }
    return 1;
}
