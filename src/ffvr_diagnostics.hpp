#pragma once
#include <windows.h>
#include <cstdint>
#include <cwchar>
namespace ffvr::diagnostics {
constexpr std::uint32_t kMagic = 0x44464656, kVersion = 3;
enum Flags : std::uint32_t {
    Supported = 1,
    Installed = 2,
    CameraCandidate = 4,
    MovementBasis = 8,
    SkinPassFailed = 16,
    WeaponCalibrated = 32
};
enum TrackingGate : std::uint32_t {
    NoMapping,
    BadMapping,
    UnstablePacket,
    MenuContext,
    Unfocused,
    MissingHost,
    StalePacket,
    Accepted
};
inline const char *GateName(std::uint32_t gate) {
    constexpr const char *names[] = {"no_mapping",  "bad_mapping",  "unstable_packet", "menu_context",
                                     "not_focused", "missing_host", "stale_packet",    "accepted"};
    return gate < 8 ? names[gate] : "unknown";
}
struct alignas(8) State {
    std::uint32_t tick = 0, flags = 0, cameraTick = 0, candidateTick = 0;
    std::uint32_t source = 0, route = 0, actor = 0, trackingGate = NoMapping;
    std::uint32_t trackingFlags = 0, trackingAgeMs = 0, trackingHostPid = 0, skinDraws = 0;
    std::uint64_t observed = 0, applied = 0, tracked = 0, projection = 0, visibility = 0, aim = 0,
                  aimCalls = 0;
    float nativePosition[3]{}, eyePosition[3]{};
    std::uint64_t rigCalls = 0, rigApplied[2]{}, rigRejected = 0, headAnchors = 0, headHidden = 0;
    float movementYaw = 0, nativeLookYaw = 0, rootPosition[3]{}, eyeAnchor[3]{};
    std::uint32_t bones = 0, headBone = 0;
    std::uint64_t skinPalettes = 0;
    std::uint64_t weaponTargetCalls = 0, weaponTargets = 0, weaponPoseCalls = 0, weaponPoses = 0,
                  weaponRejected = 0;
};
struct alignas(8) Shared {
    std::uint32_t magic, version, bytes, gamePid;
    volatile LONG sequence;
    std::uint32_t reserved;
    State state;
};
static_assert(sizeof(State) == 264 && sizeof(Shared) == 288, "Diagnostics x86/x64 ABI");
inline void Name(wchar_t *out, std::size_t count, DWORD pid) {
    std::swprintf(out, count, L"Local\\FreedomFightersVR-Diagnostics-%lu", pid);
}
class Mapping {
    HANDLE handle = nullptr;
    Shared *shared = nullptr;
    DWORD owner = 0;
    bool writable = false;
    State lastCurrent{};
    bool haveCurrent = false;

  public:
    ~Mapping() {
        if (shared)
            UnmapViewOfFile(shared);
        if (handle)
            CloseHandle(handle);
    }
    Mapping() = default;
    Mapping(const Mapping &) = delete;
    Mapping &operator=(const Mapping &) = delete;
    bool Open(DWORD pid, bool create = false) {
        if (shared)
            return owner == pid;
        wchar_t name[128]{};
        Name(name, 128, pid);
        owner = pid;
        writable = create;
        handle = create ? CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, sizeof(Shared),
                                             name)
                        : OpenFileMappingW(FILE_MAP_READ, FALSE, name);
        if (!handle)
            return false;
        const bool existed = create && GetLastError() == ERROR_ALREADY_EXISTS;
        shared = static_cast<Shared *>(
            MapViewOfFile(handle, create ? FILE_MAP_ALL_ACCESS : FILE_MAP_READ, 0, 0, sizeof(Shared)));
        if (!shared) {
            CloseHandle(handle);
            handle = nullptr;
            return false;
        }
        if (create && !existed) {
            shared->magic = kMagic;
            shared->version = kVersion;
            shared->bytes = sizeof(Shared);
            shared->gamePid = pid;
        }
        return true;
    }
    void Write(const State &state) {
        if (!shared || !writable)
            return;
        InterlockedIncrement(&shared->sequence);
        MemoryBarrier();
        shared->state = state;
        MemoryBarrier();
        InterlockedIncrement(&shared->sequence);
    }
    bool Read(State &state, std::uint32_t now) {
        State copy;
        if (Copy(copy) && now - copy.tick < 2000) {
            state = copy;
            return true;
        }
        return false;
    }
    bool ReadCurrent(State &state) {
        if (!ValidHeader())
            return false;
        State copy;
        if (Copy(copy)) {
            lastCurrent = copy;
            haveCurrent = true;
        }
        // An in-flight writer does not invalidate the last coherent witness.
        // CameraReady still enforces its original 250 ms candidate limit.
        if (haveCurrent && GetTickCount() - lastCurrent.tick < 2000) {
            state = lastCurrent;
            return true;
        }
        return false;
    }

  private:
    bool ValidHeader() const {
        return shared && shared->magic == kMagic && shared->version == kVersion &&
               shared->bytes == sizeof(Shared) && shared->gamePid == owner;
    }
    bool Copy(State &state) {
        if (!ValidHeader())
            return false;
        for (unsigned i = 0; i < 3; ++i) {
            const LONG before = shared->sequence;
            MemoryBarrier();
            if (before & 1)
                continue;
            const auto copy = shared->state;
            MemoryBarrier();
            if (before == shared->sequence) {
                state = copy;
                return true;
            }
        }
        return false;
    }
};
inline bool CameraReady(const State &state, std::uint32_t now) {
    return (state.flags & (Supported | Installed | CameraCandidate)) ==
               (Supported | Installed | CameraCandidate) &&
           now - state.tick < 500 && now - state.candidateTick < 250;
}
} // namespace ffvr::diagnostics
