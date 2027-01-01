#pragma once
typedef unsigned long U;
static long call(long n, U a, U b, U c, U d) {
    register U r10 asm("r10") = d;
    register U r8 asm("r8") = 0;
    asm volatile("syscall"
                 : "+a"(n)
                 : "D"(a), "S"(b), "d"(c), "r"(r10), "r"(r8)
                 : "rcx", "r11", "memory");
    return n;
}
static void logline(const char *s) {
    U n = 0;
    while (s[n])
        n++;
    call(1, 1, (U)s, n, 0);
}
struct time {
    long sec, ns;
};
