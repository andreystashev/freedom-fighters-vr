#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include "../src/ffvr_native_character.hpp"
#include <cassert>
#include <cstdio>
using namespace ffvr::character;
template <class T> static void Put(unsigned char *memory, unsigned offset, T value) {
    std::memcpy(memory + offset, &value, sizeof(value));
}
static void Build(const Bone &pose, const Bone &, float *out) {
    std::fill_n(out, 12, 0.f);
    out[0] = pose.right.x;
    out[5] = pose.up.y;
    out[10] = pose.forward.z;
}
int main() {
    alignas(16) unsigned char actor[0x100]{}, geometry[0x100]{}, modifier[32]{};
    const auto who = reinterpret_cast<std::uintptr_t>(actor),
               geom = reinterpret_cast<std::uintptr_t>(geometry),
               mod = reinterpret_cast<std::uintptr_t>(modifier);
    Put(actor, 8, geom);
    Put(actor, 0x6C, mod);
    Put(geometry, 0x6C, 1u);
    metadata.actor = who;
    metadata.geometry = geom;
    metadata.modifier = mod;
    metadata.primitive = 1;
    metadata.count = 10;
    metadata.head = 8;
    metadata.upper[0] = 2;
    metadata.lower[0] = 3;
    metadata.wrist[0] = 4;
    metadata.upper[1] = 5;
    metadata.lower[1] = 6;
    metadata.wrist[1] = 7;
    const unsigned parents[10] = {0, 0, 1, 2, 3, 1, 5, 6, 1, 4};
    for (unsigned i = 0; i < 10; ++i)
        metadata.definitions[i].parent = parents[i];
    struct Storage {
        Bone bones[10];
        float palette[10][12]{};
    } storage;
    storage.bones[1].position = {0, 130, 0};
    storage.bones[2].position = {20, 140, 0};
    storage.bones[3].position = {24, 115, 0};
    storage.bones[4].position = {26, 93, -4};
    storage.bones[5].position = {-20, 140, 0};
    storage.bones[6].position = {-24, 115, 0};
    storage.bones[7].position = {-26, 93, -4};
    storage.bones[8].position = {0, 150, 0};
    storage.bones[9].position = {26, 90, -4};
    std::array<Bone, 10> source;
    std::copy_n(storage.bones, 10, source.begin());
    Frame frame;
    frame.active = true;
    frame.actor = who;
    frame.tick = GetTickCount();
    frame.eyeAnchor = {0, 154, 0};
    frame.headReference = {0, 1.6f, 0};
    constexpr auto flags =
        ffvr::kOrientationValid | ffvr::kPositionValid | ffvr::kOrientationTracked | ffvr::kPositionTracked;
    for (unsigned side = 0; side < 2; ++side) {
        frame.hands[side].grip.orientation[3] = 1;
        frame.hands[side].grip.position[0] = side ? .18f : -.18f;
        frame.hands[side].grip.position[1] = 1.45f;
        frame.hands[side].grip.position[2] = -.28f;
    }
    Configure(true, false, false);
    frame.hands[0].gripFlags = flags;
    Publish(frame);
    Finish(modifier, storage.bones, 1, actor);
    auto stats = Stats();
    assert(stats.arms[0] == 1 && stats.arms[1] == 0);
    for (unsigned i : {0u, 1u, 5u, 6u, 7u, 8u})
        assert(!std::memcmp(&storage.bones[i], &source[i], 48));
    EndFrame();
    assert(!std::memcmp(storage.bones, source.data(), sizeof(source)));
    frame.hands[0].gripFlags = 0;
    frame.hands[1].gripFlags = flags;
    Publish(frame);
    Finish(modifier, storage.bones, 1, actor);
    stats = Stats();
    assert(stats.arms[0] == 1 && stats.arms[1] == 1);
    for (unsigned i : {0u, 1u, 2u, 3u, 4u, 8u, 9u})
        assert(!std::memcmp(&storage.bones[i], &source[i], 48));
    Bone attachmentBone;
    std::array<float, 9> inverse{};
    assert(Attachment(who, mod, 7, attachmentBone, inverse));
    assert(!std::memcmp(&attachmentBone, &storage.bones[7], 48));
    assert(!Attachment(who, mod, 4, attachmentBone, inverse));
    assert(!Attachment(who + 1, mod, 7, attachmentBone, inverse));
    auto lost = frame;
    lost.hands[1].gripFlags = 0;
    Publish(lost);
    assert(!Attachment(who, mod, 7, attachmentBone, inverse));
    Publish(frame);
    // Another engine consumer owns any bone changed after the lease was made.
    storage.bones[6].position.x += .25f;
    const auto external = storage.bones[6];
    EndFrame();
    assert(!std::memcmp(&storage.bones[6], &external, 48));
    std::copy_n(source.begin(), 10, storage.bones);
    frame.active = false;
    Publish(frame);
    Finish(modifier, storage.bones, 1, actor);
    assert(!std::memcmp(storage.bones, source.data(), sizeof(source)));
    EndFrame();
    // The actual head animation stays a valid rotation. Only the GPU palette
    // compresses it; restoring that palette uses this frame's original pose.
    Configure(false, true, false);
    frame.active = true;
    Publish(frame);
    Finish(modifier, storage.bones, 1, actor);
    assert(Valid(storage.bones[8]));
    assert(!std::memcmp(storage.bones, source.data(), sizeof(source)));
    assert(Palette(&storage.palette[0][0], Build, false) == 1);
    assert(std::fabs(storage.palette[8][0] - .001f) < .00001f);
    EndFrame();
    assert(storage.palette[8][0] == 1);
    Configure(true, false, false);
    frame.hands[0].gripFlags = flags;
    Publish(frame);
    Finish(modifier, storage.bones, 1, actor);
    const auto changed = storage.bones[3];
    Put(geometry, 0x6C, 2u);
    EndFrame();
    assert(!std::memcmp(&storage.bones[3], &changed, 48));
    ffvr::combat::Frame weapon;
    weapon.valid = true;
    weapon.origin = {10, 20, 30};
    weapon.direction = {0, 0, -2};
    Vec3 target;
    assert(ffvr::combat::AimTarget(weapon, target));
    assert(target.x == 10 && target.y == 20 && target.z == -99970);
    weapon.valid = false;
    assert(!ffvr::combat::AimTarget(weapon, target));
    ffvr::combat::Publish({});
    assert(!ffvr::combat::Current(weapon));
    std::printf("Native character: independent tracking loss, leases, head isolation, weapon attachment/ray "
                "and ownership guards passed (%u-bit)\n",
                unsigned(sizeof(void *) * 8));
}
