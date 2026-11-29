#pragma once
#include "ffvr_camera_math.hpp"
#include <array>
#include <cstdint>
#include <cstring>
namespace ffvr::character {
using namespace camera;
constexpr unsigned MaxBones = 96;
using Bone = Pose;
static_assert(sizeof(Bone) == 48);
// Bind-relative attachment orientation. This is the native 6471E0..647229
// conversion (reverse transpose, multiply, reverse transpose), not the skin
// palette's translation matrix and not a raw cumulative wrist orientation.
inline bool AttachmentBasis(const Bone &bone, const float *inverse, float *output) {
    if (!inverse || !output || !Valid(bone))
        return false;
    const auto *pose = reinterpret_cast<const float *>(&bone);
    float work[9]{}, product[9]{};
    constexpr unsigned transpose[9] = {8, 5, 2, 7, 4, 1, 6, 3, 0};
    for (unsigned i = 0; i < 9; ++i) {
        if (!std::isfinite(inverse[i]))
            return false;
        work[i] = pose[transpose[i]];
    }
    for (unsigned row = 0; row < 3; ++row)
        for (unsigned col = 0; col < 3; ++col)
            product[row * 3 + col] = work[row * 3] * inverse[6 + col] + work[row * 3 + 1] * inverse[3 + col] +
                                     work[row * 3 + 2] * inverse[col];
    float result[9]{};
    for (unsigned i = 0; i < 9; ++i) {
        result[i] = product[transpose[i]];
        if (!std::isfinite(result[i]))
            return false;
    }
    std::copy_n(result, 9, output);
    return true;
}
struct Definition {
    float data[3];
    std::uint32_t parent;
    float translation[3];
    char name[18];
    unsigned char standard, channel;
};
static_assert(sizeof(Definition) == 48);
inline Vec3 Transform(const Pose &p, Vec3 v) {
    return Add(Add(Scale(p.right, v.x), Scale(p.up, v.y)), Scale(p.forward, v.z));
}
inline Vec3 Inverse(const Pose &p, Vec3 v) { return {Dot(p.right, v), Dot(p.up, v), Dot(p.forward, v)}; }
inline Vec3 WorldPoint(const Pose &root, Vec3 v) { return Add(root.position, Transform(root, v)); }
inline bool Unit(Vec3 v, Vec3 &out) {
    const float n = std::sqrt(Dot(v, v));
    if (!std::isfinite(n) || n < 1e-6f)
        return false;
    out = Scale(v, 1 / n);
    return true;
}
inline bool YawReference(Quat input, Quat &out) {
    Quat q;
    if (!Normalize(input, q))
        return false;
    const auto f = Rotate(q, {0, 0, -1});
    if (std::hypot(f.x, f.z) < 1e-4f)
        return false;
    const float yaw = std::atan2(-f.x, -f.z);
    out = {0, std::sin(yaw * .5f), 0, std::cos(yaw * .5f)};
    return true;
}
inline bool Horizontal(const Pose &input, Pose &out) {
    Vec3 f;
    if (!Valid(input) || !Unit({input.forward.x, 0, input.forward.z}, f))
        return false;
    out = {f, {0, 1, 0}, Cross({0, 1, 0}, f), input.position};
    return Valid(out);
}
inline bool LookBasis(Vec3 forward, Pose &out) {
    Vec3 f, r;
    if (!Unit(forward, f) || !Unit(Cross({0, 1, 0}, f), r))
        return false;
    out = {f, Cross(f, r), r, {}};
    return Valid(out);
}
inline bool Descendant(unsigned bone, unsigned root, const Definition *defs) {
    while (bone > root)
        bone = defs[bone].parent;
    return bone == root;
}
inline bool Align(Vec3 a, Vec3 b, Quat &out) {
    if (!Unit(a, a) || !Unit(b, b))
        return false;
    const float d = std::clamp(Dot(a, b), -1.f, 1.f);
    if (d < -.9999f) {
        Vec3 axis;
        if (!Unit(Cross(a, std::fabs(a.x) < .8f ? Vec3{1, 0, 0} : Vec3{0, 1, 0}), axis))
            return false;
        out = {axis.x, axis.y, axis.z, 0};
        return true;
    }
    const auto c = Cross(a, b);
    const float w = 1 + d, k = 1 / std::sqrt(Dot(c, c) + w * w);
    out = {c.x * k, c.y * k, c.z * k, w * k};
    return true;
}
inline void RotateTree(Bone *bones, const Definition *defs, unsigned count, unsigned root, Vec3 pivot,
                       Quat q) {
    for (unsigned i = root; i < count; ++i)
        if (Descendant(i, root, defs)) {
            auto &b = bones[i];
            b.position = Add(pivot, Rotate(q, Sub(b.position, pivot)));
            b.forward = Rotate(q, b.forward);
            b.up = Rotate(q, b.up);
            b.right = Rotate(q, b.right);
        }
}
inline bool SolveArm(Bone *bones, const Definition *defs, unsigned count, unsigned upper, unsigned lower,
                     unsigned wrist, const Pose &target, Vec3 pole, bool &clamped) {
    if (count < 2 || count > MaxBones || !upper || upper >= lower || lower >= wrist || wrist >= count ||
        defs[lower].parent != upper || defs[wrist].parent != lower || !Valid(target))
        return false;
    for (unsigned i = 1; i < count; ++i)
        if (defs[i].parent >= i)
            return false;
    for (unsigned i = upper; i < count; ++i)
        if (Descendant(i, upper, defs) && !Valid(bones[i]))
            return false;
    const auto shoulder = bones[upper].position, elbow = bones[lower].position, hand = bones[wrist].position;
    const float a = std::sqrt(Dot(Sub(elbow, shoulder), Sub(elbow, shoulder))),
                b = std::sqrt(Dot(Sub(hand, elbow), Sub(hand, elbow)));
    if (!std::isfinite(a + b) || a < .01f || b < .01f)
        return false;
    Vec3 direction, bend;
    const auto delta = Sub(target.position, shoulder);
    const float wanted = std::sqrt(Dot(delta, delta));
    if (!Unit(delta, direction) && !Unit(Sub(hand, shoulder), direction))
        return false;
    const float margin = std::min(a, b) * .01f,
                distance = std::clamp(wanted, std::fabs(a - b) + margin, a + b - margin);
    clamped = std::fabs(distance - wanted) > margin * .5f;
    const auto perpendicular = [&](Vec3 v) { return Sub(v, Scale(direction, Dot(v, direction))); };
    if (!Unit(perpendicular(pole), bend) && !Unit(perpendicular(Sub(elbow, shoulder)), bend) &&
        !Unit(perpendicular(std::fabs(direction.y) < .8f ? Vec3{0, 1, 0} : Vec3{1, 0, 0}), bend))
        return false;
    const float along = (a * a - b * b + distance * distance) / (2 * distance),
                radial = std::sqrt(std::max(0.f, a * a - along * along));
    const auto solvedElbow = Add(shoulder, Add(Scale(direction, along), Scale(bend, radial))),
               solvedHand = Add(shoulder, Scale(direction, distance));
    std::array<Bone, MaxBones> work{};
    std::copy_n(bones, count, work.begin());
    Quat rotation;
    if (!Align(Sub(elbow, shoulder), Sub(solvedElbow, shoulder), rotation))
        return false;
    RotateTree(work.data(), defs, count, upper, shoulder, rotation);
    if (!Align(Sub(work[wrist].position, work[lower].position), Sub(solvedHand, solvedElbow), rotation))
        return false;
    RotateTree(work.data(), defs, count, lower, work[lower].position, rotation);
    const Pose old = work[wrist];
    for (unsigned i = wrist; i < count; ++i)
        if (Descendant(i, wrist, defs)) {
            auto &bone = work[i];
            bone.position =
                Add(solvedHand, Transform(target, Inverse(old, Sub(bone.position, old.position))));
            bone.forward = Transform(target, Inverse(old, bone.forward));
            bone.up = Transform(target, Inverse(old, bone.up));
            bone.right = Transform(target, Inverse(old, bone.right));
        }
    work[upper].position = shoulder;
    work[lower].position = solvedElbow;
    work[wrist] = target;
    work[wrist].position = solvedHand;
    for (unsigned i = upper; i < count; ++i)
        if (Descendant(i, upper, defs) && !Valid(work[i]))
            return false;
    std::copy_n(work.begin(), count, bones);
    return true;
}
inline Pose ModelPose(const Pose &root, const Pose &world) {
    return {Inverse(root, world.forward), Inverse(root, world.up), Inverse(root, world.right),
            Inverse(root, Sub(world.position, root.position))};
}
inline Pose WorldPose(const Pose &root, const Pose &local) {
    return {Transform(root, local.forward), Transform(root, local.up), Transform(root, local.right),
            WorldPoint(root, local.position)};
}
inline bool WristCalibration(const Bone &bind, const float *inverse, const Pose &handBox,
                             const Pose &muzzleBox, Pose &relative) {
    if (!Valid(bind) || !Valid(handBox) || !Valid(muzzleBox))
        return false;
    Pose attachment;
    attachment.position = bind.position;
    if (!AttachmentBasis(bind, inverse, reinterpret_cast<float *>(&attachment)))
        return false;
    const auto weapon = WorldPose(attachment, ModelPose(handBox, Pose{}));
    relative = ModelPose(bind, WorldPose(weapon, muzzleBox));
    return Valid(relative);
}
inline bool WristForAim(const Pose &aim, const Pose &relative, Pose &wrist) {
    if (!Valid(aim) || !Valid(relative))
        return false;
    wrist = WorldPose(aim, ModelPose(relative, Pose{}));
    return Valid(wrist);
}
inline bool MuzzleMarker(const Pose &eye, const float *projection, Vec3 origin, Vec3 direction, float *uv) {
    if (!Valid(eye) || !projection || !uv || !Finite(origin) || !Unit(direction, direction))
        return false;
    const auto point = Sub(Add(origin, Scale(direction, 1000.f)), eye.position);
    const float z = Dot(point, eye.forward);
    if (z <= 1)
        return false;
    const float x = (projection[0] * Dot(point, eye.right) + projection[8] * z) / z,
                y = (projection[5] * Dot(point, eye.up) + projection[9] * z) / z;
    if (!std::isfinite(x) || !std::isfinite(y) || std::fabs(x) >= .98f || std::fabs(y) >= .98f)
        return false;
    uv[0] = x * .5f + .5f;
    uv[1] = .5f - y * .5f;
    return true;
}
inline bool MovementHeading(const Pose &view, const Pose &nativeInput, float &yaw) {
    Pose horizontal;
    if (!Valid(view) || !Horizontal(nativeInput, horizontal) ||
        std::hypot(view.forward.x, view.forward.z) < .2f)
        return false;
    yaw = std::atan2(Dot(view.forward, horizontal.right), Dot(view.forward, horizontal.forward));
    return std::isfinite(yaw);
}
// Vertex shader c0..c3 are rows applied to the skinned model-space position.
inline bool ModelToClip(const Pose &root, const Pose &eye, const float *projection, float *output) {
    if (!Valid(root) || !Valid(eye) || !projection || !output)
        return false;
    for (unsigned i = 0; i < 16; ++i)
        if (!std::isfinite(projection[i]))
            return false;
    if (projection[11] != 1 || projection[15] != 0 || projection[0] <= 0 || projection[5] <= 0 ||
        projection[14] >= 0)
        return false;
    const Vec3 axes[] = {root.right, root.up, root.forward, Sub(root.position, eye.position)};
    for (unsigned col = 0; col < 4; ++col) {
        const float x = Dot(eye.right, axes[col]), y = Dot(eye.up, axes[col]),
                    z = Dot(eye.forward, axes[col]);
        output[col] = projection[0] * x + projection[8] * z;
        output[4 + col] = projection[5] * y + projection[9] * z;
        output[8 + col] = projection[10] * z + (col == 3 ? projection[14] : 0);
        output[12 + col] = z;
    }
    return true;
}
} // namespace ffvr::character
