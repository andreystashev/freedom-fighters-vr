#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "ffvr_capture.hpp"
#include "ffvr_ipc.hpp"
#include "ffvr_pixels.hpp"
#include "ffvr_capture_policy.hpp"
#include <algorithm>
#include <cstring>

namespace ffvr::capture {
namespace {
HANDLE mapping = nullptr;
SharedFrame *frame = nullptr;
IDirect3DSurface8 *staging = nullptr;
IDirect3DDevice8 *owner = nullptr;
D3DSURFACE_DESC cached{};
SRWLOCK lock = SRWLOCK_INIT;
DWORD lastTick = 0;
std::uint64_t frameId = 0;
std::uint64_t previousRequest = 0;
Stats statistics;
LONGLONG Counter() {
    LARGE_INTEGER value{};
    QueryPerformanceCounter(&value);
    return value.QuadPart;
}
std::uint64_t Micros(LONGLONG value) {
    static const auto frequency = []() {
        LARGE_INTEGER f{};
        QueryPerformanceFrequency(&f);
        return f.QuadPart;
    }();
    return frequency > 0 ? std::uint64_t(value * 1000000 / frequency) : 0;
}
void ReleaseSurface() {
    if (staging) {
        staging->Release();
        staging = nullptr;
    }
    if (owner) {
        owner->Release();
        owner = nullptr;
    }
    cached = {};
}
} // namespace
void Initialize() {
    wchar_t enabled[8]{};
    if (GetEnvironmentVariableW(L"FFVR_CAPTURE", enabled, 8) != 1 || enabled[0] != L'1')
        return;
    wchar_t name[96]{};
    MappingName(name, 96, GetCurrentProcessId());
    mapping = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, kMappingBytes, name);
    if (!mapping)
        return;
    // A PID-scoped mapping must be new; don't overwrite another publisher.
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        CloseHandle(mapping);
        mapping = nullptr;
        return;
    }
    frame = static_cast<SharedFrame *>(MapViewOfFile(mapping, FILE_MAP_ALL_ACCESS, 0, 0, kMappingBytes));
    if (!frame) {
        CloseHandle(mapping);
        mapping = nullptr;
        return;
    }
    frame->header.magic = kMagic;
    frame->header.version = kVersion;
    frame->header.headerBytes = sizeof(FrameHeader);
    frame->header.mappingBytes = kMappingBytes;
    frame->header.gamePid = GetCurrentProcessId();
}
void Reset() {
    AcquireSRWLockExclusive(&lock);
    ReleaseSurface();
    previousRequest = 0;
    lastTick = 0;
    ReleaseSRWLockExclusive(&lock);
    FFVRNativeCamera::EndFrame();
}
void Present(IDirect3DDevice8 *device) {
    if (!frame || !device || InterlockedCompareExchange(&frame->header.hostReady, 0, 0) != 1)
        return;
    const DWORD tick = GetTickCount();
    if (DWORD(tick - DWORD(InterlockedCompareExchange(&frame->header.hostHeartbeat, 0, 0))) > 2000)
        return;
    AcquireSRWLockExclusive(&lock);
    const auto metadata = FFVRNativeCamera::GetRenderMetadata();
    const bool stereoEye = CanPublishEye(metadata, tick, previousRequest);
    if (!stereoEye && DWORD(tick - lastTick) < 33) {
        ReleaseSRWLockExclusive(&lock);
        return;
    }
    lastTick = tick;
    IDirect3DSurface8 *backbuffer = nullptr;
    HRESULT result = device->GetBackBuffer(0, D3DBACKBUFFER_TYPE_MONO, &backbuffer);
    D3DSURFACE_DESC desc{};
    if (SUCCEEDED(result))
        result = backbuffer->GetDesc(&desc);
    PixelFormat format = PixelFormat::Bgra32;
    if (SUCCEEDED(result)) {
        if (!desc.Width || !desc.Height || desc.Width > 8192 || desc.Height > 8192 ||
            desc.MultiSampleType != D3DMULTISAMPLE_NONE)
            result = D3DERR_INVALIDCALL;
        if (desc.Format == D3DFMT_R5G6B5)
            format = PixelFormat::Rgb565;
        else if (desc.Format == D3DFMT_X1R5G5B5 || desc.Format == D3DFMT_A1R5G5B5)
            format = PixelFormat::Rgb555;
        else if (desc.Format != D3DFMT_X8R8G8B8 && desc.Format != D3DFMT_A8R8G8B8)
            result = E_NOTIMPL;
    }
    if (SUCCEEDED(result) && (!staging || owner != device || cached.Width != desc.Width ||
                              cached.Height != desc.Height || cached.Format != desc.Format)) {
        ReleaseSurface();
        result = device->CreateImageSurface(desc.Width, desc.Height, desc.Format, &staging);
        if (SUCCEEDED(result)) {
            owner = device;
            owner->AddRef();
            cached = desc;
        }
    }
    const auto readbackStart = Counter();
    if (SUCCEEDED(result))
        result = device->CopyRects(backbuffer, nullptr, 0, staging, nullptr);
    if (backbuffer)
        backbuffer->Release();
    D3DLOCKED_RECT pixels{};
    if (SUCCEEDED(result))
        result = staging->LockRect(&pixels, nullptr, D3DLOCK_READONLY);
    statistics.readbackUs += Micros(Counter() - readbackStart);
    if (SUCCEEDED(result)) {
        const auto resizeStart = Counter();
        statistics.width = desc.Width;
        statistics.height = desc.Height;
        statistics.sourceBytes += std::uint64_t(pixels.Pitch) * desc.Height;
        const double scale = std::min({1.0, 1280.0 / desc.Width, 720.0 / desc.Height});
        const unsigned width = stereoEye ? metadata.width : std::max(1u, unsigned(desc.Width * scale));
        const unsigned height = stereoEye ? metadata.height : std::max(1u, unsigned(desc.Height * scale));
        InterlockedIncrement(&frame->header.sequence);
        if (ResizeBgra(pixels.pBits, desc.Width, desc.Height, pixels.Pitch, format, frame->pixels, width,
                       height)) {
            frame->header.width = width;
            frame->header.height = height;
            frame->header.stride = width * 4;
            frame->header.frameTick = tick;
            frame->header.frameId = ++frameId;
            frame->header.eyeIndex = stereoEye ? metadata.eyeIndex : kEyeMono;
            frame->header.pairId = stereoEye ? metadata.pairId : 0;
            frame->header.requestId = stereoEye ? metadata.requestId : 0;
            frame->header.sampleId = stereoEye ? metadata.sampleId : 0;
            frame->header.requestTick = stereoEye ? metadata.requestTick : 0;
            frame->header.captureFlags = stereoEye ? metadata.flags : 0;
            std::memset(frame->header.reserved, 0, sizeof(frame->header.reserved));
            if (stereoEye && (metadata.flags & kCaptureMuzzleReticle))
                std::memcpy(frame->header.reserved, metadata.reticle, sizeof(metadata.reticle));
            frame->header.reserved[4] = desc.Width;
            frame->header.reserved[5] = desc.Height;
            if (stereoEye)
                previousRequest = metadata.requestId;
            InterlockedExchange(&frame->header.hostError, 0);
        }
        MemoryBarrier();
        InterlockedIncrement(&frame->header.sequence);
        staging->UnlockRect();
        statistics.resizeUs += Micros(Counter() - resizeStart);
        ++statistics.frames;
    }
    if (FAILED(result))
        InterlockedExchange(&frame->header.hostError, LONG(result));
    ReleaseSRWLockExclusive(&lock);
}
Stats GetStats() {
    AcquireSRWLockShared(&lock);
    const auto copy = statistics;
    ReleaseSRWLockShared(&lock);
    return copy;
}
void Shutdown() {
    Reset();
    if (frame) {
        UnmapViewOfFile(frame);
        frame = nullptr;
    }
    if (mapping) {
        CloseHandle(mapping);
        mapping = nullptr;
    }
}
} // namespace ffvr::capture
