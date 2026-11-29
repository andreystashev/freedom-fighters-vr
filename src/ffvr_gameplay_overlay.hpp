#pragma once
#include <windows.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>
#include "ffvr_ipc.hpp"
namespace ffvr::overlay {
inline void Pixel(std::vector<std::uint8_t> &image, unsigned width, unsigned height, int x, int y,
                  std::uint32_t rgb) {
    if (x < 0 || y < 0 || unsigned(x) >= width || unsigned(y) >= height)
        return;
    auto *out = image.data() + (std::size_t(y) * width + x) * 4;
    out[0] = std::uint8_t(rgb);
    out[1] = std::uint8_t(rgb >> 8);
    out[2] = std::uint8_t(rgb >> 16);
    out[3] = 255;
}
inline void Line(std::vector<std::uint8_t> &image, unsigned width, unsigned height, int x0, int y0, int x1,
                 int y1, std::uint32_t color) {
    const int dx = std::abs(x1 - x0), sx = x0 < x1 ? 1 : -1, dy = -std::abs(y1 - y0), sy = y0 < y1 ? 1 : -1;
    int error = dx + dy;
    for (unsigned steps = 0; steps < width + height + 1; ++steps) {
        Pixel(image, width, height, x0, y0, color);
        if (x0 == x1 && y0 == y1)
            break;
        const int twice = error * 2;
        if (twice >= dy) {
            error += dy;
            x0 += sx;
        }
        if (twice <= dx) {
            error += dx;
            y0 += sy;
        }
    }
}
inline const std::vector<std::uint8_t> &WheelHelp() {
    static const auto pixels = []() {
        constexpr int width = 640, height = 56;
        std::vector<std::uint8_t> data(width * height * 4);
        BITMAPINFO info{};
        info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        info.bmiHeader.biWidth = width;
        info.bmiHeader.biHeight = -height;
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        HDC dc = CreateCompatibleDC(nullptr);
        void *bits = nullptr;
        HBITMAP bitmap = dc ? CreateDIBSection(dc, &info, DIB_RGB_COLORS, &bits, nullptr, 0) : nullptr;
        if (bitmap && bits) {
            auto old = SelectObject(dc, bitmap);
            HFONT font = CreateFontW(-21, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET, 0, 0,
                                     ANTIALIASED_QUALITY, 0, L"Segoe UI");
            auto oldFont = SelectObject(dc, font ? font : GetStockObject(DEFAULT_GUI_FONT));
            RECT rect{0, 0, width, height};
            HBRUSH background = CreateSolidBrush(RGB(12, 20, 28));
            FillRect(dc, &rect, background);
            DeleteObject(background);
            SetBkMode(dc, TRANSPARENT);
            SetTextColor(dc, RGB(255, 222, 108));
            DrawTextW(dc, L"Right stick: select weapon\nRelease right grip: equip", -1, &rect, DT_CENTER);
            GdiFlush();
            std::memcpy(data.data(), bits, data.size());
            SelectObject(dc, oldFont);
            if (font)
                DeleteObject(font);
            SelectObject(dc, old);
        }
        if (bitmap)
            DeleteObject(bitmap);
        if (dc)
            DeleteDC(dc);
        return data;
    }();
    return pixels;
}
inline void Draw(std::vector<std::uint8_t> &image, unsigned width, unsigned height, const FrameHeader &frame,
                 bool inventory, float stickX, float stickY) {
    if (!ValidDimensions(width, height, width * 4) || image.size() < std::size_t(width) * height * 4)
        return;
    if (inventory && std::isfinite(stickX) && std::isfinite(stickY)) {
        const int cx = int(width / 2), cy = int(height / 2), radius = int(std::min(width, height) * .32f);
        const int x = cx + int(std::clamp(stickX, -1.f, 1.f) * radius),
                  y = cy - int(std::clamp(stickY, -1.f, 1.f) * radius);
        Line(image, width, height, cx, cy, x, y, 0xffdd66);
        for (int dy = -7; dy <= 7; ++dy)
            for (int dx = -7; dx <= 7; ++dx) {
                const int r = dx * dx + dy * dy;
                if (r >= 25 && r <= 49)
                    Pixel(image, width, height, x + dx, y + dy, 0xffdd66);
            }
        const auto &label = WheelHelp();
        const unsigned labelWidth = std::min(width > 32 ? width - 32 : width, 640u);
        const int left = int((width - labelWidth) / 2), top = int(height * .83f);
        for (unsigned row = 0; row < 56 && top + int(row) < int(height); ++row)
            for (unsigned col = 0; col < labelWidth; ++col) {
                const unsigned sourceX = col * 640 / labelWidth;
                const auto at = (row * 640 + sourceX) * 4;
                Pixel(image, width, height, left + int(col), top + int(row),
                      (std::uint32_t(label[at + 2]) << 16) | (std::uint32_t(label[at + 1]) << 8) | label[at]);
            }
        return;
    }
    if (!(frame.captureFlags & kCaptureMuzzleReticle))
        return;
    float uv[2]{};
    std::memcpy(uv, frame.reserved, sizeof(uv));
    if (!std::isfinite(uv[0]) || !std::isfinite(uv[1]) || uv[0] <= 0 || uv[0] >= 1 || uv[1] <= 0 ||
        uv[1] >= 1)
        return;
    const int x = int(uv[0] * width), y = int(uv[1] * height);
    for (int dy = -5; dy <= 5; ++dy)
        for (int dx = -5; dx <= 5; ++dx) {
            const int r = dx * dx + dy * dy;
            if (r >= 9 && r <= 25)
                Pixel(image, width, height, x + dx, y + dy, r <= 16 ? 0x61eaff : 0x102027);
        }
}
} // namespace ffvr::overlay
