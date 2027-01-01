#include "emu.h"
#include <cstdio>
int main() {
    const auto result = emu_android_probe();
    puts(result ? "Android probe FAIL" : "Android probe PASS");
    return result ? 1 : 0;
}
