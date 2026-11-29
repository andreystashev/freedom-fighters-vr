#include "../src/ffvr_gameplay_overlay.hpp"
#include <cassert>
#include <cstdio>
static void Save(const char *path, const std::vector<std::uint8_t> &pixels) {
    BITMAPFILEHEADER file{};
    file.bfType = 0x4d42;
    file.bfOffBits = sizeof(file) + sizeof(BITMAPINFOHEADER);
    file.bfSize = file.bfOffBits + DWORD(pixels.size());
    BITMAPINFOHEADER info{};
    info.biSize = sizeof(info);
    info.biWidth = 960;
    info.biHeight = -540;
    info.biPlanes = 1;
    info.biBitCount = 32;
    auto *out = std::fopen(path, "wb");
    assert(out);
    assert(std::fwrite(&file, sizeof(file), 1, out) == 1);
    assert(std::fwrite(&info, sizeof(info), 1, out) == 1);
    assert(std::fwrite(pixels.data(), pixels.size(), 1, out) == 1);
    std::fclose(out);
}
int main() {
    constexpr unsigned width = 960, height = 540;
    std::vector<std::uint8_t> image(width * height * 4, 0);
    ffvr::FrameHeader frame{};
    float uv[]{.7f, .4f};
    std::memcpy(frame.reserved, uv, sizeof(uv));
    frame.captureFlags = ffvr::kCaptureMuzzleReticle;
    ffvr::overlay::Draw(image, width, height, frame, false, 0, 0);
    assert(image[(216 * width + 675) * 4 + 3] == 255);
    assert(image[(270 * width + 480) * 4 + 3] == 0); // Controller ray is off head-centre.
    CreateDirectoryW(L"reports", nullptr);
    Save("reports/overlay-muzzle.bmp", image);
    std::fill(image.begin(), image.end(), 0);
    ffvr::overlay::Draw(image, width, height, frame, true, .8f, .6f);
    assert(image[(167 * width + 617) * 4 + 3] == 255); // Selected upper-right sector is visible.
    unsigned letters = 0;
    for (unsigned y = 448; y < 504; ++y)
        for (unsigned x = 160; x < 800; ++x) {
            const auto at = (y * width + x) * 4;
            if (image[at + 2] > 100)
                ++letters;
        }
    assert(letters > 300);
    assert(image[(216 * width + 675) * 4 + 3] == 0); // Wheel replaces the muzzle marker.
    Save("reports/overlay-inventory.bmp", image);
    std::fill(image.begin(), image.end(), 0);
    uv[0] = NAN;
    std::memcpy(frame.reserved, uv, sizeof(uv));
    ffvr::overlay::Draw(image, width, height, frame, false, 0, 0);
    assert(std::all_of(image.begin(), image.end(), [](auto byte) { return byte == 0; }));
    std::puts("off-centre muzzle marker, wheel selection/help, invalid projection checks passed");
}
