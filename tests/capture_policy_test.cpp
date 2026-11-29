#include "../src/ffvr_capture_policy.hpp"
#include <cstdio>
#include <cstdlib>
static unsigned checks = 0;
static void Check(bool value) {
    ++checks;
    if (!value) {
        std::fprintf(stderr, "capture policy check %u failed\n", checks);
        std::exit(1);
    }
}
int main() {
    FFVRNativeCamera::RenderMetadata valid;
    valid.eyeIndex = ffvr::kEyeLeft;
    valid.flags = ffvr::kCaptureCameraApplied | ffvr::kCaptureProjectionApplied;
    valid.pairId = 5;
    valid.requestId = 9;
    valid.sampleId = 7;
    valid.requestTick = 1000;
    valid.width = 1280;
    valid.height = 1080;
    Check(ffvr::capture::CanPublishEye(valid, 1000, 0));
    Check(ffvr::capture::CanPublishEye(valid, 1150, 0));
    Check(!ffvr::capture::CanPublishEye(valid, 1151, 0));
    Check(!ffvr::capture::CanPublishEye(valid, 999, 0));
    Check(!ffvr::capture::CanPublishEye(valid, 1000, 9));
    for (unsigned flags = 0; flags < 3; ++flags) {
        auto m = valid;
        m.flags = flags;
        Check(!ffvr::capture::CanPublishEye(m, 1000, 0));
    }
    auto m = valid;
    m.eyeIndex = ffvr::kEyeRight;
    Check(ffvr::capture::CanPublishEye(m, 1000, 0));
    m.eyeIndex = ffvr::kEyeMono;
    Check(!ffvr::capture::CanPublishEye(m, 1000, 0));
    m.eyeIndex = 0xffffffff;
    Check(!ffvr::capture::CanPublishEye(m, 1000, 0));
    m = valid;
    m.pairId = 0;
    Check(!ffvr::capture::CanPublishEye(m, 1000, 0));
    m = valid;
    m.sampleId = 0;
    Check(!ffvr::capture::CanPublishEye(m, 1000, 0));
    m = valid;
    m.requestId = 0;
    Check(!ffvr::capture::CanPublishEye(m, 1000, 0));
    m = valid;
    m.width = 0;
    Check(!ffvr::capture::CanPublishEye(m, 1000, 0));
    m = valid;
    m.height = 0;
    Check(!ffvr::capture::CanPublishEye(m, 1000, 0));
    m = valid;
    m.width = ffvr::kMaxWidth + 1;
    Check(!ffvr::capture::CanPublishEye(m, 1000, 0));
    m = valid;
    m.height = ffvr::kMaxHeight + 1;
    Check(!ffvr::capture::CanPublishEye(m, 1000, 0));
    m = valid;
    m.width = ffvr::kMaxWidth;
    m.height = ffvr::kMaxHeight;
    Check(ffvr::capture::CanPublishEye(m, 1000, 0));
    m = valid;
    m.requestTick = 0xfffffff0;
    Check(ffvr::capture::CanPublishEye(m, 20, 0));
    Check(!ffvr::capture::CanPublishEye(m, 135, 0));
    std::printf("capture policy: %u checks passed\n", checks);
}
