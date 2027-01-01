#include "emu.h"
#include <cstdio>

int main() {
    const auto before = emu_handles();
    Echo output{};
    for (uint64_t i=0; i<10000; ++i) {
        const Echo input{1, i==0 ? -2147024809 : 0, 0x100000000ULL+i};
        if (emu_echo(&input,&output)!=input.status || output.value!=input.value ||
            output.version!=1 || output.status!=input.status) return 1;
    }
    const auto after = emu_handles();
    if (!after || after>before || emu_echo(nullptr,&output)>=0 || emu_smoke(0)>=0) return 1;
    puts("{\"backend\":\"native-abi\",\"status\":\"PASS\",\"cycles\":10000}");
    const auto result = emu_smoke(100);
    return result==1 ? 77 : result!=0;
}
