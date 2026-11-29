#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <bcrypt.h>
#include <atomic>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cstdint>
#include "MinHook.h"
#include "ffvr_native_camera.hpp"
#include "ffvr_camera_math.hpp"
#include "ffvr_ipc.hpp"
#include "ffvr_diagnostics.hpp"
#include "ffvr_character_research.hpp"
#include "ffvr_native_character.hpp"

static_assert(sizeof(void *) == 4, "Native camera is x86 only");
extern "C" {
void *FFVRCameraTrampoline = nullptr;
void FFVRCameraHook();
void __cdecl FFVRCameraApply(const std::uint32_t *saved);
}
namespace {
using namespace ffvr::camera;
constexpr std::uint32_t kPoseSeam = 0xFD7A4, kBaseVtable = 0x27D738, kFFVtable = 0x2B1640;
constexpr std::uint32_t kFFRouteVtable = 0x2B4BD8, kGetPose = 0x5ECB0, kFindRoute = 0x5E0F0;
constexpr std::uint32_t kFrustum = 0x463E0, kProjection = 0x210750, kAim = 0x1D23C0, kHelperVtable = 0x2B4DC4;
constexpr std::uint32_t kWorldProjection = 0x209750;
constexpr std::uint32_t kBoneFinish = 0x247930;
constexpr std::uint32_t kSkinPalette = 0x258D00;
constexpr std::uint32_t kWeaponTarget = 0x71360, kGeometryPose = 0xDB2E0, kAttachmentBone = 0x247150;
constexpr unsigned char kWeaponTargetBytes[] = {0x55, 0x8b, 0xec, 0x8b, 0x55, 0x08, 0x8b,
                                                0x02, 0x89, 0x81, 0xaa, 0,    0,    0};
constexpr unsigned char kAttachmentBoneBytes[] = {0x55, 0x8b, 0xec, 0xb8, 0x34, 0x12, 0, 0};
constexpr unsigned char kGeometryPoseBytes[] = {0x55, 0x8b, 0xec, 0x53, 0x56, 0x57,
                                                0x8b, 0x7d, 0x08, 0x8b, 0xf1};
constexpr unsigned char kSkinPaletteBytes[] = {0x8a, 0x41, 0x3f, 0x84, 0xc0, 0x75, 0x0e};
constexpr unsigned char kBoneFinishBytes[] = {0x55, 0x8b, 0xec, 0x8b, 0x81, 0x91, 0x02, 0, 0};
constexpr unsigned char kWorldProjectionBytes[] = {0x55, 0x8b, 0xec, 0x83, 0xec, 0x10,
                                                   0x8b, 0x55, 0x10, 0x0f, 0x57, 0xdb};
constexpr unsigned char kSeamBytes[] = {0x8b, 0x4f, 0x44, 0x8d, 0x55, 0xe0, 0x52, 0x8d,
                                        0x55, 0xbc, 0x52, 0x8b, 0x01, 0xff, 0x50, 0x7c};
constexpr unsigned char kGetterBytes[] = {0x55, 0x8b, 0xec, 0x8b, 0x49, 0x08,
                                          0x5d, 0xe9, 0x24, 0xc6, 0x07, 0x00};
constexpr unsigned char kRouteBytes[] = {0x55, 0x8b, 0xec, 0x83, 0xec, 0x0c, 0x57, 0x8b, 0xf9};
constexpr unsigned char kFrustumBytes[] = {0x55, 0x8b, 0xec, 0x81, 0xec, 0x84, 0, 0, 0};
constexpr unsigned char kProjectionBytes[] = {0x55, 0x8b, 0xec, 0x51, 0x8b, 0x45, 0x08, 0x85, 0xc0};
constexpr unsigned char kAimBytes[] = {0x55, 0x8b, 0xec, 0x51, 0xf3, 0x0f, 0x10, 0x1d};
constexpr char kGameHash[] = "eaeab2ed4431fdc528864c81e2a410f47e1ff3a783d671da84d3af721e7e506f";
std::uintptr_t image = 0;
FFVRNativeCamera::Logger logger = nullptr;
FFVRNativeCamera::Stats stats;
SRWLOCK statsLock = SRWLOCK_INIT;
SRWLOCK frameLock = SRWLOCK_INIT, referenceLock = SRWLOCK_INIT, trackingLock = SRWLOCK_INIT;
using FrustumFn = void(__thiscall *)(void *, float, float, float, int, int, float);
using ProjectionFn = void(__thiscall *)(void *, const float *);
using AimFn = void(__thiscall *)(void *);
using WorldProjectionFn = float *(__thiscall *)(void *, float *, void *, const RECT *, std::uint32_t);
FrustumFn originalFrustum = nullptr;
ProjectionFn originalProjection = nullptr;
AimFn originalAim = nullptr;
WorldProjectionFn originalWorldProjection = nullptr;
using BoneFinishFn = void(__thiscall *)(void *, ffvr::character::Bone *, std::uint32_t, void *);
BoneFinishFn originalBoneFinish = nullptr;
using SkinPaletteFn = float *(__thiscall *)(void *);
SkinPaletteFn originalSkinPalette = nullptr;
using WeaponTargetFn = void(__thiscall *)(void *, const Vec3 *);
using AttachmentBoneFn = bool(__thiscall *)(void *, float *, float *, unsigned, void *);
WeaponTargetFn originalWeaponTarget = nullptr;
AttachmentBoneFn originalAttachmentBone = nullptr;
std::atomic<float> movementYaw{0}, nativeLookYaw{0};
std::atomic<bool> movementValid{false};
std::atomic<std::uint64_t> skinDraws{0}, skinFailures{0};
Pose logicalLook;
DWORD logicalLookTick = 0;
struct EyeFrame {
    FFVRNativeCamera::RenderMetadata metadata;
    std::uintptr_t camera = 0, controller = 0;
    Lens lens, visibilityLens;
    bool visibility = false;
    float originalFov = 0, originalNear = 0, originalFar = 0, originalScale = 0;
    int originalWidth = 0, originalHeight = 0;
    std::uintptr_t renderer = 0;
    float originalProjection[16]{}, eyeProjection[16]{};
    bool restoreProjection = false;
    std::uintptr_t worldRenderer = 0, worldMatrix = 0;
    float authoredWorld[16]{}, eyeWorld[16]{};
    bool worldBuilt = false;
    Pose pose{}, root{};
    std::uintptr_t actor = 0;
};
EyeFrame eyeFrame;
struct NativePair {
    std::uint64_t id = 0;
    std::uint32_t host = 0, recenter = 0;
    std::uintptr_t actor = 0;
    Pose anchor;
};
NativePair pair;
Pose referenceView;
std::uintptr_t ownedHelper = 0, ownedActor = 0;
DWORD ownedTick = 0;
std::atomic<std::uint64_t> projectionChanges{0}, visibilityChanges{0}, aimChanges{0}, projectionRejected{0};
std::atomic<std::uint64_t> noGameplay{0}, noPlayer{0}, badPose{0}, trackingRejected{0};
ffvr::diagnostics::Mapping diagnosticMapping;
std::atomic<DWORD> candidateTick{0}, cameraTick{0}, trackingGate{0}, trackingFlags{0}, trackingAge{0},
    trackingHost{0};
std::atomic<bool> cameraCandidate{false};
std::atomic<std::uint64_t> aimCalls{0};
std::atomic<bool> active{false};
std::atomic<unsigned> callbacks{0};
bool firstPerson = true, useTracking = true, bodyTurn = true, controllerAim = true, muzzleReticle = true;
bool crosshairOwned = false;
unsigned char crosshairBefore = 0;
SRWLOCK crosshairLock = SRWLOCK_INIT;
void NativeCrosshair(bool hide) {
    AcquireSRWLockExclusive(&crosshairLock);
    struct Unlock {
        ~Unlock() { ReleaseSRWLockExclusive(&crosshairLock); }
    } unlock;
    if (!image)
        return;
    unsigned char current = 0;
    if (!ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<void *>(image + 0x3142F8), &current, 1,
                           nullptr) ||
        current > 1)
        return;
    if (hide) {
        if (!crosshairOwned) {
            crosshairBefore = current;
            crosshairOwned = true;
        }
        if (!current) {
            const unsigned char value = 1;
            WriteProcessMemory(GetCurrentProcess(), reinterpret_cast<void *>(image + 0x3142F8), &value, 1,
                               nullptr);
        }
    } else if (crosshairOwned) {
        if (current == 1)
            WriteProcessMemory(GetCurrentProcess(), reinterpret_cast<void *>(image + 0x3142F8),
                               &crosshairBefore, 1, nullptr);
        crosshairOwned = false;
    }
}
float eyeHeight = 165, units = 100;
HANDLE trackingMap = nullptr;
ffvr::SharedTracking *tracking = nullptr;
DWORD nextTrackingOpen = 0, lastTrackingTick = 0;
std::uintptr_t referenceActor = 0;
std::uint32_t referenceRecenter = 0;
bool referenceValid = false;
bool positionReferenceValid = false;
Quat referenceOrientation;
Vec3 referencePosition;
float referenceTurn = 0;
bool turnReferenceValid = false;
std::uint32_t referenceHostPid = 0;
float turnCarry = 0, lastBodyAngle = 0;

