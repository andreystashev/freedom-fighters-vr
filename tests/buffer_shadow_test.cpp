#include "../src/ffvr_buffer_shadow_math.hpp"
#include <array>
#include <cassert>
#include <cstdio>
#include <limits>
int main() {
    ffvr::buffers::Bytes cache;
    cache.Reset(32);
    std::array<unsigned char, 32> source{}, result{};
    for (unsigned i = 0; i < 32; ++i)
        source[i] = static_cast<unsigned char>(i + 1);
    assert(!cache.Read(0, result.data(), 1));
    assert(cache.Write(4, source.data() + 4, 4));
    assert(!cache.Read(0, result.data(), 8));
    assert(cache.Read(4, result.data() + 4, 4));
    assert(cache.Write(0, source.data(), 4));
    assert(cache.Read(0, result.data(), 8));
    assert(!cache.Read(0, result.data(), 9));
    assert(cache.Write(12, source.data() + 12, 4));
    assert(!cache.Read(0, result.data(), 16));
    assert(cache.Write(8, source.data() + 8, 4));
    assert(cache.Read(0, result.data(), 16));
    assert(!std::memcmp(source.data(), result.data(), 16));
    source[7] = 99;
    assert(cache.Write(7, source.data() + 7, 1));
    assert(cache.Read(0, result.data(), 16) && result[7] == 99);
    assert(!cache.Write(31, source.data(), 2));
    assert(!cache.Read(std::numeric_limits<std::size_t>::max(), result.data(), 2));
    assert(!cache.Write(0, nullptr, 1));
    cache.Discard();
    assert(!cache.Read(0, result.data(), 16));
    assert(cache.Write(20, source.data() + 20, 4));
    assert(cache.Read(20, result.data() + 20, 4));
    assert(!cache.Read(4, result.data(), 4));
    cache.Reset(32);
    assert(!cache.Read(20, result.data(), 4));
    std::printf("Buffer write shadow: coverage, gaps, partial updates, discard, generation reset and bounds "
                "passed (%u-bit)\n",
                unsigned(sizeof(void *) * 8));
}
