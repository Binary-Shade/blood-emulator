#pragma once
#define NOMINMAX
#include "emu.h"
#include <winsock2.h>
#include <windows.h>
#include <winhvplatform.h>
#include <atomic>
#include <thread>
#include <vector>
#include <fstream>
#include <filesystem>
#include <mutex>
#include <cstdio>
#include <stdexcept>
#include <set>
#include <string>
#include <cstring>
using U = uint32_t;
using Q = uint64_t;
using B = unsigned char;
constexpr U MiB = 1 << 20, sizeRam = 512 * MiB, entry = 16 * MiB, params = 0x90000, cmd = 0x80000;
static void require(bool ok, const char *why) {
    if (!ok)
        throw std::runtime_error(why);
}
static void wh(HRESULT hr, const char *op) {
    if (FAILED(hr)) {
        fprintf(stderr, "%s: %08X\n", op, unsigned(hr));
        throw std::runtime_error(op);
    }
}
template <class T> static T get(const B *p) {
    T v;
    memcpy(&v, p, sizeof v);
    return v;
}
template <class T> static void put(B *p, T v) { memcpy(p, &v, sizeof v); }
