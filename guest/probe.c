#define PROBE_FAILURE "M4_FAIL"
#include "boot.h"

static int probe(void) {
    CHECK(setup_guest());
    CHECK(!call(83, (U)"/dev/binderfs", 0755, 0, 0));
    CHECK(!call(165, (U)"binder", (U)"/dev/binderfs", (U)"binder", 0));
    long fd = openfile("/dev/binderfs/binder", 2);
    CHECK(fd >= 0);
    int version = 0;
    CHECK(fd >= 0 && !call(16, fd, 0xc0046209, (U)&version, 0) && version == 8);
    closefile(fd);
    logline("M4_BINDER_VERSION_8");
    char ro[4] = {0};
    CHECK(readfile("/sys/block/vda/ro", ro, 3) > 0);
    const char *system = ro[0] == '1' ? "/dev/vda" : "/dev/vdb";
    CHECK(!call(165, (U)system, (U)"/android", (U)"ext4", 1));
    logline("M4_SYSTEM_MOUNTED");
    char buf[4];
    CHECK(readfile("/android/system/build.prop", buf, 4) == 4);
    CHECK(readfile("/android/system/bin/init", buf, 4) == 4 && buf[0] == 127 &&
          buf[1] == 'E' && buf[2] == 'L' && buf[3] == 'F');
    logline("M4_ANDROID_INIT_PRESENT");
    CHECK(!call(165, (U)"/dev", (U)"/android/dev", 0, 4096));
    CHECK(!call(165, (U)"/proc", (U)"/android/proc", 0, 4096));
    int pipefd[2];
    CHECK(!call(22, (U)pipefd, 0, 0, 0));
    long pid = call(57, 0, 0, 0, 0);
    CHECK(pid >= 0);
    if (!pid) {
        closefile(pipefd[0]);
        call(33, pipefd[1], 1, 0, 0);
        call(33, pipefd[1], 2, 0, 0);
        if (!call(161, (U)"/android", 0, 0, 0) && !call(80, (U)"/", 0, 0, 0)) {
            const char *args[] = {"/system/bin/bootstrap/linker64",
                                  "/system/bin/toybox", "uname", "-m", 0};
            const char *env[] = {"LD_LIBRARY_PATH=/system/lib64/bootstrap:/system/lib64", 0};
            call(59, (U)args[0], (U)args, (U)env, 0);
        }
        call(60, 127, 0, 0, 0);
        __builtin_unreachable();
    }
    closefile(pipefd[1]);
    static char output[512];
    long n;
    int match = 0;
    while ((n = call(0, pipefd[0], (U)output, sizeof output - 1, 0)) > 0) {
        output[n] = 0;
        logline(output);
        for (long i = 0; i < n; i++)
            if (match < 7)
                match = output[i] == "x86_64\n"[match] ? match + 1 : output[i] == 'x';
    }
    closefile(pipefd[0]);
    int status = -1;
    CHECK(call(61, pid, (U)&status, 0, 0) == pid && status == 0);
    CHECK(n == 0 && match == 7);
    logline("M4_TOYBOX_EXIT_0");
    CHECK(!call(166, (U)"/android/proc", 0, 0, 0));
    CHECK(!call(166, (U)"/android/dev", 0, 0, 0));
    CHECK(!call(166, (U)"/android", 0, 0, 0));
    return 1;
}
__attribute__((force_align_arg_pointer, noreturn)) void _start(void) {
    if (probe()) logline("M4_PROBE_READY");
    call(169, 0xfee1dead, 672274793, 0x4321fedc, 0);
    for (;;) call(34, 0, 0, 0, 0);
}


