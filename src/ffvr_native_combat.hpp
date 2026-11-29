#pragma once
#include <windows.h>
#include <cstdint>
#include <atomic>
#include "ffvr_character_math.hpp"
#include "ffvr_ipc.hpp"
namespace ffvr::combat {
using namespace camera;
struct Frame {
    std::uintptr_t actor = 0, weapon = 0, geometry = 0;
    DWORD tick = 0;
    Pose wrist{};
    Vec3 origin{}, direction{};
    bool valid = false, fire = false, calibrated = false;
};
inline SRWLOCK lock = SRWLOCK_INIT;
inline Frame frame;
inline std::atomic<std::uint64_t> targets{0}, poses{0}, rejected{0}, targetCalls{0}, poseCalls{0};
inline void Publish(const Frame &value) {
    AcquireSRWLockExclusive(&lock);
    frame = value;
    ReleaseSRWLockExclusive(&lock);
}
inline bool Current(Frame &out) {
    AcquireSRWLockShared(&lock);
    out = frame;
    ReleaseSRWLockShared(&lock);
    return out.valid && out.actor && GetTickCount() - out.tick <= 150;
}
inline bool AimTarget(const Frame &source, Vec3 &target) {
    Vec3 direction;
    if (!source.valid || !Finite(source.origin) || !character::Unit(source.direction, direction))
        return false;
    target = Add(source.origin, Scale(direction, 100000.f));
    return Finite(target);
}
} // namespace ffvr::combat
