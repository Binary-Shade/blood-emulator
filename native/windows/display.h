#include "scanout.h"
// Monitor description with one timing. Without it the guest kernel assumes 60 Hz.
static std::array<B, 128> makeEdid(U w, U h, U hz) {
    std::array<B, 128> e{};
    memcpy(e.data(), "\x00\xff\xff\xff\xff\xff\xff\x00", 8);
    U blankX = 160, blankY = 30, mmX = w * 254 / 1600, mmY = h * 254 / 1600; // 160 dpi
    U clock = U((Q(w + blankX) * (h + blankY) * hz + 5000) / 10000);
    require(w < 4096 && h < 4096 && clock < 65536, "display refresh rate is too high for this size");
    e[8] = 0x09; // Manufacturer "BLD"
    e[9] = 0x84;
    e[10] = 1;
    e[16] = 1;
    e[17] = 36; // 2026
    e[18] = 1;
    e[19] = 4;
    e[20] = 0xa5; // Digital, 8 bits per color, DisplayPort
    e[21] = B(mmX / 10);
    e[22] = B(mmY / 10);
    e[23] = 120;
    e[24] = 6; // sRGB, first timing is preferred
    const B colors[] = {0xee, 0x91, 0xa3, 0x54, 0x4c, 0x99, 0x26, 0x0f, 0x50, 0x54};
    memcpy(&e[25], colors, sizeof colors);
    memset(&e[38], 1, 16);
    auto t = &e[54];
    t[0] = B(clock);
    t[1] = B(clock >> 8);
    t[2] = B(w);
    t[3] = B(blankX);
    t[4] = B(w >> 8 << 4 | blankX >> 8);
    t[5] = B(h);
    t[6] = B(blankY);
    t[7] = B(h >> 8 << 4 | blankY >> 8);
    t[8] = 48; // Horizontal sync offset and width, then vertical
    t[9] = 32;
    t[10] = 3 << 4 | 5;
    t[12] = B(mmX);
    t[13] = B(mmY);
    t[14] = B(mmX >> 8 << 4 | mmY >> 8);
    t[17] = 0x1e;
    memcpy(&e[72], "\x00\x00\x00\xfc\x00" "Blood\n       ", 18);
    e[93] = e[111] = 0x10; // Unused descriptors
    U sum = 0;
    for (auto b : e)
        sum += b;
    e[127] = B(0u - sum);
    return e;
}
struct Display {
    struct Surface {
        U w = 0, h = 0, format = 0;
        std::vector<B> pixels;
        std::vector<Span> backing;
        std::vector<Q> ends;
        void copy(Q offset, B *dest, U len) const {
            size_t i = std::upper_bound(ends.begin(), ends.end(), offset) - ends.begin();
            while (len) {
                require(i < backing.size(), "short GPU backing");
                U n = U(std::min<Q>(len, ends[i] - offset));
                memcpy(dest, backing[i].data + (offset - (i ? ends[i - 1] : 0)), n);
                dest += n;
                len -= n;
                offset += n;
                ++i;
            }
        }
    };
    Scanout screen;
    // Android's composer stores R,G,B,A bytes in surfaces that the kernel labels B8G8R8A8 or B8G8R8X8.
    bool rgba = false;
    U refreshRate = 0;
    U width = 640, height = 480, left = 0, top = 0;
    void reset() {
        active = 0;
        surfaces.clear();
        captured = false;
        screen.resize(0, 0);
    }
    void refresh(const Surface &s, U x, U y, U w, U h) {
        U x0 = std::max(x, left), x1 = std::min(x + w, left + screen.width);
        U y0 = std::max(y, top), y1 = std::min(y + h, top + screen.height);
        if (x0 >= x1 || y0 >= y1)
            return;
        for (U row = y0; row < y1; row++) {
            auto dest = screen.pixels.data() + (row - top) * screen.width + (x0 - left);
            auto src = s.pixels.data() + 4 * (row * s.w + x0);
            bool bgr = s.format == 1 || s.format == 2;
            if (bgr && !rgba)
                memcpy(dest, src, 4 * (x1 - x0));
            else
                for (U i = x0; i < x1; i++, src += 4) {
                    if (bgr || s.format == 67 || s.format == 134)
                        *dest++ = U(src[0]) << 16 | U(src[1]) << 8 | src[2];
                    else if (s.format == 3 || s.format == 4)
                        *dest++ = U(src[1]) << 16 | U(src[2]) << 8 | src[3];
                    else
                        *dest++ = U(src[3]) << 16 | U(src[2]) << 8 | src[1];
                }
        }
        ++screen.generation;
    }
    std::map<U, Surface> surfaces;
    U active = 0;
    bool captured = false;
    std::filesystem::path output;
    void capture(const Surface &s) {
        if (captured || s.w != 640 || s.h != 480)
            return;
        for (U i = 0; i < s.w * s.h; i++) {
            U expected = i % s.w < 320 ? 0xef4020 : 0x2070ef;
            if ((get<U>(&s.pixels[i * 4]) & 0xffffff) != expected)
                return;
        }
        std::ofstream stream(output, std::ios::binary);
        stream << "P6\n640 480\n255\n";
        for (size_t i = 0; i < s.pixels.size(); i += 4) {
            stream.put(s.pixels[i + 2]);
            stream.put(s.pixels[i + 1]);
            stream.put(s.pixels[i]);
        }
        stream.close();
        require(bool(stream), "frame output");
        captured = true;
        fprintf(stderr, "M3_SCANOUT 640x480\n");
    }
    U command(Memory m, Chain &c) {
        std::vector<B> in;
        for (auto &s : c)
            if (!s.write)
                in.insert(in.end(), s.data, s.data + s.len);
        auto word = [&](U pos) {
            require(in.size() >= pos + 4, "GPU request");
            return get<U>(in.data() + pos);
        };
        require(in.size() >= 24, "GPU header");
        B reply[1056]{};
        U n = 24, op = word(0);
        put(reply, 0x1100u);
        if (word(4) & 1) {
            put(reply + 4, word(4) & 3u);
            memcpy(reply + 8, in.data() + 8, 13);
        }
        try {
            if (op == 0x100) {
                put(reply, 0x1101u);
                n = 408;
                put(reply + 32, width);
                put(reply + 36, height);
                put(reply + 40, 1u);
            } else if (op == 0x10a && refreshRate) {
                auto edid = makeEdid(width, height, refreshRate);
                put(reply, 0x1104u);
                n = 1056;
                put(reply + 24, U(edid.size()));
                memcpy(reply + 32, edid.data(), edid.size());
            } else if (op == 0x101) {
                U id = word(24), fmt = word(28), w = word(32), h = word(36);
                require(
                    id && !surfaces.count(id) && w && h && w <= 4096 && h <= 4096 &&
                        ((fmt >= 1 && fmt <= 4) || fmt == 67 || fmt == 68 || fmt == 121 || fmt == 134),
                    "GPU size/format");
                Q bytes = 4ull * w * h;
                for (auto &resource : surfaces)
                    bytes += resource.second.pixels.size();
                if (bytes > 256 * MiB || surfaces.size() >= 128)
                    put(reply, 0x1201u);
                else {
                    Surface s;
                    s.w = w;
                    s.h = h;
                    s.format = fmt;
                    s.pixels.resize(4 * w * h);
                    surfaces.emplace(id, std::move(s));
                }
            } else if (op == 0x102) {
                if (!surfaces.erase(word(24)))
                    put(reply, 0x1203u);
                if (active == word(24)) {
                    active = 0;
                    screen.resize(0, 0);
                }
            } else if (op == 0x103) {
                U id = word(44);
                if (word(40) != 0)
                    put(reply, 0x1202u);
                else if (!id) {
                    active = 0;
                    screen.resize(0, 0);
                } else {
                    auto &s = surfaces.at(id);
                    U x = word(24), y = word(28), w = word(32), h = word(36);
                    require(w && h && x <= s.w && y <= s.h && w <= s.w - x && h <= s.h - y,
                            "scanout area");
                    left = x;
                    top = y;
                    active = id;
                    if (screen.width != w || screen.height != h)
                        screen.resize(w, h);
                    refresh(s, x, y, w, h);
                }
            } else if (op == 0x106) {
                auto &s = surfaces.at(word(24));
                U count = word(28);
                require(count && count <= 65536 && count <= (in.size() - 32) / 16 && s.backing.empty(),
                        "GPU backing");
                std::vector<Span> spans;
                std::vector<Q> ends;
                Q total = 0;
                for (U i = 0; i < count; i++) {
                    U pos = 32 + 16 * i, len = word(pos + 8);
                    require(len > 0, "empty backing");
                    spans.push_back({m.at(get<Q>(in.data() + pos), len), len, false});
                    ends.push_back(total += len);
                }
                s.backing.swap(spans);
                s.ends.swap(ends);
            } else if (op == 0x107) {
                auto &s = surfaces.at(word(24));
                s.backing.clear();
                s.ends.clear();
            } else if (op == 0x105 || op == 0x104) {
                U id = word(op == 0x105 ? 48 : 40);
                auto &s = surfaces.at(id);
                U x = word(24), y = word(28), w = word(32), h = word(36);
                require(x <= s.w && y <= s.h && w <= s.w - x && h <= s.h - y, "GPU rectangle");
                if (op == 0x105 && h && w) {
                    Q offset = get<Q>(in.data() + 40), len = 4ull * ((h - 1) * s.w + w);
                    require(!s.ends.empty() && offset <= s.ends.back() && len <= s.ends.back() - offset,
                            "GPU transfer");
                    for (U row = 0; row < h; row++)
                        s.copy(offset + 4 * row * s.w, s.pixels.data() + 4 * ((y + row) * s.w + x),
                               4 * w);
                } else if (op == 0x104 && id == active) {
                    refresh(s, x, y, w, h);
                    ++screen.frames;
                    if (!output.empty())
                        capture(s);
                }
            } else
                put(reply, 0x1200u);
        } catch (const std::out_of_range &) {
            put(reply, 0x1203u);
        } catch (const std::runtime_error &) {
            put(reply, 0x1205u);
        }
        U sent = 0;
        for (auto &s : c)
            if (s.write) {
                U bytes = std::min(n - sent, s.len);
                memcpy(s.data, reply + sent, bytes);
                sent += bytes;
            }
        require(sent == n, "GPU response");
        return sent;
    }
};
