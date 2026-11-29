#include "../src/ffvr_camera_math.hpp"
#include <cassert>
#include <cstdio>
#include <limits>
using namespace ffvr::camera;
static bool Near(float a, float b) { return std::fabs(a - b) < .001f; }
int main() {
    Pose view, player, out;
    view.position = {0, 100, -400};
    player.position = {10, 0, 20};
    assert(FirstPerson(view, player, 165, out));
    assert(Near(out.position.x, 10) && Near(out.position.y, 165) && Near(out.position.z, 20));
    assert(Near(out.forward.z, 1));
    const Pose saved = out;
    assert(!FirstPerson(view, player, std::numeric_limits<float>::quiet_NaN(), out));
    assert(Near(out.position.y, saved.position.y));
    player.position = {5000, 0, 0};
    assert(!FirstPerson(view, player, 165, out));
    player = Pose{};
    player.up = {0, 0, 0};
    assert(!FirstPerson(view, player, 165, out));
    assert(ApplyTracking(view, {}, {.1f, .2f, -.3f}, 100, out));
    assert(Near(out.position.x, 10) && Near(out.position.y, 120) && Near(out.position.z, -370));
    const float s = std::sqrt(.5f);
    assert(ApplyTracking(view, {0, s, 0, s}, {}, 100, out));
    assert(Near(out.forward.x, -1) && Near(out.forward.z, 0));
    assert(ApplyTracking(view, {0, -s, 0, s}, {}, 100, out));
    assert(Near(out.forward.x, 1) && Near(out.forward.z, 0));
    assert(!ApplyTracking(view, {0, 0, 0, 0}, {}, 100, out));
    assert(!ApplyTracking(view, {}, {0, 0, 5}, 100, out));
    Quat q;
    assert(Normalize({0, s, 0, s}, q));
    const Quat relative = Multiply(Conjugate(q), q);
    assert(ApplyTracking(view, relative, {}, 100, out) && Near(out.forward.z, 1));
    float yaw = 0, pitch = 0;
    assert(NativeAim(Pose{}, {}, yaw, pitch));
    assert(Near(yaw, 1.57079632679f) && Near(pitch, 0));
    assert(NativeAim(Pose{}, {0, -s, 0, s}, yaw, pitch));
    assert(Near(yaw, 0) && Near(pitch, 0));
    // Native helper's inverse formula must recover an arbitrary world ray.
    const float requestedYaw = -2.4f, requestedPitch = .45f;
    Pose reference;
    reference.forward = {std::cos(requestedYaw) * std::cos(requestedPitch), std::sin(requestedPitch),
                         std::sin(requestedYaw) * std::cos(requestedPitch)};
    reference.right = {std::sin(requestedYaw), 0, -std::cos(requestedYaw)};
    reference.up = Cross(reference.forward, reference.right);
    assert(NativeAim(reference, {}, yaw, pitch));
    assert(Near(yaw, requestedYaw) && Near(pitch, requestedPitch));
    float angles[4] = {-.9f, .7f, 1.0f, -.8f};
    Lens lens;
    assert(Tangents(angles, lens));
    float native[16]{};
    native[0] = 1;
    native[5] = 1.5f;
    native[10] = 1.0001f;
    native[11] = 1;
    native[14] = -5.0005f;
    float projection[16]{};
    assert(EyeProjection(native, lens, projection));
    assert(Near(lens.left * projection[0] + projection[8], -1));
    assert(Near(lens.right * projection[0] + projection[8], 1));
    assert(Near(lens.down * projection[5] + projection[9], -1));
    assert(Near(lens.up * projection[5] + projection[9], 1));
    assert(projection[10] == native[10] && projection[14] == native[14]);
    float fov = 0, scale = 0;
    assert(Visibility(lens, 1280, 720, 1, fov, scale));
    const float horizontal = std::tan(fov * .5f), vertical = horizontal * (720.f / 1280) * scale;
    assert(horizontal >= -lens.left && horizontal >= lens.right && vertical >= -lens.down &&
           vertical >= lens.up);
    native[11] = 0;
    assert(!EyeProjection(native, lens, projection));
    angles[0] = 1.6f;
    assert(!Tangents(angles, lens));
    std::puts("FFVR native camera math tests passed");
}
