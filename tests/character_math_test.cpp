#include "../src/ffvr_character_skin.hpp"
#include <cassert>
#include <cstdio>
#include <limits>
using namespace ffvr::character;
static float Distance(Vec3 a, Vec3 b) {
    const auto d = Sub(a, b);
    return std::sqrt(Dot(d, d));
}
static void Near(Vec3 a, Vec3 b, float tolerance = .002f) { assert(Distance(a, b) < tolerance); }
int main() {
    // Recorded original EXE attachment conversion, including its inverse bind
    // convention. The raw cumulative wrist matrix is different from this.
    const Bone attachment{{.45801271f, -.29552021f, .83838664f},
                          {.14167993f, .95533649f, .25934338f},
                          {.87758256f, 0, -.47942554f},
                          {11, 150, -27}};
    const float inverse[9] = {-.71377230f, .09983342f, .69322608f, .07161611f, .99500417f,
                              -.06955461f, .69670671f, 0,          .71735609f};
    const float expected[9] = {.93719106f, -.27131037f, .21923413f, .18669710f, .92106099f,
                               .34174675f, .29464744f,  .27935162f, -.91386299f};
    float output[9]{};
    assert(AttachmentBasis(attachment, inverse, output));
    for (unsigned i = 0; i < 9; ++i)
        assert(std::fabs(output[i] - expected[i]) < .00001f);
    // Independent native input frame: head-relative forward remains correct
    // when controller/body yaw differs, including the +/- pi discontinuity.
    for (float native : {-3.13f, -1.57f, 0.f, 1.57f, 3.13f})
        for (float head : {-3.13f, -1.57f, 0.f, 1.57f, 3.13f}) {
            Pose input, view;
            assert(LookBasis({std::sin(native), 0, std::cos(native)}, input));
            assert(LookBasis({std::sin(head), .25f, std::cos(head)}, view));
            float yaw = 0;
            assert(MovementHeading(view, input, yaw));
            Vec3 forward;
            assert(Unit({view.forward.x, 0, view.forward.z}, forward));
            Near(Add(Scale(input.right, std::sin(yaw)), Scale(input.forward, std::cos(yaw))), forward);
        }
    // Recentering removes yaw, while preserving physical pitch/roll.
    const Quat yaw{0, std::sin(.6f), 0, std::cos(.6f)}, pitch{std::sin(.2f), 0, 0, std::cos(.2f)};
    const auto tilted = Multiply(yaw, pitch);
    Quat reference;
    assert(YawReference(tilted, reference));
    Near(Rotate(Multiply(Conjugate(reference), tilted), {0, 0, -1}), Rotate(pitch, {0, 0, -1}));
    Pose root;
    root.forward = {1, 0, 0};
    root.right = {0, 0, -1};
    root.position = {-5100, 1580, 150};
    Near(Inverse(root, Sub(WorldPoint(root, {21, 140, -30}), root.position)), {21, 140, -30});
    const float projection[16] = {1.2f, 0, 0, 0, 0, 1.1f, 0, 0, .08f, -.04f, 1.0001f, 1, 0, 0, -5.0005f, 0};
    for (float angle : {-2.3f, 0.f, 1.7f}) {
        Pose eye;
        assert(LookBasis({std::sin(angle), .2f, std::cos(angle)}, eye));
        eye.position = {-5100, 1735, 150};
        float matrix[16]{};
        assert(ModelToClip(root, eye, projection, matrix));
        const Vec3 local{18, 139, -37}, world = WorldPoint(root, local), relative = Sub(world, eye.position);
        SkinResult source{local, 0xffabcdef, {.2f, .7f}}, view;
        assert(CameraVertex(source, matrix, projection, view));
        Near(view.position, {Dot(eye.right, relative), Dot(eye.up, relative), Dot(eye.forward, relative)},
             .003f);
        assert(view.diffuse == source.diffuse && view.uv[0] == source.uv[0]);
    }
    float constants[384]{};
    constants[64] = constants[65] = constants[66] = 1;
    for (unsigned joint = 0; joint < 2; ++joint)
        for (unsigned row = 0; row < 3; ++row)
            constants[(17 + joint * 3 + row) * 4 + row] = 1;
    constants[17 * 4 + 3] = 5;
    constants[18 * 4 + 3] = 10;
    constants[19 * 4 + 3] = 15;
    constants[20 * 4 + 3] = -5;
    SkinVertex vertex{{2, 3, 4}, {.25f, .75f, 0}, {0, 3, 0, 0}, {0, 1, 0}, 0xff80a0ff, {.2f, .7f}};
    SkinResult skin;
    assert(Skin(vertex, constants, skin));
    Near(skin.position, {-.5f, 5.5f, 7.75f});
    assert(skin.diffuse == vertex.diffuse);
    const auto untouched = skin;
    vertex.offsets[1] = 76;
    assert(!Skin(vertex, constants, skin));
    assert(!std::memcmp(&skin, &untouched, sizeof(skin)));
    // Branched skeleton: arm IK must preserve other arm, legs, torso and
    // shoulder origin. Finger offsets follow the wrist; no stretch is allowed.
    std::array<Definition, 10> definitions{};
    const unsigned parents[10] = {0, 0, 1, 2, 3, 1, 5, 6, 1, 4};
    for (unsigned i = 0; i < 10; ++i)
        definitions[i].parent = parents[i];
    std::array<Bone, 10> source{};
    source[1].position = {0, 130, 0};
    source[2].position = {20, 140, 0};
    source[3].position = {24, 115, 0};
    source[4].position = {26, 93, -4};
    source[5].position = {-20, 140, 0};
    source[6].position = {-24, 115, 0};
    source[7].position = {-26, 93, -4};
    source[8].position = {0, 60, 0};
    source[9].position = {26, 90, -4};
    const auto upperLength = Distance(source[2].position, source[3].position),
               lowerLength = Distance(source[3].position, source[4].position);
    for (const Vec3 targetPosition : {Vec3{18, 135, -30}, Vec3{90, 145, -90}, Vec3{20, 140, 0}}) {
        auto bones = source;
        Pose target;
        target.position = targetPosition;
        bool clamped = false;
        assert(SolveArm(bones.data(), definitions.data(), 10, 2, 3, 4, target, {1, -.35f, .2f}, clamped));
        Near(bones[2].position, source[2].position);
        assert(std::fabs(Distance(bones[2].position, bones[3].position) - upperLength) < .002f);
        assert(std::fabs(Distance(bones[3].position, bones[4].position) - lowerLength) < .002f);
        assert(std::fabs(Distance(bones[4].position, bones[9].position) - 3) < .002f);
        for (unsigned i : {0u, 1u, 5u, 6u, 7u, 8u})
            assert(!std::memcmp(&bones[i], &source[i], 48));
        if (!clamped)
            Near(bones[4].position, targetPosition);
    }
    auto bones = source;
    Pose bad;
    bad.position.x = std::numeric_limits<float>::quiet_NaN();
    bool clamped = false;
    assert(!SolveArm(bones.data(), definitions.data(), 10, 2, 3, 4, bad, {1, 0, 0}, clamped));
    assert(!std::memcmp(bones.data(), source.data(), sizeof(bones)));
    definitions[3].parent = 3;
    bad = Pose{};
    assert(!SolveArm(bones.data(), definitions.data(), 10, 2, 3, 4, bad, {1, 0, 0}, clamped));
    for (float angle : {0.f, .5f, 1.57f, -2.f}) {
        Pose bind, hand, muzzle, aim;
        assert(LookBasis({std::sin(angle), .2f, std::cos(angle)}, bind));
        bind.position = {-20, 100, -7};
        assert(LookBasis({0, 1, .01f}, hand));
        hand.position = {2, 4, 6};
        assert(LookBasis({1, .2f, .3f}, muzzle));
        muzzle.position = {0, 0, 35};
        assert(LookBasis({.3f, -.2f, .9f}, aim));
        aim.position = {10, 150, -25};
        Pose relative, wrist;
        assert(WristCalibration(bind, inverse, hand, muzzle, relative) && WristForAim(aim, relative, wrist));
        Pose attachment;
        assert(AttachmentBasis(wrist, inverse, reinterpret_cast<float *>(&attachment)));
        attachment.position = wrist.position;
        const auto actual = WorldPose(WorldPose(attachment, ModelPose(hand, Pose{})), muzzle);
        Near(actual.forward, aim.forward, .0001f);
        Near(actual.up, aim.up, .0001f);
        Near(actual.right, aim.right, .0001f);
        Near(actual.position, aim.position, .001f);
    }
    Pose markerEye;
    float marker[2]{}, shifted[2]{};
    const float markerProjection[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 1, 0, 0, -1, 0};
    assert(MuzzleMarker(markerEye, markerProjection, {20, -15, 30}, {0, 0, 1}, marker));
    assert(marker[0] > .5f && marker[1] > .5f);
    markerEye.position.x = 10;
    assert(MuzzleMarker(markerEye, markerProjection, {20, -15, 30}, {0, 0, 1}, shifted));
    assert(shifted[0] < marker[0]);
    assert(LookBasis({.3f, 0, 1}, markerEye));
    assert(MuzzleMarker(markerEye, markerProjection, {20, -15, 30}, {0, 0, 1}, shifted));
    assert(shifted[0] < .5f);
    markerEye = Pose{};
    assert(MuzzleMarker(markerEye, markerProjection, {20, -15, 30}, {.3f, 0, 1}, shifted));
    assert(shifted[0] > marker[0]);
    assert(!MuzzleMarker(markerEye, markerProjection, {0, 0, 0}, {0, 0, -1}, shifted));
    std::puts("Character IK, weapon grip/muzzle calibration, independent stereo aim marker, native skin and "
              "eye projection: passed");
}
