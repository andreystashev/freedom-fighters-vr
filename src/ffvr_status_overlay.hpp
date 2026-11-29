#pragma once
#include <windows.h>
#include <string>
#include <vector>
#include <cstdint>
#include <cstring>
namespace ffvr {
// Draw only on the local mono copy. Native captures and eye acknowledgements
// are never modified, and a status banner cannot fabricate a stereo pair.
inline void StatusOverlay(std::vector<std::uint8_t> &pixels, unsigned width, unsigned height,
                          const wchar_t *text) {
    const unsigned rows = height < 48 ? height : 48;
    if (!width || !rows || pixels.size() < std::size_t(width) * height * 4)
        return;
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = width;
    info.bmiHeader.biHeight = -LONG(rows);
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    HDC dc = CreateCompatibleDC(nullptr);
    if (!dc)
        return;
    void *data = nullptr;
    HBITMAP bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &data, nullptr, 0);
    if (bitmap && data) {
        const auto old = SelectObject(dc, bitmap);
        HFONT font =
            CreateFontW(-20, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                        CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH, L"Segoe UI");
        const auto oldFont = SelectObject(dc, font ? font : GetStockObject(DEFAULT_GUI_FONT));
        RECT rect{0, 0, LONG(width), LONG(rows)};
        HBRUSH brush = CreateSolidBrush(RGB(12, 18, 24));
        FillRect(dc, &rect, brush);
        DeleteObject(brush);
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, RGB(255, 220, 120));
        rect.left = 12;
        DrawTextW(dc, text, -1, &rect, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        GdiFlush();
        std::memcpy(pixels.data(), data, std::size_t(width) * rows * 4);
        for (std::size_t i = 3; i < std::size_t(width) * rows * 4; i += 4)
            pixels[i] = 255;
        SelectObject(dc, oldFont);
        if (font)
            DeleteObject(font);
        SelectObject(dc, old);
    }
    if (bitmap)
        DeleteObject(bitmap);
    DeleteDC(dc);
}
} // namespace ffvr
