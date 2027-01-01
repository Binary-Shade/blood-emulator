#pragma once
#include <stdint.h>
struct Echo { uint32_t version; int32_t status; uint64_t value; };
static_assert(sizeof(Echo)==16);
#ifdef emu_EXPORTS
#define EMU_API extern "C" __declspec(dllexport)
#else
#define EMU_API extern "C" __declspec(dllimport)
#endif
EMU_API int32_t emu_echo(const Echo*, Echo*);
EMU_API uint32_t emu_handles();
EMU_API int32_t emu_smoke(uint32_t repeat);
EMU_API int32_t emu_devices(uint32_t mode);
EMU_API int32_t emu_linux(uint32_t cpus);
EMU_API int32_t emu_android_probe();
EMU_API int32_t emu_machine(const wchar_t *dir);
