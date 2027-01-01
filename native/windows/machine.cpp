#include "emu.h"

#include <cstdio>
#include <io.h>
#include <fcntl.h>
int wmain(int argc, wchar_t **argv) {
    if (argc != 2) {
        fputs("Usage: machine.exe BUNDLE_DIRECTORY\n", stderr);
        return 2;
    }

    _setmode(_fileno(stderr), _O_BINARY);
    return emu_machine(argv[1]) ? 1 : 0;
}
