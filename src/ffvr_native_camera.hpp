#pragma once
#include <cstdint>
namespace FFVRNativeCamera {
using Logger = void (*)(const char *event, const char *detail, long code);
struct RenderMetadata {
    std::uint32_t eyeIndex = 2, flags = 0;
    std::uint64_t pairId = 0, requestId = 0, sampleId = 0;
    std::uint32_t requestTick = 0, width = 0, height = 0;
    float reticle[2]{};
};
struct Stats {
    std::uint64_t observed = 0, applied = 0, rejected = 0, tracked = 0;
    std::uint64_t projections = 0, visibility = 0, aim = 0, projectionRejected = 0;
    std::uint64_t noGameplay = 0, noPlayer = 0, badPose = 0, trackingRejected = 0;
    std::uint32_t source = 0, route = 0, actor = 0;
    float nativePosition[3]{}, eyePosition[3]{};
    bool installed = false, supported = false;
};
// MinHook must already be initialized. Only the fingerprinted GOG build is
// eligible, and writes occur immediately before the native camera setter.
bool Initialize(const wchar_t *iniPath, Logger log);
void Stop();
Stats GetStats();
RenderMetadata GetRenderMetadata();
void EndFrame();
bool OwnsSkinConstants(const void *data, unsigned bytes);
bool SkinDrawCaller(std::uintptr_t caller);
bool SkinView(float *modelToClip, std::uint64_t &request, float *projection = nullptr);
std::uint64_t SkinIdentity();
void SkinPassResult(std::uint64_t draws, std::uint64_t failures);
} // namespace FFVRNativeCamera
