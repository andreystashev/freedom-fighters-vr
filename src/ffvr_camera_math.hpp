#pragma once
#include <cmath>
#include <algorithm>

// Freedom.exe GOG's native getter (RVA 0xDB2E0) returns forward/up/right rows.
// Its identity is F=(0,0,1), U=(0,1,0), R=(1,0,0), not an XYZ rotation matrix.
namespace ffvr::camera {
struct Vec3 {
    float x = 0, y = 0, z = 0;
};
struct Quat {
    float x = 0, y = 0, z = 0, w = 1;
};
struct Pose {
    Vec3 forward{0, 0, 1}, up{0, 1, 0}, right{1, 0, 0}, position{};
};
inline Vec3 Add(Vec3 a, Vec3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline Vec3 Sub(Vec3 a, Vec3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline Vec3 Scale(Vec3 a, float s) { return {a.x * s, a.y * s, a.z * s}; }
inline float Dot(Vec3 a, Vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline Vec3 Cross(Vec3 a, Vec3 b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
inline bool Finite(Vec3 a) { return std::isfinite(a.x) && std::isfinite(a.y) && std::isfinite(a.z); }
inline bool Valid(const Pose &p) {
    return Finite(p.position) && Finite(p.forward) && Finite(p.up) && Finite(p.right) &&
           std::fabs(Dot(p.forward, p.forward) - 1) < .05f && std::fabs(Dot(p.up, p.up) - 1) < .05f &&
           std::fabs(Dot(p.right, p.right) - 1) < .05f && std::fabs(Dot(p.forward, p.up)) < .05f &&
           std::fabs(Dot(p.forward, p.right)) < .05f && std::fabs(Dot(p.right, p.up)) < .05f &&
           Dot(Cross(p.up, p.forward), p.right) > .9f;
}
inline bool Normalize(Quat q, Quat &out) {
    const float n = q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w;
    if (!std::isfinite(n) || n < .25f || n > 4)
        return false;
    const float k = 1 / std::sqrt(n);
    out = {q.x * k, q.y * k, q.z * k, q.w * k};
    return true;
}
inline Quat Conjugate(Quat q) { return {-q.x, -q.y, -q.z, q.w}; }
inline Quat Multiply(Quat a, Quat b) {
    return {a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y, a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
            a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w, a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z};
}
inline Vec3 Rotate(Quat q, Vec3 v) {
    const Vec3 c = Scale(Cross({q.x, q.y, q.z}, v), 2);
    return Add(v, Add(Scale(c, q.w), Cross({q.x, q.y, q.z}, c)));
}
inline Vec3 MapTracking(const Pose &p, Vec3 v) {
    return Add(Add(Scale(p.right, v.x), Scale(p.up, v.y)), Scale(p.forward, -v.z));
}
inline bool FirstPerson(const Pose &view, const Pose &player, float eyeHeight, Pose &out) {
    if (!Valid(view) || !Valid(player) || !std::isfinite(eyeHeight) || eyeHeight < 0 || eyeHeight > 250)
        return false;
    Pose p = view;
    p.position = Add(player.position, Scale(player.up, eyeHeight));
    // Reject unrelated actors and corrupt native pointers before a camera write.
    const Vec3 delta = Sub(p.position, view.position);
    if (Dot(delta, delta) > 2000.f * 2000.f)
        return false;
    out = p;
    return true;
}
inline bool ApplyTracking(const Pose &view, Quat orientation, Vec3 displacement, float units, Pose &out) {
    Quat q;
    if (!Valid(view) || !Normalize(orientation, q) || !Finite(displacement) ||
        Dot(displacement, displacement) > 9 || !std::isfinite(units) || units < 1 || units > 1000)
        return false;
    Pose p = view;
    p.forward = MapTracking(view, Rotate(q, {0, 0, -1}));
    p.up = MapTracking(view, Rotate(q, {0, 1, 0}));
    p.right = MapTracking(view, Rotate(q, {1, 0, 0}));
    p.position = Add(view.position, Scale(MapTracking(view, displacement), units));
    if (!Valid(p))
        return false;
    out = p;
    return true;
}
struct Lens {
    float left = 0, right = 0, up = 0, down = 0;
};
inline bool Tangents(const float *angles, Lens &out) {
    if (!angles)
        return false;
    for (unsigned i = 0; i < 4; ++i)
        if (!std::isfinite(angles[i]) || std::fabs(angles[i]) >= 1.55f)
            return false;
    Lens p{std::tan(angles[0]), std::tan(angles[1]), std::tan(angles[2]), std::tan(angles[3])};
    if (p.left >= -.01f || p.right <= .01f || p.up <= .01f || p.down >= -.01f)
        return false;
    out = p;
    return true;
}
// Preserve the native depth mapping. The two skew signs are verified by
// projecting each eye's asymmetric boundary rays to NDC +/-1 in tests.
inline bool EyeProjection(const float *native, const Lens &f, float *out) {
    if (!native || !out || f.left >= f.right || f.down >= f.up)
        return false;
    for (unsigned i = 0; i < 16; ++i)
        if (!std::isfinite(native[i]))
            return false;
    if (std::fabs(native[11] - 1) > .0001f || std::fabs(native[15]) > .0001f || native[0] <= 0 ||
        native[5] <= 0 || native[10] < 1 || native[14] >= 0)
        return false;
    float m[16]{};
    m[0] = 2 / (f.right - f.left);
    m[5] = 2 / (f.up - f.down);
    m[8] = -(f.right + f.left) / (f.right - f.left);
    m[9] = -(f.up + f.down) / (f.up - f.down);
    m[10] = native[10];
    m[11] = native[11];
    m[14] = native[14];
    for (float value : m)
        if (!std::isfinite(value))
            return false;
    for (unsigned i = 0; i < 16; ++i)
        out[i] = m[i];
    return true;
}
inline bool Visibility(const Lens &f, int width, int height, float viewportRatio, float &fov, float &scale) {
    if (width <= 0 || height <= 0 || !std::isfinite(viewportRatio) || viewportRatio <= 0)
        return false;
    const float horizontal = std::max(-f.left, f.right) * 1.05f;
    const float vertical = std::max(-f.down, f.up) * 1.05f;
    if (!std::isfinite(horizontal) || !std::isfinite(vertical) || horizontal <= 0 || vertical <= 0)
        return false;
    fov = 2 * std::atan(horizontal);
    scale = (vertical / horizontal) * (static_cast<float>(width) / height) / viewportRatio;
    return std::isfinite(scale) && scale > 0;
}
inline bool NativeAim(const Pose &reference, Quat trackingDirection, float &yaw, float &pitch) {
    Quat q;
    if (!Valid(reference) || !Normalize(trackingDirection, q))
        return false;
    const Vec3 f = MapTracking(reference, Rotate(q, {0, 0, -1}));
    if (!Finite(f) || Dot(f, f) < .9f)
        return false;
    // Freedom.exe+1CF8EB constructs (cos(yaw)*cos(pitch),sin(pitch),
    // sin(yaw)*cos(pitch)) for the actual ZCamHelper look direction.
    yaw = std::atan2(f.z, f.x);
    pitch = std::asin(std::clamp(f.y, -1.f, 1.f));
    return std::isfinite(yaw) && std::isfinite(pitch);
}
} // namespace ffvr::camera
