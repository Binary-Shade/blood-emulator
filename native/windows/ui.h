// Colours, symbols and small drawing helpers shared by the toolbar, the settings and the start screen.
namespace ui {
constexpr COLORREF surface = RGB(0x0e, 0x0e, 0x10), panel = RGB(0x18, 0x18, 0x1b), field = RGB(0x26, 0x26, 0x2a),
                   fieldHot = RGB(0x32, 0x32, 0x37), line = RGB(0x38, 0x38, 0x3c), text = RGB(0xf0, 0xf0, 0xf2),
                   dim = RGB(0xb4, 0xb4, 0xba), red = RGB(0xc8, 0x10, 0x2e), redHot = RGB(0xe0, 0x21, 0x3f),
                   redDown = RGB(0xa0, 0x0d, 0x25);
inline int scaled(int value, int dpi) {
    return MulDiv(value, dpi, 96);
}
inline void fill(HDC dc, const RECT &r, COLORREF color) {
    SetDCBrushColor(dc, color);
    FillRect(dc, &r, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
}
inline HFONT font(int size, int dpi, int weight = FW_NORMAL) {
    return CreateFontW(-scaled(size, dpi), 0, 0, 0, weight, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                       CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, 0, L"Segoe UI");
}
inline void darkCaption(HWND window) {
    BOOL dark = TRUE;
    COLORREF color = surface;
    DwmSetWindowAttribute(window, 20, &dark, sizeof dark);   // DWMWA_USE_IMMERSIVE_DARK_MODE
    DwmSetWindowAttribute(window, 35, &color, sizeof color); // DWMWA_CAPTION_COLOR, Windows 11
}
inline HICON icon(int size) {
    return static_cast<HICON>(LoadImageW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(101), IMAGE_ICON, size, size, 0));
}
// Off-screen picture that replaces the window content in one step.
struct Canvas {
    int width, height;
    HDC dc;
    HBITMAP bitmap;
    HGDIOBJ old;
    DWORD *pixels = nullptr;
    Canvas(int w, int h) : width(std::max(1, w)), height(std::max(1, h)) {
        BITMAPINFO info{};
        info.bmiHeader.biSize = sizeof info.bmiHeader;
        info.bmiHeader.biWidth = width;
        info.bmiHeader.biHeight = -height;
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        dc = CreateCompatibleDC(nullptr);
        bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, reinterpret_cast<void **>(&pixels), nullptr, 0);
        old = SelectObject(dc, bitmap);
        SetBkMode(dc, TRANSPARENT);
    }
    Canvas(const Canvas &) = delete;
    Canvas &operator=(const Canvas &) = delete;
    ~Canvas() {
        SelectObject(dc, old);
        DeleteObject(bitmap);
        DeleteDC(dc);
    }
    void blend(int x, int y, COLORREF color, int alpha) {
        if (!pixels || x < 0 || y < 0 || x >= width || y >= height || alpha <= 0)
            return;
        auto &p = pixels[y * width + x];
        auto mix = [&](int from, int to) { return DWORD(from + (to - from) * alpha / 255); };
        p = mix((p >> 16) & 255, GetRValue(color)) << 16 | mix((p >> 8) & 255, GetGValue(color)) << 8 |
            mix(p & 255, GetBValue(color));
    }
    // Rectangle with smooth, lightly rounded corners.
    void box(const RECT &r, int radius, COLORREF color) {
        GdiFlush();
        for (int y = r.top; y < r.bottom; ++y)
            for (int x = r.left; x < r.right; ++x) {
                double dx = std::max({double(r.left + radius) - x - 0.5, x + 0.5 - (r.right - radius), 0.}),
                       dy = std::max({double(r.top + radius) - y - 0.5, y + 0.5 - (r.bottom - radius), 0.});
                blend(x, y, color, int(255 * std::clamp(radius + 0.5 - std::sqrt(dx * dx + dy * dy), 0., 1.)));
            }
    }
    void show(HDC target, int x = 0, int y = 0) {
        GdiFlush();
        BitBlt(target, x, y, width, height, dc, 0, 0, SRCCOPY);
    }
};
// toolbar.bin: 8 bit masks of all symbols at each size, made by assets/ui/build.ps1.
struct Symbols {
    static constexpr int sizes[] = {24, 30, 36, 42, 48}, count = 11;
    static void draw(Canvas &canvas, int symbol, int wanted, COLORREF color) {
        auto module = GetModuleHandleW(nullptr);
        auto found = FindResourceW(module, MAKEINTRESOURCEW(102), MAKEINTRESOURCEW(10));
        auto data = found ? static_cast<const B *>(LockResource(LoadResource(module, found))) : nullptr;
        size_t at = 0, total = found ? SizeofResource(module, found) : 0;
        int size = 0;
        size_t start = 0;
        for (int s : sizes) {
            if (!size || s <= wanted) {
                size = s;
                start = at + size_t(symbol) * s * s;
            }
            at += size_t(count) * s * s;
        }
        if (!data || at != total)
            return;
        GdiFlush();
        int left = (canvas.width - size) / 2, top = (canvas.height - size) / 2;
        for (int y = 0; y < size; ++y)
            for (int x = 0; x < size; ++x)
                canvas.blend(left + x, top + y, color, data[start + size_t(y) * size + x]);
    }
};
} // namespace ui