void Log(const char *detail, long code = 0) {
    if (logger)
        logger("native_camera", detail, code);
}
template <class T> bool Read(std::uintptr_t p, T &out) {
    SIZE_T n = 0;
    return p &&
           ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void *>(p), &out, sizeof(out), &n) &&
           n == sizeof(out);
}
bool ReadBytes(std::uintptr_t p, void *out, SIZE_T count) {
    SIZE_T n = 0;
    return p && ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void *>(p), out, count, &n) &&
           n == count;
}
template <std::size_t N> bool Bytes(std::uintptr_t p, const unsigned char (&bytes)[N]) {
    unsigned char actual[N]{};
    return ReadBytes(p, actual, N) && std::memcmp(actual, bytes, N) == 0;
}
bool Code(std::uintptr_t p) { return p >= image + 0x1000 && p < image + 0x275618; }
template <class T> bool Write(std::uintptr_t p, const T &value) {
    SIZE_T n = 0;
    return p &&
           WriteProcessMemory(GetCurrentProcess(), reinterpret_cast<void *>(p), &value, sizeof(value), &n) &&
           n == sizeof(value);
}
struct CallbackScope {
    CallbackScope() { callbacks.fetch_add(1, std::memory_order_acq_rel); }
    ~CallbackScope() { callbacks.fetch_sub(1, std::memory_order_acq_rel); }
};
EyeFrame CurrentEye() {
    AcquireSRWLockShared(&frameLock);
    const auto copy = eyeFrame;
    ReleaseSRWLockShared(&frameLock);
    return copy;
}
void ClearEye() {
    AcquireSRWLockExclusive(&frameLock);
    eyeFrame = EyeFrame{};
    ReleaseSRWLockExclusive(&frameLock);
}
bool HashGame() {
    wchar_t path[32768]{};
    if (!GetModuleFileNameW(nullptr, path, 32768))
        return false;
    HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                              nullptr, OPEN_EXISTING, 0, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return false;
    BCRYPT_ALG_HANDLE algorithm = nullptr;
    BCRYPT_HASH_HANDLE hash = nullptr;
    unsigned char digest[32]{};
    bool ok = false;
    if (BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0) >= 0 &&
        BCryptCreateHash(algorithm, &hash, nullptr, 0, nullptr, 0, 0) >= 0) {
        unsigned char buffer[65536];
        DWORD read = 0;
        ok = true;
        for (;;) {
            if (!ReadFile(file, buffer, sizeof(buffer), &read, nullptr)) {
                ok = false;
                break;
            }
            if (!read)
                break;
            if (BCryptHashData(hash, buffer, read, 0) < 0) {
                ok = false;
                break;
            }
        }
        if (ok)
            ok = BCryptFinishHash(hash, digest, sizeof(digest), 0) >= 0;
    }
    if (hash)
        BCryptDestroyHash(hash);
    if (algorithm)
        BCryptCloseAlgorithmProvider(algorithm, 0);
    CloseHandle(file);
    char text[65]{};
    for (unsigned i = 0; i < 32; ++i)
        std::snprintf(text + i * 2, 3, "%02x", digest[i]);
    return ok && std::strcmp(text, kGameHash) == 0;
}
float Setting(const wchar_t *path, const wchar_t *name, float fallback, float minimum, float maximum) {
    wchar_t buffer[64]{};
    GetPrivateProfileStringW(L"Camera", name, L"", buffer, 64, path);
    if (!buffer[0])
        return fallback;
    wchar_t *end = nullptr;
    const float value = std::wcstof(buffer, &end);
    return end && !*end && std::isfinite(value) && value >= minimum && value <= maximum ? value : fallback;
}
void CloseTracking() {
    if (tracking)
        UnmapViewOfFile(tracking);
    if (trackingMap)
        CloseHandle(trackingMap);
    tracking = nullptr;
    trackingMap = nullptr;
    AcquireSRWLockExclusive(&referenceLock);
    referenceValid = false;
    positionReferenceValid = false;
    turnReferenceValid = false;
    referenceHostPid = 0;
    turnCarry = 0;
    lastBodyAngle = 0;
    ReleaseSRWLockExclusive(&referenceLock);
}
bool GameplaySample(ffvr::TrackingPose &sample) {
    AcquireSRWLockExclusive(&trackingLock);
    struct Unlock {
        ~Unlock() { ReleaseSRWLockExclusive(&trackingLock); }
    } unlock;
    DWORD now = GetTickCount();
    if (!tracking && static_cast<LONG>(now - nextTrackingOpen) >= 0) {
        nextTrackingOpen = now + 1000;
        wchar_t name[128]{};
        ffvr::TrackingName(name, 128, GetCurrentProcessId());
        trackingMap = OpenFileMappingW(FILE_MAP_READ | FILE_MAP_WRITE, FALSE, name);
        if (trackingMap)
            tracking = static_cast<ffvr::SharedTracking *>(MapViewOfFile(
                trackingMap, FILE_MAP_READ | FILE_MAP_WRITE, 0, 0, sizeof(ffvr::SharedTracking)));
        if (!tracking)
            CloseTracking();
    }
    using namespace ffvr::diagnostics;
    DWORD gate = Accepted;
    if (!tracking)
        gate = NoMapping;
    else if (!ffvr::ValidTracking(*tracking, GetCurrentProcessId()))
        gate = BadMapping;
    else if (!ffvr::ReadTracking(*tracking, sample))
        gate = UnstablePacket;
    else {
        now = GetTickCount(); // Publisher may have advanced while the packet was copied.
        trackingFlags = sample.flags;
        trackingAge = now - sample.tick;
        trackingHost = sample.hostPid;
        if (!(sample.flags & ffvr::kGameplay))
            gate = MenuContext;
        else if (!(sample.flags & ffvr::kSessionFocused))
            gate = Unfocused;
        else if (!sample.hostPid)
            gate = MissingHost;
        else if (now - sample.tick > 150)
            gate = StalePacket;
    }
    trackingGate = gate;
    if (gate != Accepted) {
        AcquireSRWLockExclusive(&referenceLock);
        referenceValid = false;
        positionReferenceValid = false;
        ReleaseSRWLockExclusive(&referenceLock);
        return false;
    }
    return true;
}
bool StereoRequest(const ffvr::TrackingPose &sample) {
    return useTracking && firstPerson && sample.requestedEye < 2 && sample.pairId && sample.requestId &&
           sample.renderSampleId &&
           (sample.renderFlags & (ffvr::kRenderStereo | ffvr::kRenderRequestValid)) ==
               (ffvr::kRenderStereo | ffvr::kRenderRequestValid) &&
           static_cast<DWORD>(GetTickCount() - sample.requestTick) <= 150 && sample.renderWidth >= 64 &&
           sample.renderWidth <= ffvr::kMaxWidth && sample.renderHeight >= 64 &&
           sample.renderHeight <= ffvr::kMaxHeight;
}
bool Tracking(Pose &pose, const Pose &original, std::uintptr_t actor, const ffvr::TrackingPose &sample,
              bool stereo) {
    AcquireSRWLockExclusive(&referenceLock);
    struct Unlock {
        ~Unlock() { ReleaseSRWLockExclusive(&referenceLock); }
    } unlock;
    Quat q{sample.orientation[0], sample.orientation[1], sample.orientation[2], sample.orientation[3]},
        normalized;
    const bool headValid = (sample.flags & ffvr::kOrientationValid) && Normalize(q, normalized);
    if (useTracking && !headValid)
        referenceValid = false;
    if (!std::isfinite(sample.turnYaw)) {
        referenceValid = false;
        return false;
    }
    if (!turnReferenceValid || referenceHostPid != sample.hostPid) {
        turnCarry = turnReferenceValid ? lastBodyAngle : 0;
        referenceTurn = sample.turnYaw;
        turnReferenceValid = true;
        referenceHostPid = sample.hostPid;
        referenceValid = false;
    }
    const Vec3 position{sample.position[0], sample.position[1], sample.position[2]};
    if (!referenceValid || referenceActor != actor || referenceRecenter != sample.recenterId ||
        static_cast<DWORD>(sample.tick - lastTrackingTick) > 1000) {
        referenceValid = headValid;
        referenceActor = actor;
        referenceRecenter = sample.recenterId;
        if (!ffvr::character::YawReference(normalized, referenceOrientation))
            return false;
        referencePosition = position;
        positionReferenceValid = false;
        if (!ffvr::character::Horizontal(original, referenceView))
            return false;
    }
    lastTrackingTick = sample.tick;
    const float angle =
        bodyTurn ? turnCarry + (stereo ? sample.renderTurnYaw : sample.turnYaw) - referenceTurn : 0;
    if (!std::isfinite(angle) || std::fabs(angle) > 10000)
        return false;
    lastBodyAngle = angle;
    const Quat turn{0, -std::sin(angle * .5f), 0, std::cos(angle * .5f)};
    const bool applyHead = useTracking && headValid && referenceValid;
    if (stereo && (!applyHead || !(sample.flags & ffvr::kPositionValid)))
        return false;
    Quat viewOrientation = normalized;
    Vec3 viewPosition = position;
    if (stereo) {
        const auto &eye = sample.eyes[sample.requestedEye].pose;
        if (!Normalize({eye.orientation[0], eye.orientation[1], eye.orientation[2], eye.orientation[3]},
                       viewOrientation))
            return false;
        viewPosition = {eye.position[0], eye.position[1], eye.position[2]};
    }
    const Quat relative =
        applyHead ? Multiply(turn, Multiply(Conjugate(referenceOrientation), viewOrientation)) : turn;
    Vec3 displacement{};
    if (applyHead && (sample.flags & ffvr::kPositionValid) && Finite(position) && !positionReferenceValid) {
        referencePosition = position;
        positionReferenceValid = true;
    }
    if (applyHead && (sample.flags & ffvr::kPositionValid) && Finite(viewPosition) &&
        Finite(referencePosition) && positionReferenceValid)
        displacement =
            Rotate(turn, Rotate(Conjugate(referenceOrientation), Sub(viewPosition, referencePosition)));
    // Controller aim changes the source camera, so the head view must retain
    // its independent body reference rather than accumulate that aim twice.
    if (useTracking) {
        pose.forward = referenceView.forward;
        pose.up = referenceView.up;
        pose.right = referenceView.right;
    }
    if (stereo) {
        if (pair.id != sample.pairId || pair.host != sample.hostPid || pair.recenter != sample.recenterId ||
            pair.actor != actor) {
            pair = {sample.pairId, sample.hostPid, sample.recenterId, actor, pose};
        }
        pose.position = pair.anchor.position;
    }
    Pose result;
    if (!ApplyTracking(pose, relative, displacement, units, result))
        return false;
    ffvr::character::Frame rig;
    rig.active = firstPerson;
    rig.actor = actor;
    rig.tick = sample.tick;
    rig.host = sample.hostPid;
    rig.recenter = sample.recenterId;
    rig.pair = stereo ? sample.pairId : 0;
    rig.reference = referenceView;
    rig.eyeAnchor = pose.position;
    rig.headReference = referencePosition;
    rig.rotation = Multiply(turn, Conjugate(referenceOrientation));
    rig.units = units;
    std::copy_n(sample.hands, 2, rig.hands);
    rig.inventory = (sample.flags & ffvr::kInventoryActive) != 0;
    // Root is supplied after the owned actor has been read this update.
    float actorRows[9]{}, actorPosition[3]{};
    using Root = void(__thiscall *)(void *, float *, float *);
    reinterpret_cast<Root>(image + kGetPose)(reinterpret_cast<void *>(actor), actorRows, actorPosition);
    rig.root = {{actorRows[0], actorRows[1], actorRows[2]},
                {actorRows[3], actorRows[4], actorRows[5]},
                {actorRows[6], actorRows[7], actorRows[8]},
                {actorPosition[0], actorPosition[1], actorPosition[2]}};
    rig.active = rig.active && Valid(rig.root);
    ffvr::character::Publish(rig);
    pose = result;
    return true;
}
bool PlayerAnchor(std::uintptr_t source, Pose &player, std::uintptr_t &route, std::uintptr_t &actor) {
    std::uintptr_t table = 0, find = 0;
    if (!Read(source, table) || (table != image + kBaseVtable && table != image + kFFVtable) ||
        !Read(table + 0x100, find) || find != image + kFindRoute)
        return false;
    using Find = void *(__thiscall *)(void *, const char *);
    // FindRoute compares the concrete registered route name, not its base
    // class name. GOG registers ZCAMERA_FFCamera1 as "FFCamera1".
    route = reinterpret_cast<std::uintptr_t>(
        reinterpret_cast<Find>(find)(reinterpret_cast<void *>(source), "FFCamera1"));
    std::uintptr_t owner = 0;
    if (!Read(route, table) || table != image + kFFRouteVtable || !Read(route + 0x44, owner) ||
        owner != source)
        return false;
    std::uint32_t handle = 0;
    std::uintptr_t global = 0, manager = 0, resolve = 0;
    if (!Read(route + 0x368, handle) || !handle || !Read(image + 0x30039C, global) ||
        !Read(global + 0x9b, manager) || !Read(manager, table) || !Read(table + 0x58, resolve) ||
        !Code(resolve))
        return false;
    using Resolve = void *(__thiscall *)(void *, std::uint32_t);
    actor = reinterpret_cast<std::uintptr_t>(
        reinterpret_cast<Resolve>(resolve)(reinterpret_cast<void *>(manager), handle));
    std::uintptr_t getter = 0, geometry = 0;
    if (!Read(actor, table) || !Read(table + 0x80, getter) || getter != image + kGetPose ||
        !Read(actor + 8, geometry) || !geometry)
        return false;
    using GetPose = void(__thiscall *)(void *, float *, float *);
    float rows[9]{}, position[3]{};
    reinterpret_cast<GetPose>(getter)(reinterpret_cast<void *>(actor), rows, position);
    player = {{rows[0], rows[1], rows[2]},
              {rows[3], rows[4], rows[5]},
              {rows[6], rows[7], rows[8]},
              {position[0], position[1], position[2]}};
    return Valid(player);
}
void __fastcall FrustumHook(void *camera, void *, float fov, float nearPlane, float farPlane, int width,
                            int height, float scale) {
    CallbackScope callback;
    auto current = CurrentEye();
    bool changed = false;
    const auto at = reinterpret_cast<std::uintptr_t>(camera);
    const float authoredFov = fov, authoredScale = scale;
    std::uint32_t flags = 0;
    float viewportRatio = 0;
    if (active.load() && (current.metadata.flags & ffvr::kCaptureCameraApplied) && current.camera == at &&
        static_cast<DWORD>(GetTickCount() - current.metadata.requestTick) <= 150 && Read(at + 0x48, flags) &&
        !(flags & 1) && Read(at + 0x181, viewportRatio) &&
        Visibility(current.visibilityLens, width, height, viewportRatio, fov, scale)) {
        flags |= 2;
        changed = Write(at + 0x48, flags);
    }
    originalFrustum(camera, fov, nearPlane, farPlane, width, height, scale);
    if (changed) {
        float perspective = 0, aspect = 0;
        if (Read(at + 0x58, perspective) && Read(at + 0x40, aspect) && perspective > 0 && aspect > 0) {
            AcquireSRWLockExclusive(&frameLock);
            if (eyeFrame.metadata.requestId == current.metadata.requestId) {
                if (!eyeFrame.visibility) {
                    eyeFrame.originalFov = authoredFov;
                    eyeFrame.originalNear = nearPlane;
                    eyeFrame.originalFar = farPlane;
                    eyeFrame.originalScale = authoredScale;
                    eyeFrame.originalWidth = width;
                    eyeFrame.originalHeight = height;
                }
                eyeFrame.visibility = true;
            }
            ReleaseSRWLockExclusive(&frameLock);
            ++visibilityChanges;
        }
    }
}
float *__fastcall WorldProjectionHook(void *renderer, void *, float *matrix, void *camera,
                                      const RECT *viewport, std::uint32_t mode) {
    CallbackScope callback;
    float *result = originalWorldProjection(renderer, matrix, camera, viewport, mode);
    const auto current = CurrentEye();
    std::uintptr_t table = 0;
    float native[16]{}, eye[16]{};
    if (active.load() && mode == 0 && matrix && reinterpret_cast<std::uintptr_t>(camera) == current.camera &&
        (current.metadata.flags & ffvr::kCaptureCameraApplied) &&
        DWORD(GetTickCount() - current.metadata.requestTick) <= 150 &&
        Read(reinterpret_cast<std::uintptr_t>(renderer), table) && table == image + 0x2BC894 &&
        ReadBytes(reinterpret_cast<std::uintptr_t>(matrix), native, sizeof(native)) &&
        EyeProjection(native, current.lens, eye)) {
        AcquireSRWLockExclusive(&frameLock);
        if (eyeFrame.metadata.requestId == current.metadata.requestId && eyeFrame.camera == current.camera) {
            std::memcpy(matrix, eye, sizeof(eye));
            eyeFrame.worldRenderer = reinterpret_cast<std::uintptr_t>(renderer);
            eyeFrame.worldMatrix = reinterpret_cast<std::uintptr_t>(matrix);
            std::memcpy(eyeFrame.authoredWorld, native, sizeof(native));
            std::memcpy(eyeFrame.eyeWorld, eye, sizeof(eye));
            eyeFrame.worldBuilt = true;
        }
        ReleaseSRWLockExclusive(&frameLock);
        static unsigned diagnostic = 0;
        if (diagnostic++ < 4) {
            char detail[240]{};
            std::snprintf(detail, sizeof(detail),
                          "owned eye projection built eye=%u camera=%08lx matrix=%08lx near=%.5f",
                          current.metadata.eyeIndex, static_cast<unsigned long>(current.camera),
                          reinterpret_cast<unsigned long>(matrix), double(-native[14] / native[10]));
            Log(detail);
        }
    }
    return result;
}
void __fastcall ProjectionHook(void *renderer, void *, const float *matrix) {
    CallbackScope callback;
    const auto current = CurrentEye();
    float native[16]{};
    bool apply = false;
    if (active.load() && current.visibility && (current.metadata.flags & ffvr::kCaptureCameraApplied) &&
        !(current.metadata.flags & ffvr::kCaptureProjectionApplied) && current.worldBuilt &&
        current.worldRenderer == reinterpret_cast<std::uintptr_t>(renderer) &&
        current.worldMatrix == reinterpret_cast<std::uintptr_t>(matrix) && matrix &&
        static_cast<DWORD>(GetTickCount() - current.metadata.requestTick) <= 150 &&
        ReadBytes(reinterpret_cast<std::uintptr_t>(matrix), native, sizeof(native))) {
        // The cached native setter feeds both fixed-function and shader draws.
        // Acknowledge only the exact matrix built for the owned camera this
        // frame. Other projection pointers (HUD, shadows, optics) pass through.
        std::uintptr_t table = 0;
        const bool rendererKnown =
            Read(reinterpret_cast<std::uintptr_t>(renderer), table) && table == image + 0x2BC894;
        apply = current.worldBuilt && current.worldRenderer == reinterpret_cast<std::uintptr_t>(renderer) &&
                current.worldMatrix == reinterpret_cast<std::uintptr_t>(matrix) && rendererKnown &&
                std::memcmp(native, current.eyeWorld, sizeof(native)) == 0;
        if (!apply && current.worldBuilt && current.worldMatrix == reinterpret_cast<std::uintptr_t>(matrix)) {
            const auto count = ++projectionRejected;
            if (count == 1 || count % 600 == 0)
                Log("owned eye projection changed before native submission", static_cast<long>(count));
        }
    }
    originalProjection(renderer, matrix);
    if (apply) {
        AcquireSRWLockExclusive(&frameLock);
        if (eyeFrame.metadata.requestId == current.metadata.requestId) {
            eyeFrame.metadata.flags |= ffvr::kCaptureProjectionApplied;
            eyeFrame.renderer = reinterpret_cast<std::uintptr_t>(renderer);
            eyeFrame.restoreProjection = true;
            std::memcpy(eyeFrame.originalProjection, current.authoredWorld, sizeof(native));
            std::memcpy(eyeFrame.eyeProjection, current.eyeWorld, sizeof(native));
        }
        ReleaseSRWLockExclusive(&frameLock);
        ++projectionChanges;
    }
}
void ApplyLook(void *helper) {
    const auto at = reinterpret_cast<std::uintptr_t>(helper);
    ffvr::TrackingPose sample{};
    if (active.load() && (controllerAim || bodyTurn) && GameplaySample(sample) &&
        !(sample.flags & ffvr::kInventoryActive)) {
        Pose base;
        Quat headReference;
        float turnBaseline = 0, carry = 0;
        std::uintptr_t actor = 0;
        bool owned = false;
        AcquireSRWLockShared(&referenceLock);
        owned = referenceValid && at == ownedHelper && sample.hostPid == referenceHostPid &&
                sample.recenterId == referenceRecenter &&
                static_cast<DWORD>(GetTickCount() - ownedTick) <= 150;
        base = referenceView;
        headReference = referenceOrientation;
        turnBaseline = referenceTurn;
        carry = turnCarry;
        actor = ownedActor;
        ReleaseSRWLockShared(&referenceLock);
        std::uintptr_t table = 0, owner = 0, cached = 0;
        owned = owned && Read(at, table) && table == image + kHelperVtable && Read(at + 0x44, owner) &&
                owner == actor && Read(actor + 0x85A, cached) && cached == at;
        Quat aim{}, normalized;
        bool aimValid = true;
        if (controllerAim) {
            const auto &hand = sample.hands[1];
            constexpr auto gripMask = ffvr::kOrientationValid | ffvr::kPositionValid |
                                      ffvr::kOrientationTracked | ffvr::kPositionTracked;
            constexpr auto aimMask = ffvr::kOrientationValid | ffvr::kOrientationTracked;
            aimValid = (hand.gripFlags & gripMask) == gripMask && (hand.aimFlags & aimMask) == aimMask &&
                       Normalize({hand.aim.orientation[0], hand.aim.orientation[1], hand.aim.orientation[2],
                                  hand.aim.orientation[3]},
                                 normalized);
            aim = Multiply(Conjugate(headReference), normalized);
        }
        const float turnAngle = bodyTurn ? carry + sample.turnYaw - turnBaseline : 0;
        const Quat turn{0, -std::sin(turnAngle * .5f), 0, std::cos(turnAngle * .5f)};
        float yaw = 0, pitch = 0, minimum = 0, maximum = 0;
        if (owned && aimValid && std::isfinite(turnAngle) &&
            NativeAim(base, Multiply(turn, aim), yaw, pitch) && Read(at + 0xA96, minimum) &&
            Read(at + 0xA9A, maximum) && std::isfinite(minimum) && std::isfinite(maximum) &&
            minimum >= -1.56f && maximum <= 1.56f && minimum < maximum) {
            pitch = std::clamp(pitch, minimum, maximum);
            // Same four fields the verified game's normalized mouse route
            // updates, consumed immediately by this native smoothing updater.
            Pose look;
            const Vec3 forward{std::cos(yaw) * std::cos(pitch), std::sin(pitch),
                               std::sin(yaw) * std::cos(pitch)};
            const bool written = ffvr::character::LookBasis(forward, look) && Write(at + 0xA54, yaw) &&
                                 Write(at + 0xA5C, pitch) && Write(at + 0xAE9, yaw) &&
                                 Write(at + 0xAED, pitch) && Write(at + 0xC89, look.forward) &&
                                 Write(at + 0xC95, look.up) && Write(at + 0xCA1, look.right);
            if (written) {
                ++aimChanges;
                AcquireSRWLockExclusive(&referenceLock);
                logicalLook = look;
                logicalLookTick = GetTickCount();
                ReleaseSRWLockExclusive(&referenceLock);
                nativeLookYaw = std::atan2(look.forward.x, look.forward.z);
            }
        }
    }
}
void __fastcall AimHook(void *helper, void *) {
    CallbackScope callback;
    ++aimCalls;
    ApplyLook(helper);
    originalAim(helper);
}
struct BoneFloatingState {
    alignas(16) unsigned char data[512];
    __attribute__((noinline)) void Save() {
        __asm__ __volatile__("fxsave (%0)\n\tfninit" ::"r"(data)
                             : "memory", "st", "st(1)", "st(2)", "st(3)", "st(4)", "st(5)", "st(6)", "st(7)");
    }
    __attribute__((noinline)) void Restore() {
        __asm__ __volatile__("fxrstor (%0)" ::"r"(data)
                             : "memory", "st", "st(1)", "st(2)", "st(3)", "st(4)", "st(5)", "st(6)", "st(7)",
                               "xmm0", "xmm1", "xmm2", "xmm3", "xmm4", "xmm5", "xmm6", "xmm7");
    }
};
bool OwnWeapon(const ffvr::combat::Frame &frame, std::uintptr_t weapon) {
    std::uintptr_t table = 0, geometry = 0, owner = 0, selected = 0;
    return frame.weapon == weapon && Read(weapon, table) && table == image + 0x28729C &&
           Read(weapon + 8, geometry) && geometry == frame.geometry && Read(geometry + 0x54, owner) &&
           owner == weapon && Read(frame.actor + 0x658, selected) && selected == weapon;
}
void __fastcall WeaponTargetHook(void *weapon, void *, const Vec3 *target) {
    CallbackScope callback;
    ++ffvr::combat::targetCalls;
    BoneFloatingState floating;
    floating.Save();
    ffvr::combat::Frame frame;
    Vec3 point;
    bool apply = false;
    Vec3 authored{};
    const bool readable = Read(reinterpret_cast<std::uintptr_t>(target), authored) && Finite(authored);
    if (active.load() && controllerAim && readable && ffvr::combat::Current(frame) &&
        (Dot(authored, authored) > 0 || frame.fire) &&
        OwnWeapon(frame, reinterpret_cast<std::uintptr_t>(weapon)))
        apply = ffvr::combat::AimTarget(frame, point);
    if (apply)
        ++ffvr::combat::targets;
    floating.Restore();
    originalWeaponTarget(weapon, apply ? &point : target);
}
bool __fastcall AttachmentBoneHook(void *modifier, void *, float *matrix, float *position, unsigned bone,
                                   void *actor) {
    CallbackScope callback;
    const bool result = originalAttachmentBone(modifier, matrix, position, bone, actor);
    if (!active.load() || !result || !matrix || !position)
        return result;
    BoneFloatingState floating;
    floating.Save();
    ffvr::character::Bone current;
    std::array<float, 9> inverse{};
    if (ffvr::character::Attachment(reinterpret_cast<std::uintptr_t>(actor),
                                    reinterpret_cast<std::uintptr_t>(modifier), bone, current, inverse)) {
        ++ffvr::combat::poseCalls;
        // Exact native 6471E0..647229 convention: bind-relative orientation,
        // cumulative position. A plain wrist rotation loses the weapon offset.
        float output[9]{};
        if (ffvr::character::AttachmentBasis(current, inverse.data(), output)) {
            std::memcpy(matrix, output, 36);
            std::memcpy(position, &current.position, 12);
            ++ffvr::combat::poses;
        } else
            ++ffvr::combat::rejected;
    }
    floating.Restore();
    return result;
}
void BuildSkinPalette(const ffvr::character::Bone &current, const ffvr::character::Bone &bind,
                      float *output) {
    // Exact native 65BE40..65BEF7 algorithm, with the original pure leaves.
    using Matrix = void(__fastcall *)(float *, const float *);
    using Point = void(__fastcall *)(float *, const float *, const float *);
    float basis[9]{}, point[3]{};
    reinterpret_cast<Matrix>(image + 0xDF940)(basis, reinterpret_cast<const float *>(&current));
    reinterpret_cast<Matrix>(image + 0xDE0B0)(basis, reinterpret_cast<const float *>(&bind));
    reinterpret_cast<Point>(image + 0x59C40)(point, reinterpret_cast<const float *>(&bind.position), basis);
    for (unsigned row = 0; row < 3; ++row) {
        for (unsigned col = 0; col < 3; ++col)
            output[row * 4 + col] = basis[(2 - row) * 3 + col];
        output[row * 4 + 3] = reinterpret_cast<const float *>(&current.position)[row] - point[row];
    }
}
float *__fastcall SkinPaletteHook(void *instance, void *) {
    CallbackScope callback;
    float *result = originalSkinPalette(instance);
    BoneFloatingState floating;
    floating.Save();
    const auto caller = reinterpret_cast<std::uintptr_t>(__builtin_return_address(0)) - image;
    const auto written = ffvr::character::Palette(result, BuildSkinPalette, caller == 0x2180B9);
    static unsigned diagnostic = 0;
    const unsigned marker = (caller == 0x2180B9   ? 1u
                             : caller == 0x217668 ? 2u
                             : caller == 0x25BE16 ? 4u
                                                  : 8u)
                            << (written >= 0 ? 4 : 0);
    if (ffvr::character::ObservedPalette(result, 48) && !(diagnostic & marker)) {
        diagnostic |= marker;
        char detail[160]{};
        std::snprintf(
            detail, sizeof(detail),
            "character palette callerRva=%08lx matricesWritten=%d instance=%08lx palette=%08lx",
            static_cast<unsigned long>(reinterpret_cast<std::uintptr_t>(__builtin_return_address(0)) - image),
            written, reinterpret_cast<unsigned long>(instance), reinterpret_cast<unsigned long>(result));
        Log(detail);
    }
    floating.Restore();
    return result;
}
void __fastcall BoneFinishHook(void *modifier, void *, ffvr::character::Bone *bones, std::uint32_t primitive,
                               void *actor) {
    CallbackScope callback;
    BoneFloatingState floating;
    floating.Save();
    ffvr::character::BeforeFinish(bones);
    floating.Restore();
    originalBoneFinish(modifier, bones, primitive, actor);
    floating.Save();
    ffvr::character::Finish(modifier, bones, primitive, actor);
    floating.Restore();
}
} // namespace
extern "C" void __cdecl FFVRCameraApply(const std::uint32_t *saved) {
    CallbackScope callback;
    if (!active.load(std::memory_order_acquire))
        return;
    // pushad order: EDI, ESI, EBP, ESP, EBX, EDX, ECX, EAX; flags follow.
    const std::uintptr_t frame = saved[2], source = saved[4];
    float rows[9]{}, position[3]{};
    std::uintptr_t route = 0, actor = 0;
    Pose player, result;
    bool accepted =
        ReadBytes(frame - 0x44, rows, sizeof(rows)) && ReadBytes(frame - 0x20, position, sizeof(position));
    const Pose original{{rows[0], rows[1], rows[2]},
                        {rows[3], rows[4], rows[5]},
                        {rows[6], rows[7], rows[8]},
                        {position[0], position[1], position[2]}};
    ffvr::TrackingPose sample{};
    // Observe availability even in Menu. This read-only witness does not
    // authorize a camera write; a fresh focused host request is still required.
    const bool candidate = accepted && PlayerAnchor(source, player, route, actor);
    cameraTick = GetTickCount();
    cameraCandidate = candidate;
    if (candidate)
        candidateTick = cameraTick.load();
    if (candidate) {
        ffvr::character::Observe(image, actor, player);
        ffvr::character::Research(image, actor, source, route, player, original);
    }
    // The explicit host context also gates origin-based first person: an intro
    // can use the same FFCamera1 route as gameplay. Native type alone is not a
    // gameplay witness. A stale, unfocused or menu sample never changes pose.
    if (!accepted)
        ++badPose;
    else if (!GameplaySample(sample)) {
        accepted = false;
        ++noGameplay;
    } else if (!candidate) {
        accepted = false;
        ++noPlayer;
    }
    if (accepted) {
        result = original;
        if (firstPerson) {
            Vec3 anatomical;
            if (ffvr::character::EyeAnchor(actor, player, anatomical))
                result.position = anatomical;
            else if (!FirstPerson(original, player, eyeHeight, result)) {
                accepted = false;
                ++badPose;
            }
        }
    }
    const bool stereo = accepted && StereoRequest(sample);
    Lens lens, otherLens;
    bool stereoValid = stereo && Tangents(sample.eyes[sample.requestedEye].fov, lens) &&
                       Tangents(sample.eyes[1 - sample.requestedEye].fov, otherLens);
    const bool tracked =
        accepted && (useTracking || bodyTurn) && Tracking(result, original, actor, sample, stereoValid);
    if (stereoValid && !tracked) {
        accepted = false;
        ++trackingRejected;
    }
    if (accepted) {
        const float changed[9] = {result.forward.x, result.forward.y, result.forward.z,
                                  result.up.x,      result.up.y,      result.up.z,
                                  result.right.x,   result.right.y,   result.right.z};
        const float changedPosition[3] = {result.position.x, result.position.y, result.position.z};
        // Only known stack locals are changed. The original native pose setter
        // then updates native camera state through the game's own ABI.
        std::memcpy(reinterpret_cast<void *>(frame - 0x44), changed, sizeof(changed));
        std::memcpy(reinterpret_cast<void *>(frame - 0x20), changedPosition, sizeof(changedPosition));
    } else {
        AcquireSRWLockExclusive(&referenceLock);
        referenceValid = false;
        ReleaseSRWLockExclusive(&referenceLock);
        ffvr::character::Publish({});
        movementValid = false;
    }
    EyeFrame next;
    std::uintptr_t renderCamera = 0, helper = 0, helperTable = 0, helperOwner = 0;
    static unsigned helperDiagnostic = 0;
    if (accepted && helperDiagnostic++ < 4) {
        std::uintptr_t candidate = 0, table = 0, owner = 0, cached = 0;
        float minimum = 0, maximum = 0;
        Read(route + 0x471, candidate);
        Read(candidate, table);
        Read(candidate + 0x44, owner);
        Read(actor + 0x85A, cached);
        Read(candidate + 0xA96, minimum);
        Read(candidate + 0xA9A, maximum);
        char detail[256]{};
        std::snprintf(detail, sizeof(detail),
                      "aim ownership route=%08lx helper=%08lx table=%08lx owner=%08lx actor=%08lx "
                      "cached=%08lx limits=(%.5f,%.5f)",
                      static_cast<unsigned long>(route), static_cast<unsigned long>(candidate),
                      static_cast<unsigned long>(table), static_cast<unsigned long>(owner),
                      static_cast<unsigned long>(actor), static_cast<unsigned long>(cached), double(minimum),
                      double(maximum));
        Log(detail);
    }
    if (accepted && Read(route + 0x471, helper) && Read(helper, helperTable) &&
        helperTable == image + kHelperVtable && Read(helper + 0x44, helperOwner) && helperOwner == actor) {
        AcquireSRWLockExclusive(&referenceLock);
        ownedHelper = helper;
        ownedActor = actor;
        ownedTick = GetTickCount();
        ReleaseSRWLockExclusive(&referenceLock);
    } else {
        AcquireSRWLockExclusive(&referenceLock);
        ownedHelper = ownedActor = 0;
        ReleaseSRWLockExclusive(&referenceLock);
    }
    if (accepted && helper && helperOwner == actor)
        ApplyLook(reinterpret_cast<void *>(helper));
    if (accepted) {
        AcquireSRWLockShared(&referenceLock);
        const auto input = GetTickCount() - logicalLookTick < 150 ? logicalLook : original;
        ReleaseSRWLockShared(&referenceLock);
        float yaw = 0;
        const bool valid = ffvr::character::MovementHeading(result, input, yaw);
        if (valid)
            movementYaw = yaw;
        movementValid = valid;
    }
    std::uint32_t renderFlags = 0;
    std::uintptr_t renderTable = 0;
    if (accepted && stereoValid && Read(static_cast<std::uintptr_t>(saved[0]) + 0x44, renderCamera) &&
        Read(renderCamera, renderTable) &&
        (renderTable == image + kBaseVtable || renderTable == image + kFFVtable) &&
        Read(renderCamera + 0x48, renderFlags) && Write(renderCamera + 0x48, renderFlags | 2u)) {
        next.camera = renderCamera;
        next.controller = saved[0];
        next.lens = lens;
        next.pose = result;
        next.root = player;
        next.actor = actor;
        next.visibilityLens = {std::min(lens.left, otherLens.left), std::max(lens.right, otherLens.right),
                               std::max(lens.up, otherLens.up), std::min(lens.down, otherLens.down)};
        next.metadata = {sample.requestedEye, ffvr::kCaptureCameraApplied, sample.pairId,
                         sample.requestId,    sample.renderSampleId,       sample.requestTick,
                         sample.renderWidth,  sample.renderHeight};
    }
    AcquireSRWLockExclusive(&frameLock);
    eyeFrame = next;
    ReleaseSRWLockExclusive(&frameLock);
    AcquireSRWLockExclusive(&statsLock);
    ++stats.observed;
    if (accepted)
        ++stats.applied;
    else
        ++stats.rejected;
    if (tracked)
        ++stats.tracked;
    stats.source = static_cast<std::uint32_t>(source);
    stats.route = static_cast<std::uint32_t>(route);
    stats.actor = static_cast<std::uint32_t>(actor);
    for (unsigned i = 0; i < 3; ++i)
        stats.nativePosition[i] = position[i];
    stats.eyePosition[0] = accepted ? result.position.x : position[0];
    stats.eyePosition[1] = accepted ? result.position.y : position[1];
    stats.eyePosition[2] = accepted ? result.position.z : position[2];
    ReleaseSRWLockExclusive(&statsLock);
}
namespace FFVRNativeCamera {
void BackgroundParameters() {
    static std::atomic<bool> done{false};
    if (done.load())
        return;
    wchar_t background[2]{};
    if (GetEnvironmentVariableW(L"FFVR_BACKGROUND_TEST", background, 2) == 1 && background[0] == L'1') {
        std::uintptr_t engine = 0, table = 0, get = 0;
        if (Read(image + 0x30039C, engine) && Read(engine, table) && Read(table + 0x5C, get) &&
            get == image + 0x2CE70) {
            using GetParameter = bool(__thiscall *)(void *, const char *, const char **);
            for (const char *key :
                 {"DefaultScene", "SavePath", "SoundDll", "Window", "Resolution", "DisableConfig"}) {
                const char *value = nullptr;
                char text[256]{};
                char detail[320]{};
                const bool found =
                    reinterpret_cast<GetParameter>(get)(reinterpret_cast<void *>(engine), key, &value);
                if (found && value) {
                    for (unsigned i = 0; i < sizeof(text) - 1; ++i) {
                        if (!Read(reinterpret_cast<std::uintptr_t>(value) + i, text[i]) || !text[i])
                            break;
                    }
                }
                std::snprintf(detail, sizeof(detail), "isolated boot parameter %s=%s", key,
                              found ? text : "<unset>");
                Log(detail);
            }
            done.store(true);
        }
    }
}
bool Initialize(const wchar_t *iniPath, Logger log) {
    logger = log;
    diagnosticMapping.Open(GetCurrentProcessId(), true);
    firstPerson = GetPrivateProfileIntW(L"Camera", L"FirstPerson", 1, iniPath) != 0;
    useTracking = GetPrivateProfileIntW(L"Camera", L"Tracking", 1, iniPath) != 0;
    bodyTurn = GetPrivateProfileIntW(L"Camera", L"BodyTurn", 1, iniPath) != 0;
    controllerAim = GetPrivateProfileIntW(L"Camera", L"ControllerAim", 1, iniPath) != 0;
    muzzleReticle = GetPrivateProfileIntW(L"Camera", L"MuzzleReticle", 1, iniPath) != 0;
    wchar_t handMode[32]{};
    GetPrivateProfileStringW(L"VR", L"HandMode", L"Native", handMode, 32, iniPath);
    const bool characterHands = GetPrivateProfileIntW(L"VR", L"Hands", 1, iniPath) != 0 &&
                                _wcsicmp(handMode, L"DiagnosticProxies") != 0;
    ffvr::character::Configure(characterHands, GetPrivateProfileIntW(L"Camera", L"HideHead", 1, iniPath) != 0,
                               GetPrivateProfileIntW(L"Camera", L"StabilizeHead", 0, iniPath) != 0);
    eyeHeight = Setting(iniPath, L"EyeHeight", 165, 0, 250);
    units = Setting(iniPath, L"UnitsPerMeter", 100, 1, 1000);
    if (!firstPerson && !useTracking && !bodyTurn) {
        Log("disabled by settings");
        return false;
    }
    image = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    if (!HashGame() || !Bytes(image + kPoseSeam, kSeamBytes) || !Bytes(image + kGetPose, kGetterBytes) ||
        !Bytes(image + kFindRoute, kRouteBytes) || !Bytes(image + kFrustum, kFrustumBytes) ||
        !Bytes(image + kProjection, kProjectionBytes) || !Bytes(image + kAim, kAimBytes) ||
        !Bytes(image + kWorldProjection, kWorldProjectionBytes) ||
        !Bytes(image + kBoneFinish, kBoneFinishBytes) || !Bytes(image + kSkinPalette, kSkinPaletteBytes) ||
        !Bytes(image + kWeaponTarget, kWeaponTargetBytes) ||
        !Bytes(image + kGeometryPose, kGeometryPoseBytes) ||
        !Bytes(image + kAttachmentBone, kAttachmentBoneBytes)) {
        Log("unsupported executable fingerprint/signature; native camera pass-through");
        return false;
    }
    stats.supported = true;
    const std::uint32_t rvas[] = {kPoseSeam,   kFrustum,     kProjection,   kAim,           kWorldProjection,
                                  kBoneFinish, kSkinPalette, kWeaponTarget, kAttachmentBone};
    void *detours[] = {
        reinterpret_cast<void *>(&FFVRCameraHook),      reinterpret_cast<void *>(&FrustumHook),
        reinterpret_cast<void *>(&ProjectionHook),      reinterpret_cast<void *>(&AimHook),
        reinterpret_cast<void *>(&WorldProjectionHook), reinterpret_cast<void *>(&BoneFinishHook),
        reinterpret_cast<void *>(&SkinPaletteHook),     reinterpret_cast<void *>(&WeaponTargetHook),
        reinterpret_cast<void *>(&AttachmentBoneHook)};
    void **originals[] = {&FFVRCameraTrampoline,
                          reinterpret_cast<void **>(&originalFrustum),
                          reinterpret_cast<void **>(&originalProjection),
                          reinterpret_cast<void **>(&originalAim),
                          reinterpret_cast<void **>(&originalWorldProjection),
                          reinterpret_cast<void **>(&originalBoneFinish),
                          reinterpret_cast<void **>(&originalSkinPalette),
                          reinterpret_cast<void **>(&originalWeaponTarget),
                          reinterpret_cast<void **>(&originalAttachmentBone)};
    constexpr unsigned hookCount = sizeof(rvas) / sizeof(*rvas);
    unsigned created = 0;
    for (; created < hookCount; ++created) {
        const auto status = MH_CreateHook(reinterpret_cast<void *>(image + rvas[created]), detours[created],
                                          originals[created]);
        if (status != MH_OK) {
            for (unsigned j = 0; j < created; ++j)
                MH_RemoveHook(reinterpret_cast<void *>(image + rvas[j]));
            Log("native camera/aim hook creation failed", status);
            return false;
        }
    }
    active.store(true, std::memory_order_release);
    for (unsigned i = 0; i < hookCount; ++i) {
        const auto status = MH_EnableHook(reinterpret_cast<void *>(image + rvas[i]));
        if (status != MH_OK) {
            active.store(false);
            for (unsigned j = 0; j < i; ++j)
                MH_DisableHook(reinterpret_cast<void *>(image + rvas[j]));
            while (callbacks.load(std::memory_order_acquire))
                Sleep(1);
            Log("native camera/aim hook enable failed; disabled detours retained", status);
            return false;
        }
    }
    AcquireSRWLockExclusive(&statsLock);
    stats.installed = true;
    ReleaseSRWLockExclusive(&statsLock);
    Log("GOG native pose/frustum/projection/aim hooks installed; runtime validation pending",
        firstPerson ? 1 : 0);
    return true;
}
void Stop() {
    if (!stats.installed)
        return;
    active.store(false, std::memory_order_release);
    for (const auto rva : {kPoseSeam, kFrustum, kProjection, kAim, kWorldProjection, kBoneFinish,
                           kSkinPalette, kWeaponTarget, kAttachmentBone}) {
        const auto disabled = MH_DisableHook(reinterpret_cast<void *>(image + rva));
        if (disabled != MH_OK && disabled != MH_ERROR_DISABLED)
            Log("native hook disable failed; inactive detour retained", disabled);
    }
    while (callbacks.load(std::memory_order_acquire))
        Sleep(1);
    NativeCrosshair(false);
    ffvr::character::Publish({});
    ffvr::character::EndFrame();
    CloseTracking();
    ClearEye();
    AcquireSRWLockExclusive(&statsLock);
    stats.installed = false;
    ReleaseSRWLockExclusive(&statsLock);
    // Like the probe's other hooks, the trampoline remains resident until exit.
}
Stats GetStats() {
    AcquireSRWLockShared(&statsLock);
    auto copy = stats;
    ReleaseSRWLockShared(&statsLock);
    copy.projections = projectionChanges.load();
    copy.visibility = visibilityChanges.load();
    copy.aim = aimChanges.load();
    copy.projectionRejected = projectionRejected.load();
    copy.noGameplay = noGameplay.load();
    copy.noPlayer = noPlayer.load();
    copy.badPose = badPose.load();
    copy.trackingRejected = trackingRejected.load();
    return copy;
}
RenderMetadata GetRenderMetadata() {
    const auto eye = CurrentEye();
    auto result = eye.metadata;
    ffvr::combat::Frame weapon;
    if (muzzleReticle && controllerAim && eye.worldBuilt && ffvr::combat::Current(weapon) &&
        weapon.actor == eye.actor) {
        if (ffvr::character::MuzzleMarker(eye.pose, eye.eyeWorld, weapon.origin, weapon.direction,
                                          result.reticle))
            result.flags |= ffvr::kCaptureMuzzleReticle;
    }
    return result;
}
bool OwnsSkinConstants(const void *data, unsigned bytes) {
    return ffvr::character::ObservedPalette(data, bytes);
}
bool SkinDrawCaller(std::uintptr_t caller) { return active.load() && caller == image + 0x218397; }
std::uint64_t SkinIdentity() { return ffvr::character::SkinIdentity(); }
void SkinPassResult(std::uint64_t draws, std::uint64_t failures) {
    skinDraws = draws;
    skinFailures = failures;
}
bool SkinView(float *matrix, std::uint64_t &request, float *projection) {
    const auto current = CurrentEye();
    constexpr unsigned mask = ffvr::kCaptureCameraApplied | ffvr::kCaptureProjectionApplied;
    if (!firstPerson || !current.worldBuilt || (current.metadata.flags & mask) != mask ||
        GetTickCount() - current.metadata.requestTick > 150 || !ffvr::character::SkinReady(current.actor))
        return false;
    if (!ffvr::character::ModelToClip(current.root, current.pose, current.eyeWorld, matrix))
        return false;
    if (projection)
        std::copy_n(current.eyeWorld, 16, projection);
    request = current.metadata.requestId;
    return true;
}
void EndFrame() {
    NativeCrosshair(active.load() && muzzleReticle && controllerAim &&
                    (CurrentEye().metadata.flags & ffvr::kCaptureCameraApplied));
    static unsigned combatFrames = 0;
    if (++combatFrames % 120 == 0) {
        ffvr::combat::Frame weapon;
        ffvr::combat::Current(weapon);
        char detail[300]{};
        std::snprintf(detail, sizeof(detail),
                      "weapon targetCalls=%llu targets=%llu poseCalls=%llu poses=%llu rejected=%llu "
                      "actor=%08lx weapon=%08lx geometry=%08lx",
                      static_cast<unsigned long long>(ffvr::combat::targetCalls),
                      static_cast<unsigned long long>(ffvr::combat::targets),
                      static_cast<unsigned long long>(ffvr::combat::poseCalls),
                      static_cast<unsigned long long>(ffvr::combat::poses),
                      static_cast<unsigned long long>(ffvr::combat::rejected),
                      static_cast<unsigned long>(weapon.actor), static_cast<unsigned long>(weapon.weapon),
                      static_cast<unsigned long>(weapon.geometry));
        Log(detail);
    }
    ffvr::character::EndFrame();
    const auto counters = GetStats();
    ffvr::diagnostics::State diagnostic{};
    const auto character = ffvr::character::Stats();
    diagnostic.tick = GetTickCount();
    diagnostic.cameraTick = cameraTick.load();
    diagnostic.candidateTick = candidateTick.load();
    diagnostic.flags = (counters.supported ? ffvr::diagnostics::Supported : 0u) |
                       (counters.installed ? ffvr::diagnostics::Installed : 0u) |
                       (cameraCandidate.load() ? ffvr::diagnostics::CameraCandidate : 0u);
    diagnostic.source = counters.source;
    diagnostic.route = counters.route;
    diagnostic.actor = counters.actor;
    diagnostic.trackingGate = trackingGate.load();
    diagnostic.trackingFlags = trackingFlags.load();
    diagnostic.trackingAgeMs = trackingAge.load();
    diagnostic.trackingHostPid = trackingHost.load();
    diagnostic.observed = counters.observed;
    diagnostic.applied = counters.applied;
    diagnostic.tracked = counters.tracked;
    diagnostic.projection = counters.projections;
    diagnostic.visibility = counters.visibility;
    diagnostic.aim = counters.aim;
    diagnostic.aimCalls = aimCalls.load();
    std::copy_n(counters.nativePosition, 3, diagnostic.nativePosition);
    std::copy_n(counters.eyePosition, 3, diagnostic.eyePosition);
    diagnostic.rigCalls = character.calls;
    diagnostic.rigApplied[0] = character.arms[0];
    diagnostic.rigApplied[1] = character.arms[1];
    diagnostic.rigRejected = character.rejected;
    diagnostic.headAnchors = character.headAnchors;
    diagnostic.headHidden = character.headHidden;
    diagnostic.movementYaw = movementYaw.load();
    diagnostic.nativeLookYaw = nativeLookYaw.load();
    diagnostic.rootPosition[0] = character.root.x;
    diagnostic.rootPosition[1] = character.root.y;
    diagnostic.rootPosition[2] = character.root.z;
    diagnostic.eyeAnchor[0] = character.eye.x;
    diagnostic.eyeAnchor[1] = character.eye.y;
    diagnostic.eyeAnchor[2] = character.eye.z;
    diagnostic.bones = character.count;
    diagnostic.headBone = character.head;
    diagnostic.skinPalettes = character.palettes;
    diagnostic.weaponTargetCalls = ffvr::combat::targetCalls.load();
    diagnostic.weaponTargets = ffvr::combat::targets.load();
    diagnostic.weaponPoseCalls = ffvr::combat::poseCalls.load();
    diagnostic.weaponPoses = ffvr::combat::poses.load();
    diagnostic.weaponRejected = ffvr::combat::rejected.load();
    diagnostic.skinDraws = static_cast<std::uint32_t>(std::min<std::uint64_t>(skinDraws.load(), 0xFFFFFFFFu));
    if (skinFailures.load())
        diagnostic.flags |= ffvr::diagnostics::SkinPassFailed;
    ffvr::combat::Frame calibration;
    if (ffvr::combat::Current(calibration) && calibration.calibrated)
        diagnostic.flags |= ffvr::diagnostics::WeaponCalibrated;
    if (movementValid.load())
        diagnostic.flags |= ffvr::diagnostics::MovementBasis;
    diagnosticMapping.Write(diagnostic);
    wchar_t combatTest[2]{}, backgroundTest[2]{}, desktop[128]{};
    DWORD desktopBytes = 0;
    if (GetEnvironmentVariableW(L"FFVR_COMBAT_TEST", combatTest, 2) == 1 && combatTest[0] == L'1' &&
        GetEnvironmentVariableW(L"FFVR_BACKGROUND_TEST", backgroundTest, 2) == 1 &&
        backgroundTest[0] == L'1' &&
        GetUserObjectInformationW(GetThreadDesktop(GetCurrentThreadId()), UOI_NAME, desktop, sizeof(desktop),
                                  &desktopBytes) &&
        !std::wcsncmp(desktop, L"FFVR-Test-", 10)) {
        const auto tick =
            reinterpret_cast<void (*)()>(GetProcAddress(GetModuleHandleW(L"d3d8.dll"), "FFVR_TestInputTick"));
        if (tick)
            tick();
    }
    const auto current = CurrentEye();
    ClearEye();
    if (!active.load())
        return;
    BackgroundParameters();
    // Do not leave the wider native lens in a paused/menu camera after the
    // gameplay lease expires. Restore through the same verified native ABI.
    std::uintptr_t cameraTable = 0, currentCamera = 0, geometry = 0, rendererTable = 0;
    if (current.visibility && current.camera && Read(current.controller + 0x44, currentCamera) &&
        currentCamera == current.camera && Read(current.camera, cameraTable) &&
        (cameraTable == image + kBaseVtable || cameraTable == image + kFFVtable) &&
        Read(current.camera + 8, geometry) && geometry)
        originalFrustum(reinterpret_cast<void *>(current.camera), current.originalFov, current.originalNear,
                        current.originalFar, current.originalWidth, current.originalHeight,
                        current.originalScale);
    float cached[16]{};
    if (current.restoreProjection && current.renderer && Read(current.renderer, rendererTable) &&
        rendererTable == image + 0x2BC894 && ReadBytes(current.renderer + 0x142A, cached, sizeof(cached)) &&
        std::memcmp(cached, current.eyeProjection, sizeof(cached)) == 0)
        originalProjection(reinterpret_cast<void *>(current.renderer), current.originalProjection);
}
} // namespace FFVRNativeCamera
