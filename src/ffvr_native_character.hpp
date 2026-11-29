#pragma once
#include <windows.h>
#include <atomic>
#include <array>
#include <cstdio>
#include <cwchar>
#include <string>
#include "ffvr_character_math.hpp"
#include "ffvr_ipc.hpp"
#include "ffvr_native_combat.hpp"
namespace ffvr::character {
template <class T> inline bool Read(std::uintptr_t at, T &value) {
    SIZE_T got = 0;
    return at &&
           ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<void *>(at), &value, sizeof(value),
                             &got) &&
           got == sizeof(value);
}
inline bool ReadBytes(std::uintptr_t at, void *data, std::size_t bytes) {
    SIZE_T got = 0;
    return at && ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<void *>(at), data, bytes, &got) &&
           got == bytes;
}
struct Metadata {
    std::uintptr_t image = 0, actor = 0, geometry = 0, modifier = 0, base = 0, record = 0;
    std::uint32_t primitive = 0, count = 0, head = MaxBones, upper[2]{}, lower[2]{}, wrist[2]{};
    std::array<Definition, MaxBones> definitions{};
    std::array<Bone, MaxBones> standing{};
    std::array<std::array<float, 9>, MaxBones> inverse{};
    unsigned Find(const char *name) const {
        for (unsigned i = 0; i < count; ++i)
            if (!std::strncmp(definitions[i].name, name, 18))
                return i;
        return MaxBones;
    }
};
// Freedom GOG layout, audited at 656630/656EF0/656F10/647930. H2's
// primitive offsets, skeleton cache records and renderer DLL RVAs differ.
inline bool Load(std::uintptr_t image, std::uintptr_t actor, Metadata &out) {
    Metadata m;
    m.image = image;
    m.actor = actor;
    std::uintptr_t table = 0, engine = 0, renderer = 0, definitions = 0, standing = 0, lookup = 0;
    std::uint32_t offset = 0, modifierCount = 0;
    if (!Read(actor, table) || table != image + 0x2AC050 || !Read(actor + 8, m.geometry) ||
        !Read(actor + 0x6C, m.modifier) || !Read(m.modifier, table) || table != image + 0x2C2884 ||
        !Read(image + 0x30039C, engine) || !Read(engine + 0x1AA3, renderer) ||
        !Read(renderer + 0x20, m.base) || !m.base || !Read(m.geometry + 0x6C, m.primitive) || !m.primitive)
        return false;
    m.record = m.base + m.primitive;
    if (m.record < m.base || !Read(m.record + 0x7C, m.count) || m.count < 8 || m.count > MaxBones ||
        !Read(m.modifier + 0x11, modifierCount) || modifierCount != m.count ||
        !Read(m.record + 0x90, offset) || !offset)
        return false;
    definitions = m.base + offset;
    if (!ReadBytes(definitions, m.definitions.data(), m.count * sizeof(Definition)))
        return false;
    for (unsigned i = 1; i < m.count; ++i)
        if (m.definitions[i].parent >= i)
            return false;
    if (!Read(m.record + 0x88, offset) || !offset)
        return false;
    standing = m.base + offset;
    if (!ReadBytes(standing, m.standing.data(), m.count * sizeof(Bone)))
        return false;
    if (!Read(m.record + 0x8C, offset) || !offset ||
        !ReadBytes(m.base + offset, m.inverse.data(), m.count * 36))
        return false;
    for (unsigned i = 0; i < m.count; ++i)
        for (float value : m.inverse[i])
            if (!std::isfinite(value))
                return false;
    m.head = m.Find("HEAD");
    m.upper[0] = m.Find("LEFT_UPPER_ARM");
    m.lower[0] = m.Find("LEFT_FOREARM");
    m.wrist[0] = m.Find("LEFT_HAND");
    m.upper[1] = m.Find("RIGHT_UPPER_ARM");
    m.lower[1] = m.Find("RIGHT_FOREARM");
    m.wrist[1] = m.Find("RIGHT_HAND");
    if (m.head >= m.count || !Valid(m.standing[m.head]))
        return false;
    if (!Read(m.record + 0x94, offset) || !offset)
        return false;
    lookup = m.base + offset;
    unsigned char standardHead = 0;
    if (!Read(lookup + 0x17, standardHead) || standardHead != m.head)
        return false;
    for (unsigned side = 0; side < 2; ++side)
        if (!m.upper[side] || m.upper[side] >= m.lower[side] || m.lower[side] >= m.wrist[side] ||
            m.wrist[side] >= m.count || m.definitions[m.lower[side]].parent != m.upper[side] ||
            m.definitions[m.wrist[side]].parent != m.lower[side])
            return false;
    out = m;
    return true;
}
struct Frame {
    std::uintptr_t actor = 0;
    std::uint32_t tick = 0, host = 0, recenter = 0;
    std::uint64_t pair = 0;
    Pose reference{}, root{};
    Vec3 eyeAnchor{}, headReference{};
    Quat rotation{};
    float units = 100;
    TrackedHand hands[2]{};
    bool active = false, inventory = false;
};
struct Snapshot {
    std::uint64_t calls = 0, arms[2]{}, rejected = 0, headAnchors = 0, headHidden = 0, palettes = 0;
    unsigned count = 0, head = MaxBones;
    Vec3 root{}, eye{};
};
inline SRWLOCK lock = SRWLOCK_INIT;
inline Metadata metadata;
inline Frame tracked;
struct GripCalibration {
    std::uintptr_t actor = 0, weapon = 0;
    unsigned primitive = 0, templateRef = 0, handRef = 0;
    DWORD checked = 0;
    Pose relative{};
    bool valid = false, firearm = false;
};
inline GripCalibration gripCalibration;
inline std::uintptr_t Resolve(std::uintptr_t image, unsigned reference) {
    std::uintptr_t engine = 0, manager = 0, table = 0, method = 0;
    if (!reference || !Read(image + 0x30039C, engine) || !Read(engine + 0x9B, manager) ||
        !Read(manager, table) || !Read(table + 0x58, method) || method < image + 0x1000 ||
        method >= image + 0x275618)
        return 0;
    using Function = void *(__thiscall *)(void *, unsigned);
    return reinterpret_cast<std::uintptr_t>(
        reinterpret_cast<Function>(method)(reinterpret_cast<void *>(manager), reference));
}
inline bool LocalPose(std::uintptr_t object, Pose &pose) {
    std::uintptr_t geometry = 0, owner = 0;
    return Read(object + 8, geometry) && Read(geometry + 0x54, owner) && owner == object &&
           Read(geometry, pose) && Valid(pose) && Dot(pose.position, pose.position) < 1000000.f;
}
inline void CalibrateGrip() {
    if (!metadata.image)
        return;
    std::uintptr_t weapon = 0, table = 0;
    unsigned templateRef = 0, handRef = 0;
    if (!Read(metadata.actor + 0x658, weapon) || !Read(weapon, table) || table != metadata.image + 0x28729C ||
        !Read(weapon + 0x60, templateRef) || !Read(weapon + 0x68, handRef)) {
        gripCalibration = {};
        return;
    }
    const auto now = GetTickCount();
    if (gripCalibration.actor == metadata.actor && gripCalibration.weapon == weapon &&
        gripCalibration.primitive == metadata.primitive && gripCalibration.templateRef == templateRef &&
        gripCalibration.handRef == handRef && (gripCalibration.valid || now - gripCalibration.checked < 1000))
        return;
    GripCalibration next;
    next.actor = metadata.actor;
    next.weapon = weapon;
    next.primitive = metadata.primitive;
    next.templateRef = templateRef;
    next.handRef = handRef;
    next.checked = now;
    const auto itemTemplate = Resolve(metadata.image, templateRef), hand = Resolve(metadata.image, handRef);
    Pose handPose, muzzlePose;
    std::uintptr_t muzzle = 0;
    if (itemTemplate && hand && LocalPose(hand, handPose) && Read(itemTemplate + 0x11B, muzzle) && muzzle) {
        next.firearm = muzzle != itemTemplate;
        if (!next.firearm)
            muzzlePose = handPose;
        if ((!next.firearm || LocalPose(muzzle, muzzlePose)) &&
            WristCalibration(metadata.standing[metadata.wrist[1]], metadata.inverse[metadata.wrist[1]].data(),
                             handPose, muzzlePose, next.relative))
            next.valid = true;
    }
    gripCalibration = next;
}
inline std::array<Bone, MaxBones> rawPose{};
inline std::array<Bone, MaxBones> solvedPose{};
inline DWORD solvedTick = 0;
inline DWORD rawTick = 0;
inline std::uintptr_t observedBones = 0;
inline bool nativeArms = true, hideHead = true, stabilizeHead = false;
inline Snapshot statistics;
struct Lease {
    std::uintptr_t pointer = 0, actor = 0, modifier = 0, geometry = 0, palette = 0;
    unsigned primitive = 0, count = 0;
    std::array<Bone, MaxBones> before{}, after{};
    std::array<bool, MaxBones> changed{};
    std::array<std::array<float, 12>, MaxBones> oldPalette{}, newPalette{};
};
inline std::array<Lease, 8> leases{};
inline void Configure(bool arms, bool hide, bool stable) {
    nativeArms = arms;
    hideHead = hide;
    stabilizeHead = stable;
}
inline void Observe(std::uintptr_t image, std::uintptr_t actor, const Pose &root) {
    AcquireSRWLockExclusive(&lock);
    std::uint32_t primitive = 0;
    std::uintptr_t geometry = 0;
    if (!Read(actor + 8, geometry) || !Read(geometry + 0x6C, primitive) || metadata.actor != actor ||
        metadata.geometry != geometry || metadata.primitive != primitive) {
        Metadata next;
        if (Load(image, actor, next)) {
            metadata = next;
            rawTick = solvedTick = 0;
            observedBones = 0;
            statistics.count = next.count;
            statistics.head = next.head;
        } else {
            metadata = {};
            observedBones = 0;
            solvedTick = 0;
        }
    }
    statistics.root = root.position;
    ReleaseSRWLockExclusive(&lock);
}
inline bool EyeAnchor(std::uintptr_t actor, const Pose &root, Vec3 &eye) {
    AcquireSRWLockExclusive(&lock);
    bool valid = false;
    if (metadata.actor == actor && metadata.head < metadata.count) {
        const auto &head =
            GetTickCount() - rawTick <= 250 ? rawPose[metadata.head] : metadata.standing[metadata.head];
        // This model has no eye bones. HEAD axes and the bind face direction
        // provide a small anatomical eye offset, rather than a floor height.
        if (Valid(head)) {
            auto local = Add(head.position, Add(Scale(head.forward, 8.f), Scale(head.right, 4.f)));
            if (stabilizeHead) {
                const auto &bind = metadata.standing[metadata.head];
                const auto rest = Add(bind.position, Add(Scale(bind.forward, 8.f), Scale(bind.right, 4.f)));
                local.x = rest.x;
                local.z = rest.z;
                local.y = head.position.y + rest.y - bind.position.y;
            }
            eye = WorldPoint(root, local);
            valid = Finite(eye);
            if (valid) {
                ++statistics.headAnchors;
                statistics.eye = eye;
            }
        }
    }
    ReleaseSRWLockExclusive(&lock);
    return valid;
}
inline void Publish(const Frame &frame) {
    AcquireSRWLockExclusive(&lock);
    Frame next = frame;
    if (next.active && next.pair && tracked.pair == next.pair && tracked.actor == next.actor &&
        tracked.host == next.host && tracked.recenter == next.recenter) {
        for (unsigned i = 0; i < 2; ++i) {
            const auto flags = next.hands[i].gripFlags;
            next.hands[i] = tracked.hands[i];
            next.hands[i].gripFlags &= flags;
        }
    }
    tracked = next;
    if (!next.active)
        ffvr::combat::Publish({});
    ReleaseSRWLockExclusive(&lock);
}
inline bool Writable(std::uintptr_t at, std::size_t bytes) {
    MEMORY_BASIC_INFORMATION info{};
    return at && VirtualQuery(reinterpret_cast<void *>(at), &info, sizeof(info)) &&
           info.State == MEM_COMMIT && !(info.Protect & (PAGE_GUARD | PAGE_NOACCESS)) &&
           (info.Protect & (PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READWRITE)) && at + bytes >= at &&
           at + bytes <= reinterpret_cast<std::uintptr_t>(info.BaseAddress) + info.RegionSize;
}
inline void Restore(Lease &lease) {
    if (!lease.pointer)
        return;
    std::uintptr_t modifier = 0, geometry = 0;
    unsigned primitive = 0;
    const bool owned = Read(lease.actor + 0x6C, modifier) && modifier == lease.modifier &&
                       Read(lease.actor + 8, geometry) && geometry == lease.geometry &&
                       Read(geometry + 0x6C, primitive) && primitive == lease.primitive;
    if (owned && Writable(lease.pointer, lease.count * sizeof(Bone)))
        for (unsigned i = 0; i < lease.count; ++i)
            if (lease.changed[i]) {
                Bone current;
                if (Read(lease.pointer + i * sizeof(Bone), current) &&
                    !std::memcmp(&current, &lease.after[i], sizeof(Bone)))
                    std::memcpy(reinterpret_cast<void *>(lease.pointer + i * sizeof(Bone)), &lease.before[i],
                                sizeof(Bone));
            }
    if (owned && lease.palette && Writable(lease.palette, lease.count * 48))
        for (unsigned i = 0; i < lease.count; ++i)
            if (lease.changed[i]) {
                std::array<float, 12> current{};
                if (Read(lease.palette + i * 48, current) && current == lease.newPalette[i])
                    std::memcpy(reinterpret_cast<void *>(lease.palette + i * 48), lease.oldPalette[i].data(),
                                48);
            }
    lease.pointer = 0;
    lease.palette = 0;
}
inline void BeforeFinish(Bone *bones) {
    AcquireSRWLockExclusive(&lock);
    for (auto &lease : leases)
        if (lease.pointer == reinterpret_cast<std::uintptr_t>(bones))
            Restore(lease);
    ReleaseSRWLockExclusive(&lock);
}
inline void Finish(void *modifier, Bone *bones, std::uint32_t primitive, void *actor) {
    AcquireSRWLockExclusive(&lock);
    struct Unlock {
        ~Unlock() { ReleaseSRWLockExclusive(&lock); }
    } unlock;
    ++statistics.calls;
    const auto who = reinterpret_cast<std::uintptr_t>(actor), where = reinterpret_cast<std::uintptr_t>(bones);
    if (who != metadata.actor || reinterpret_cast<std::uintptr_t>(modifier) != metadata.modifier ||
        primitive != metadata.primitive || !where)
        return;
    if (!Writable(where, metadata.count * sizeof(Bone)) ||
        !ReadBytes(where, rawPose.data(), metadata.count * sizeof(Bone))) {
        ++statistics.rejected;
        return;
    }
    rawTick = GetTickCount();
    observedBones = where;
    if (!tracked.active || tracked.actor != who || GetTickCount() - tracked.tick > 150)
        return;
    std::array<Bone, MaxBones> work = rawPose;
    bool changed = false;
    CalibrateGrip();
    if (nativeArms)
        for (unsigned side = 0; side < 2; ++side) {
            const auto &hand = tracked.hands[side];
            constexpr auto mask = kOrientationValid | kPositionValid | kOrientationTracked | kPositionTracked;
            if ((hand.gripFlags & mask) != mask)
                continue;
            Quat grip;
            if (!Normalize({hand.grip.orientation[0], hand.grip.orientation[1], hand.grip.orientation[2],
                            hand.grip.orientation[3]},
                           grip))
                continue;
            const auto map = [&](Vec3 v) {
                return MapTracking(tracked.reference, Rotate(tracked.rotation, v));
            };
            const auto right = Rotate(grip, {1, 0, 0}), up = Rotate(grip, {0, 1, 0}),
                       forward = Rotate(grip, {0, 0, -1});
            const float sign = side ? -1.f : 1.f;
            Pose target{Scale(map(right), sign), Scale(map(up), -sign), map(forward), {}};
            if (side == 1 && gripCalibration.valid) {
                Quat orientation = grip;
                const auto &aim = hand.aim;
                if (gripCalibration.firearm) {
                    constexpr auto flags = kOrientationValid | kOrientationTracked;
                    if ((hand.aimFlags & flags) != flags ||
                        !Normalize(
                            {aim.orientation[0], aim.orientation[1], aim.orientation[2], aim.orientation[3]},
                            orientation))
                        continue;
                }
                const Pose direction{map(Rotate(orientation, {0, 0, -1})),
                                     map(Rotate(orientation, {0, 1, 0})),
                                     map(Rotate(orientation, {1, 0, 0})),
                                     {}};
                if (!WristForAim(direction, gripCalibration.relative, target))
                    continue;
            }
            const Vec3 position{hand.grip.position[0], hand.grip.position[1], hand.grip.position[2]};
            const auto relative = Sub(position, tracked.headReference);
            if (!Finite(relative) || Dot(relative, relative) > 4)
                continue;
            target.position = Add(tracked.eyeAnchor, Scale(map(relative), tracked.units));
            target = ModelPose(tracked.root, target);
            bool clamped = false;
            const Vec3 pole{side ? -1.f : 1.f, -.35f, .2f};
            if (SolveArm(work.data(), metadata.definitions.data(), metadata.count, metadata.upper[side],
                         metadata.lower[side], metadata.wrist[side], target, pole, clamped)) {
                ++statistics.arms[side];
                changed = true;
            } else
                ++statistics.rejected;
        }
    ffvr::combat::Frame weapon;
    constexpr auto combatMask = kOrientationValid | kPositionValid | kOrientationTracked | kPositionTracked;
    if (nativeArms && (tracked.hands[1].gripFlags & combatMask) == combatMask &&
        (tracked.hands[1].aimFlags & (kOrientationValid | kOrientationTracked)) ==
            (kOrientationValid | kOrientationTracked)) {
        Quat aim;
        const auto &hand = tracked.hands[1];
        if (Normalize({hand.aim.orientation[0], hand.aim.orientation[1], hand.aim.orientation[2],
                       hand.aim.orientation[3]},
                      aim)) {
            const auto world = [&](const Pose &local) {
                return Pose{Transform(tracked.root, local.forward), Transform(tracked.root, local.up),
                            Transform(tracked.root, local.right), WorldPoint(tracked.root, local.position)};
            };
            weapon.actor = who;
            weapon.tick = tracked.tick;
            weapon.wrist = world(work[metadata.wrist[1]]);
            Read(who + 0x658, weapon.weapon);
            Read(weapon.weapon + 8, weapon.geometry);
            weapon.direction =
                MapTracking(tracked.reference, Rotate(tracked.rotation, Rotate(aim, {0, 0, -1})));
            weapon.origin = weapon.wrist.position;
            weapon.valid = !tracked.inventory && Valid(weapon.wrist) && Finite(weapon.direction);
            if (gripCalibration.valid) {
                const auto muzzle = WorldPose(weapon.wrist, gripCalibration.relative);
                weapon.origin = muzzle.position;
                weapon.direction = muzzle.forward;
                weapon.calibrated = true;
            }
            weapon.fire = std::isfinite(hand.trigger) && hand.trigger > .35f;
        }
    }
    ffvr::combat::Publish(weapon);
    solvedPose = work;
    solvedTick = tracked.tick;
    // Keep the animation skeleton orthonormal. Head removal belongs to the
    // private skin palette; engine bone consumers must never receive a scaled
    // or degenerate cumulative head transform.
    if (hideHead && metadata.head < metadata.count)
        changed = true;
    if (!changed)
        return;
    Lease *destination = nullptr;
    for (auto &lease : leases)
        if (!lease.pointer) {
            destination = &lease;
            break;
        }
    if (!destination) {
        ++statistics.rejected;
        return;
    }
    auto &lease = *destination;
    lease.pointer = where;
    lease.actor = who;
    lease.modifier = metadata.modifier;
    lease.geometry = metadata.geometry;
    lease.primitive = metadata.primitive;
    lease.count = metadata.count;
    lease.before = rawPose;
    lease.after = work;
    for (unsigned i = 0; i < metadata.count; ++i) {
        const bool boneChanged = std::memcmp(&rawPose[i], &work[i], sizeof(Bone)) != 0;
        lease.changed[i] =
            boneChanged || (hideHead && Descendant(i, metadata.head, metadata.definitions.data()));
        if (boneChanged)
            std::memcpy(bones + i, &work[i], sizeof(Bone));
    }
    static bool dumped = false;
    wchar_t test[2]{};
    if (!dumped && GetEnvironmentVariableW(L"FFVR_BACKGROUND_TEST", test, 2) == 1 && test[0] == L'1') {
        wchar_t path[32768]{};
        if (GetEnvironmentVariableW(L"FFVR_CONFIG", path, 32768)) {
            auto *tail = std::wcsrchr(path, L'\\');
            if (tail) {
                *tail = 0;
                const auto directory = std::wstring(path);
                for (unsigned kind = 0; kind < 3; ++kind) {
                    FILE *file = _wfopen((directory + (kind == 0   ? L"\\character-before.bin"
                                                       : kind == 1 ? L"\\character-after.bin"
                                                                   : L"\\character-definitions.bin"))
                                             .c_str(),
                                         L"wb");
                    if (file) {
                        std::fwrite(kind == 0   ? static_cast<const void *>(rawPose.data())
                                    : kind == 1 ? static_cast<const void *>(work.data())
                                                : static_cast<const void *>(metadata.definitions.data()),
                                    48, metadata.count, file);
                        std::fclose(file);
                    }
                }
                FILE *file = _wfopen((directory + L"\\character-frame.json").c_str(), L"wb");
                if (file) {
                    std::fprintf(file,
                                 "{\"actor\":%u,\"primitive\":%u,\"count\":%u,\"head\":%u,\"upper\":[%u,%u],"
                                 "\"lower\":[%u,%u],\"wrist\":[%u,%u],\"root\":[",
                                 unsigned(who), metadata.primitive, metadata.count, metadata.head,
                                 metadata.upper[0], metadata.upper[1], metadata.lower[0], metadata.lower[1],
                                 metadata.wrist[0], metadata.wrist[1]);
                    for (unsigned i = 0; i < 12; ++i)
                        std::fprintf(file, "%s%.7g", i ? "," : "",
                                     double(reinterpret_cast<const float *>(&tracked.root)[i]));
                    std::fputs("]}\n", file);
                    std::fclose(file);
                }
                dumped = true;
            }
        }
    }
}
using PaletteBuilder = void (*)(const Bone &, const Bone &, float *);
inline bool OwnsPalette(const void *data, std::size_t size) {
    const auto at = reinterpret_cast<std::uintptr_t>(data);
    bool owned = false;
    AcquireSRWLockShared(&lock);
    if (tracked.active && GetTickCount() - tracked.tick <= 150 && size && at + size >= at)
        for (const auto &lease : leases)
            if (lease.pointer && lease.actor == tracked.actor && lease.palette && at >= lease.palette &&
                at + size <= lease.palette + lease.count * 48) {
                owned = true;
                break;
            }
    ReleaseSRWLockShared(&lock);
    return owned;
}
inline bool ObservedPalette(const void *data, std::size_t size) {
    const auto at = reinterpret_cast<std::uintptr_t>(data);
    bool owned = false;
    AcquireSRWLockShared(&lock);
    const auto begin = observedBones + metadata.count * 48;
    owned = observedBones && metadata.actor && GetTickCount() - rawTick <= 150 && size && at + size >= at &&
            at >= begin && at + size <= begin + metadata.count * 48;
    ReleaseSRWLockShared(&lock);
    return owned;
}
inline int Palette(float *output, PaletteBuilder build, bool gpuWitness) {
    if (!output)
        return -1;
    const auto at = reinterpret_cast<std::uintptr_t>(output);
    AcquireSRWLockExclusive(&lock);
    struct Unlock {
        ~Unlock() { ReleaseSRWLockExclusive(&lock); }
    } unlock;
    if (!tracked.active || GetTickCount() - tracked.tick > 150)
        return -1;
    for (auto &lease : leases)
        if (lease.pointer && lease.actor == tracked.actor && lease.pointer + lease.count * 48 == at &&
            Writable(at, lease.count * 48)) {
            if (!lease.palette) {
                if (!ReadBytes(at, lease.oldPalette.data(), lease.count * 48))
                    return -1;
                // The builder's initial getter can still hold the preceding frame.
                // Restore this frame's unmodified pose, not that stale palette.
                for (unsigned i = 0; i < lease.count; ++i)
                    if (lease.changed[i])
                        build(lease.before[i], metadata.standing[i], lease.oldPalette[i].data());
                lease.palette = at;
            }
            if (!ReadBytes(at, lease.newPalette.data(), lease.count * 48))
                return -1;
            int written = 0;
            for (unsigned i = 0; i < lease.count; ++i)
                if (lease.changed[i]) {
                    Bone current;
                    if (!Read(lease.pointer + i * 48, current) || std::memcmp(&current, &lease.after[i], 48))
                        continue;
                    Bone skin = lease.after[i];
                    if (hideHead && Descendant(i, metadata.head, metadata.definitions.data())) {
                        const auto center = lease.after[metadata.head].position;
                        skin.position = Add(center, Scale(Sub(skin.position, center), .001f));
                        skin.forward = Scale(skin.forward, .001f);
                        skin.up = Scale(skin.up, .001f);
                        skin.right = Scale(skin.right, .001f);
                        ++statistics.headHidden;
                    }
                    build(skin, metadata.standing[i], lease.newPalette[i].data());
                    std::memcpy(output + i * 12, lease.newPalette[i].data(), 48);
                    ++written;
                }
            if (written)
                ++statistics.palettes;
            static bool dumped = false;
            wchar_t test[2]{};
            if (written && gpuWitness && !dumped &&
                GetEnvironmentVariableW(L"FFVR_BACKGROUND_TEST", test, 2) == 1 && test[0] == L'1') {
                wchar_t path[32768]{};
                if (GetEnvironmentVariableW(L"FFVR_CONFIG", path, 32768)) {
                    auto *tail = std::wcsrchr(path, L'\\');
                    if (tail) {
                        *tail = 0;
                        const auto directory = std::wstring(path);
                        std::array<std::array<float, 12>, MaxBones> expected{};
                        for (unsigned i = 0; i < lease.count; ++i)
                            build(lease.before[i], metadata.standing[i], expected[i].data());
                        for (unsigned kind = 0; kind < 4; ++kind) {
                            const wchar_t *name = kind == 0   ? L"\\character-palette-native.bin"
                                                  : kind == 1 ? L"\\character-palette-after.bin"
                                                  : kind == 2 ? L"\\character-palette-expected.bin"
                                                              : L"\\character-standing.bin";
                            const void *data =
                                kind == 0   ? static_cast<const void *>(lease.oldPalette.data())
                                : kind == 1 ? static_cast<const void *>(lease.newPalette.data())
                                : kind == 2 ? static_cast<const void *>(expected.data())
                                            : static_cast<const void *>(metadata.standing.data());
                            FILE *file = _wfopen((directory + name).c_str(), L"wb");
                            if (file) {
                                std::fwrite(data, 48, lease.count, file);
                                std::fclose(file);
                            }
                        }
                        dumped = true;
                    }
                }
            }
            return written;
        }
    return -1;
}
inline void EndFrame() {
    AcquireSRWLockExclusive(&lock);
    for (auto &lease : leases)
        Restore(lease);
    ReleaseSRWLockExclusive(&lock);
}
inline Snapshot Stats() {
    AcquireSRWLockShared(&lock);
    const auto result = statistics;
    ReleaseSRWLockShared(&lock);
    return result;
}
inline bool SkinReady(std::uintptr_t actor) {
    AcquireSRWLockShared(&lock);
    const bool result =
        nativeArms && tracked.active && tracked.actor == actor && GetTickCount() - tracked.tick <= 150;
    ReleaseSRWLockShared(&lock);
    return result;
}
inline bool Attachment(std::uintptr_t actor, std::uintptr_t modifier, unsigned bone, Bone &pose,
                       std::array<float, 9> &inverse) {
    AcquireSRWLockShared(&lock);
    struct Unlock {
        ~Unlock() { ReleaseSRWLockShared(&lock); }
    } unlock;
    constexpr auto mask = kOrientationValid | kPositionValid | kOrientationTracked | kPositionTracked;
    std::uintptr_t geometry = 0, currentModifier = 0;
    unsigned primitive = 0;
    if (!nativeArms || !tracked.active || tracked.actor != actor || metadata.actor != actor ||
        metadata.modifier != modifier || bone != metadata.wrist[1] || bone >= metadata.count ||
        (tracked.hands[1].gripFlags & mask) != mask || GetTickCount() - solvedTick > 150 ||
        GetTickCount() - tracked.tick > 150 || !Read(actor + 8, geometry) || geometry != metadata.geometry ||
        !Read(actor + 0x6C, currentModifier) || currentModifier != modifier ||
        !Read(geometry + 0x6C, primitive) || primitive != metadata.primitive || !Valid(solvedPose[bone]))
        return false;
    pose = solvedPose[bone];
    inverse = metadata.inverse[bone];
    return true;
}
inline std::uint64_t SkinIdentity() {
    AcquireSRWLockShared(&lock);
    const auto result =
        GetTickCount() - rawTick <= 150 ? (std::uint64_t(metadata.actor) << 32) | metadata.primitive : 0;
    ReleaseSRWLockShared(&lock);
    return result;
}
} // namespace ffvr::character
