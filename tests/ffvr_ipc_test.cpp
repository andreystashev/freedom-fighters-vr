#include "../src/ffvr_ipc.hpp"
#include <array>
#include <cstdio>
#include <cstring>
#include <string>

int wmain(int argc, wchar_t **argv) {
    constexpr unsigned width = 64, height = 36, bytes = width * height * 4;
    const bool writer = argc == 3 && std::wcscmp(argv[1], L"--writer") == 0;
    const DWORD pid = writer ? std::wcstoul(argv[2], nullptr, 10) : GetCurrentProcessId();
    wchar_t name[96]{};
    ffvr::MappingName(name, 96, pid);
    HANDLE map = writer ? OpenFileMappingW(FILE_MAP_ALL_ACCESS, FALSE, name)
                        : CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0,
                                             ffvr::kMappingBytes, name);
    if (!map)
        return 1;
    auto *shared =
        static_cast<ffvr::SharedFrame *>(MapViewOfFile(map, FILE_MAP_ALL_ACCESS, 0, 0, ffvr::kMappingBytes));
    if (!shared)
        return 2;
    ffvr::TrackingName(name, 96, pid);
    HANDLE trackMap = writer ? OpenFileMappingW(FILE_MAP_ALL_ACCESS, FALSE, name)
                             : CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0,
                                                  sizeof(ffvr::SharedTracking), name);
    if (!trackMap)
        return 3;
    auto *tracking = static_cast<ffvr::SharedTracking *>(
        MapViewOfFile(trackMap, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(ffvr::SharedTracking)));
    if (!tracking)
        return 4;
    auto &h = shared->header;
    if (writer) {
        if (!ffvr::ValidHeader(h, pid) || !ffvr::ValidTracking(*tracking, pid))
            return 5;
        for (unsigned i = 1; i <= 10000; ++i) {
            InterlockedIncrement(&h.sequence);
            MemoryBarrier();
            h.frameId = i;
            h.frameTick = i;
            h.width = width;
            h.height = height;
            h.stride = width * 4;
            h.eyeIndex = i & 1;
            h.pairId = (1ULL << 40) | i;
            h.requestId = (1ULL << 41) | i;
            h.sampleId = (1ULL << 42) | i;
            h.requestTick = i;
            h.captureFlags = 3;
            std::memset(shared->pixels, static_cast<unsigned char>(i), bytes);
            MemoryBarrier();
            InterlockedIncrement(&h.sequence);
            ffvr::TrackingPose pose{};
            pose.tick = i;
            pose.recenterId = i;
            pose.flags = ffvr::kOrientationValid;
            for (float &q : pose.orientation)
                q = float(i);
            for (float &p : pose.position)
                p = float(i);
            pose.turnYaw = float(i);
            for (auto &hand : pose.hands) {
                hand.gripFlags = hand.aimFlags = i;
                for (float &q : hand.grip.orientation)
                    q = float(i);
                for (float &p : hand.grip.position)
                    p = float(i);
                for (float &q : hand.aim.orientation)
                    q = float(i);
                for (float &p : hand.aim.position)
                    p = float(i);
                hand.trigger = hand.squeeze = float(i);
            }
            for (auto &eye : pose.eyes) {
                for (float &q : eye.pose.orientation)
                    q = float(i);
                for (float &p : eye.pose.position)
                    p = float(i);
                for (float &fov : eye.fov)
                    fov = float(i);
            }
            pose.predictedDisplayTime = (1LL << 45) | i;
            pose.sampleId = (1ULL << 46) | i;
            pose.renderPredictedDisplayTime = (1LL << 47) | i;
            pose.renderSampleId = (1ULL << 48) | i;
            pose.pairId = (1ULL << 40) | i;
            pose.requestId = (1ULL << 41) | i;
            pose.requestedEye = i & 1;
            pose.renderWidth = width;
            pose.renderHeight = height;
            pose.renderTurnYaw = float(i);
            ffvr::WriteTracking(*tracking, pose);
            SwitchToThread();
        }
    } else {
        if (argc != 2)
            return 6;
        std::memset(shared, 0, sizeof(*shared));
        h.magic = ffvr::kMagic;
        h.version = ffvr::kVersion;
        h.headerBytes = sizeof(h);
        h.mappingBytes = ffvr::kMappingBytes;
        h.gamePid = pid;
        std::memset(tracking, 0, sizeof(*tracking));
        tracking->magic = ffvr::kTrackingMagic;
        tracking->version = ffvr::kVersion;
        tracking->bytes = sizeof(*tracking);
        tracking->gamePid = pid;
        std::wstring command = L"\"" + std::wstring(argv[1]) + L"\" --writer " + std::to_wstring(pid);
        STARTUPINFOW start{};
        start.cb = sizeof(start);
        PROCESS_INFORMATION child{};
        if (!CreateProcessW(argv[1], command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr,
                            nullptr, &start, &child))
            return 7;
        unsigned accepted = 0, poses = 0;
        bool valid = true;
        std::array<unsigned char, bytes> pixels{};
        const DWORD began = GetTickCount();
        while (WaitForSingleObject(child.hProcess, 0) == WAIT_TIMEOUT && GetTickCount() - began < 15000) {
            const LONG seq = InterlockedCompareExchange(&h.sequence, 0, 0);
            if (!(seq & 1)) {
                const auto id = h.frameId;
                const auto w = h.width, hh = h.height, stride = h.stride;
                const auto eye = h.eyeIndex;
                const auto pair = h.pairId, request = h.requestId, sample = h.sampleId;
                std::memcpy(pixels.data(), shared->pixels, bytes);
                MemoryBarrier();
                if (id && seq == InterlockedCompareExchange(&h.sequence, 0, 0)) {
                    ++accepted;
                    if (w != width || hh != height || stride != width * 4)
                        valid = false;
                    if (eye != (id & 1) || pair != ((1ULL << 40) | id) || request != ((1ULL << 41) | id) ||
                        sample != ((1ULL << 42) | id))
                        valid = false;
                    for (auto pixel : pixels)
                        if (pixel != static_cast<unsigned char>(id))
                            valid = false;
                }
            }
            ffvr::TrackingPose pose{};
            if (ffvr::ReadTracking(*tracking, pose) && pose.tick) {
                ++poses;
                if (pose.tick != pose.recenterId || pose.turnYaw != float(pose.tick))
                    valid = false;
                for (auto q : pose.orientation)
                    if (q != float(pose.tick))
                        valid = false;
                for (auto p : pose.position)
                    if (p != float(pose.tick))
                        valid = false;
                for (const auto &hand : pose.hands) {
                    if (hand.gripFlags != pose.tick || hand.aimFlags != pose.tick ||
                        hand.trigger != float(pose.tick) || hand.squeeze != float(pose.tick))
                        valid = false;
                    for (auto q : hand.grip.orientation)
                        if (q != float(pose.tick))
                            valid = false;
                    for (auto p : hand.grip.position)
                        if (p != float(pose.tick))
                            valid = false;
                    for (auto q : hand.aim.orientation)
                        if (q != float(pose.tick))
                            valid = false;
                    for (auto p : hand.aim.position)
                        if (p != float(pose.tick))
                            valid = false;
                }
                for (const auto &eye : pose.eyes) {
                    for (auto q : eye.pose.orientation)
                        if (q != float(pose.tick))
                            valid = false;
                    for (auto p : eye.pose.position)
                        if (p != float(pose.tick))
                            valid = false;
                    for (auto fov : eye.fov)
                        if (fov != float(pose.tick))
                            valid = false;
                }
                if (pose.predictedDisplayTime != ((1LL << 45) | pose.tick) ||
                    pose.sampleId != ((1ULL << 46) | pose.tick) ||
                    pose.renderPredictedDisplayTime != ((1LL << 47) | pose.tick) ||
                    pose.renderSampleId != ((1ULL << 48) | pose.tick) ||
                    pose.requestedEye != (pose.tick & 1) || pose.renderTurnYaw != float(pose.tick))
                    valid = false;
            }
        }
        DWORD code = 1;
        GetExitCodeProcess(child.hProcess, &code);
        CloseHandle(child.hThread);
        CloseHandle(child.hProcess);
        std::printf(
            "IPC x64 reader/x86 writer: frames=%u poses=%u child=%lu coherent=%s header=%zu tracking=%zu\n",
            accepted, poses, code, valid ? "yes" : "no", sizeof(h), sizeof(*tracking));
        if (!valid || !accepted || !poses || code)
            return 8;
    }
    UnmapViewOfFile(tracking);
    CloseHandle(trackMap);
    UnmapViewOfFile(shared);
    CloseHandle(map);
    return 0;
}
