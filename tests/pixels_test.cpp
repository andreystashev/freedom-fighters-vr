#include "../src/ffvr_pixels.hpp"
#include <cassert>
#include <cstdio>
int main() {
    const std::uint8_t padded[] = {1, 2, 3, 0, 4,  5,  6,  0, 99, 99, 99, 99,
                                   7, 8, 9, 0, 10, 11, 12, 0, 99, 99, 99, 99};
    std::uint8_t out[16]{};
    assert(ffvr::ResizeBgra(padded, 2, 2, 12, ffvr::PixelFormat::Bgra32, out, 2, 2));
    assert(out[0] == 1 && out[4] == 4 && out[8] == 7 && out[12] == 10 && out[3] == 255 && out[15] == 255);
    assert(ffvr::ResizeBgra(padded, 2, 2, 12, ffvr::PixelFormat::Bgra32, out, 1, 1) && out[0] == 1);
    const std::uint16_t colors565[] = {0xf800, 0x07e0, 0x001f, 0xffff};
    assert(ffvr::ResizeBgra(colors565, 2, 2, 4, ffvr::PixelFormat::Rgb565, out, 2, 2));
    assert(out[2] == 255 && out[5] == 255 && out[8] == 255 && out[12] == 255 && out[13] == 255 &&
           out[14] == 255);
    const std::uint16_t colors555[] = {0x7c00, 0x03e0, 0x001f, 0x7fff};
    assert(ffvr::ResizeBgra(colors555, 2, 2, 4, ffvr::PixelFormat::Rgb555, out, 2, 2));
    assert(out[2] == 255 && out[5] == 255 && out[8] == 255 && out[12] == 255);
    assert(!ffvr::ResizeBgra(padded, 2, 2, 1, ffvr::PixelFormat::Bgra32, out, 2, 2));
    std::uint8_t enlarged[28]{};
    enlarged[24] = 123;
    assert(ffvr::ResizeBgra(padded, 2, 2, 12, ffvr::PixelFormat::Bgra32, enlarged, 3, 2));
    assert(enlarged[0] == 1 && enlarged[4] == 1 && enlarged[8] == 4 && enlarged[12] == 7 &&
           enlarged[20] == 10 && enlarged[24] == 123);
    assert(!ffvr::ResizeBgra(padded, 2, 2, 12, ffvr::PixelFormat::Bgra32, out, 8193, 2));
    assert(!ffvr::ResizeBgra(nullptr, 2, 2, 12, ffvr::PixelFormat::Bgra32, out, 2, 2));
    std::puts("pixel format, padded pitch, alpha, downsample, upsample and bounds checks passed");
}
