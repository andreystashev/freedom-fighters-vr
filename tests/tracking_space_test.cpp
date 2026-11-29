// Compare independent native-camera and hand-renderer projections. A tracked
// point must land at the same screen coordinate after every calibration/turn.
#include "../src/ffvr_camera_math.hpp"
#include "../src/ffvr_hands_math.hpp"
#include <array>
#include <cstdio>
#include <cstdlib>
namespace c = ffvr::camera;
namespace h = ffvr::hands;
static unsigned checks = 0;
static void Check(bool okay) {
    ++checks;
    if (!okay) {
        std::fprintf(stderr, "tracking space check %u failed\n", checks);
        std::exit(1);
    }
}
static c::Quat Axis(float x, float y, float z, float a) {
    const float s = std::sin(a / 2);
    return {x * s, y * s, z * s, std::cos(a / 2)};
}
int main() {
    const float angles[4] = {-.82f, .66f, .79f, -.72f};
    c::Lens lens;
    Check(c::Tangents(angles, lens));
    float native[16]{};
    native[0] = native[5] = 1;
    native[10] = 1.001f;
    native[11] = 1;
    native[14] = -.1001f;
    float projection[16];
    Check(c::EyeProjection(native, lens, projection));
    for (unsigned scenario = 0; scenario < 4; ++scenario) {
        const auto calibration = c::Multiply(Axis(0, 1, 0, .41f * scenario), Axis(1, 0, 0, -.13f * scenario));
        const c::Vec3 recenter{.2f * scenario, 1.6f, -.1f * scenario};
        const auto turn = Axis(0, 1, 0, -.52f * scenario);
        const auto localToReference = c::Multiply(turn, c::Conjugate(calibration));
        c::Pose base;
        Check(c::ApplyTracking(
            {}, c::Multiply(Axis(0, 1, 0, .25f * scenario), Axis(0, 0, 1, .04f * scenario)), {}, 100, base));
        base.position = {1000, -200, 750};
        for (unsigned side = 0; side < 2; ++side) {
            c::Vec3 eyePosition =
                c::Add(recenter, c::Rotate(calibration, {side ? .032f : -.032f, .04f, -.08f}));
            auto eyeOrientation = c::Multiply(
                calibration, c::Multiply(Axis(1, 0, 0, .17f), Axis(0, 0, 1, side ? .025f : -.025f)));
            c::Pose camera;
            Check(c::ApplyTracking(base, c::Multiply(localToReference, eyeOrientation),
                                   c::Rotate(localToReference, c::Sub(eyePosition, recenter)), 100, camera));
            h::Eye handEye{{{eyePosition.x, eyePosition.y, eyePosition.z},
                            {eyeOrientation.x, eyeOrientation.y, eyeOrientation.z, eyeOrientation.w}},
                           angles[0],
                           angles[1],
                           angles[2],
                           angles[3]};
            for (const c::Vec3 offset :
                 std::array<c::Vec3, 3>{{{-.2f, -.15f, -.5f}, {.25f, -.1f, -.7f}, {.02f, .08f, -1.2f}}}) {
                const auto point = c::Add(eyePosition, c::Rotate(eyeOrientation, offset));
                const auto world = c::Add(
                    base.position,
                    c::Scale(c::MapTracking(base, c::Rotate(localToReference, c::Sub(point, recenter))),
                             100));
                const auto relative = c::Sub(world, camera.position);
                const float x = c::Dot(relative, camera.right), y = c::Dot(relative, camera.up),
                            z = c::Dot(relative, camera.forward);
                const float nativeX = (projection[0] * x + projection[8] * z) / z;
                const float nativeY = (projection[5] * y + projection[9] * z) / z;
                h::Vertex vertex;
                Check(h::Project({point.x, point.y, point.z}, handEye, {}, vertex));
                Check(std::fabs(nativeX - vertex.x / vertex.w) < .0001f &&
                      std::fabs(nativeY - vertex.y / vertex.w) < .0001f);
            }
        }
    }
    std::printf("Shared native/hand tracking space: %u checks passed\n", checks);
}
