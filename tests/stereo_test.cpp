#include "../src/ffvr_stereo.hpp"
#include <cstdio>
namespace {
unsigned checks = 0;
bool Check(bool value, const char *name) {
    ++checks;
    if (!value)
        std::printf("FAIL %s\n", name);
    return value;
}
ffvr::FrameHeader Frame(const ffvr::StereoRequests &request, unsigned tick, unsigned frame) {
    ffvr::FrameHeader out{};
    out.width = request.width;
    out.height = request.height;
    out.stride = out.width * 4;
    out.eyeIndex = request.eye;
    out.pairId = request.pairId;
    out.requestId = request.requestId;
    out.sampleId = request.sampleId;
    out.requestTick = request.requestTick;
    out.captureFlags = ffvr::kCaptureCameraApplied | ffvr::kCaptureProjectionApplied;
    out.frameTick = tick;
    out.frameId = frame;
    return out;
}
} // namespace
int main() {
    using S = ffvr::StereoRequests;
    using R = S::Result;
    S request;
    request.width = 64;
    request.height = 36;
    std::array<ffvr::EyeView, 2> views{};
    views[0].pose.position[0] = -.032f;
    views[1].pose.position[0] = .032f;
    for (auto &view : views) {
        view.pose.orientation[3] = 1;
        view.fov[0] = -.8f;
        view.fov[1] = .8f;
        view.fov[2] = .8f;
        view.fov[3] = -.8f;
    }
    bool good = Check(request.Accept(Frame(request, 100, 1), 100) == R::Rejected, "inactive rejects");
    request.Begin(views, 1234567890123, 9, 100, .7f);
    good &= Check(request.active && request.eye == ffvr::kEyeLeft && request.pairId == 1 &&
                      request.requestId == 1,
                  "left request start");
    good &= Check(request.views[0].pose.position[0] == -.032f && request.predictedTime == 1234567890123 &&
                      request.turnYaw == .7f,
                  "frozen source pair");
    auto valid = Frame(request, 110, 10);
    auto reject = [&](ffvr::FrameHeader frame, const char *name) {
        good &= Check(request.Accept(frame, 110) == R::Rejected, name);
    };
    auto bad = valid;
    bad.pairId++;
    reject(bad, "different pair");
    bad = valid;
    bad.requestId++;
    reject(bad, "different request");
    bad = valid;
    bad.sampleId++;
    reject(bad, "different source sample");
    bad = valid;
    bad.eyeIndex = 1;
    reject(bad, "right before left");
    bad = valid;
    bad.captureFlags = ffvr::kCaptureCameraApplied;
    reject(bad, "missing projection");
    bad = valid;
    bad.captureFlags = ffvr::kCaptureProjectionApplied;
    reject(bad, "missing camera");
    bad = valid;
    bad.requestTick++;
    reject(bad, "different request tick");
    bad = valid;
    bad.frameTick = 99;
    reject(bad, "capture precedes request");
    bad = valid;
    bad.frameTick = 111;
    reject(bad, "capture from future");
    bad = valid;
    bad.width++;
    bad.stride = bad.width * 4;
    reject(bad, "wrong requested width");
    bad = valid;
    bad.height++;
    reject(bad, "wrong requested height");
    bad = valid;
    bad.stride--;
    reject(bad, "bad stride");
    bad = valid;
    bad.frameId = 0;
    reject(bad, "empty frame");
    good &= Check(request.Accept(valid, 110) == R::LeftAccepted, "left accepted");
    good &= Check(request.eye == ffvr::kEyeRight && request.requestId == 2 && request.requestTick == 110,
                  "right request advanced");
    good &= Check(request.Accept(valid, 111) == R::Rejected, "late duplicate left rejected");
    auto right = Frame(request, 120, 11);
    bad = right;
    bad.frameId = 10;
    good &= Check(request.Accept(bad, 120) == R::Rejected, "same game frame rejected");
    bad = right;
    bad.frameTick = 211;
    good &= Check(request.Accept(bad, 211) == R::Rejected, "inter-eye temporal mismatch rejected");
    good &=
        Check(request.Accept(right, 120) == R::PairCompleted && !request.active, "complete coherent pair");
    good &= Check(request.lastEyeDeltaMs == 10 && request.lastPairAgeMs == 20, "temporal metrics");
    good &= Check(request.Accept(right, 121) == R::Rejected, "completed pair not reused");
    request.Begin(views, 1234567890124, 10, 200);
    good &= Check(request.pairId == 2 && request.requestId == 3, "monotonic pair and requests");
    good &= Check(!request.Expired(350) && request.Expired(351), "bounded pair deadline");
    good &= Check(request.Accept(Frame(request, 351, 12), 351) == R::Rejected, "expired pair rejected");
    request.Cancel();
    good &= Check(!request.active && request.Accept(Frame(request, 200, 12), 200) == R::Rejected,
                  "context loss cancels request");
    request.Begin(views, 1234567890125, 11, 0xfffffff0u);
    good &= Check(request.Accept(Frame(request, 0xfffffff8u, 20), 0xfffffff8u) == R::LeftAccepted,
                  "tick wrap left");
    good &=
        Check(request.Accept(Frame(request, 4, 21), 4) == R::PairCompleted && request.lastEyeDeltaMs == 12,
              "tick wrap right");
    auto invalid = views;
    invalid[0].pose.orientation[3] = 0;
    good &= Check(!request.Begin(invalid, 1, 1, 0), "zero source quaternion rejected");
    invalid = views;
    invalid[1].pose = invalid[0].pose;
    good &= Check(!request.Begin(invalid, 1, 1, 0), "same physical eye rejected");
    invalid = views;
    invalid[1].fov[0] = invalid[1].fov[1];
    good &= Check(!request.Begin(invalid, 1, 1, 0), "degenerate source FOV rejected");
    invalid = views;
    invalid[0].fov[2] = NAN;
    good &= Check(!request.Begin(invalid, 1, 1, 0), "NaN source FOV rejected");
    good &= Check(!request.Begin(views, 0, 1, 0) && !request.Begin(views, 1, 0, 0),
                  "missing source timestamp/sample rejected");
    std::printf("Stereo request handshake: %u checks %s\n", checks, good ? "passed" : "FAILED");
    return good ? 0 : 1;
}
