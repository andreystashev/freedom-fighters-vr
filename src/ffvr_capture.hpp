#pragma once
#include <windows.h>
#include <d3d8.h>
#include <cstdint>
namespace ffvr::capture {
struct Stats {
    std::uint64_t frames = 0, readbackUs = 0, resizeUs = 0, sourceBytes = 0;
    unsigned width = 0, height = 0;
};
Stats GetStats();
// Invoked on the game's rendering thread. No camera or render state writes.
void Initialize();
void Present(IDirect3DDevice8 *device);
void Reset();
void Shutdown();
} // namespace ffvr::capture
