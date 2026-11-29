// Synthetic image publisher for a bounded OpenXR presentation smoke test.
// Does not launch, inspect, or inject a game and cannot emit controller input.
#include "../src/ffvr_ipc.hpp"
#include "../src/ffvr_diagnostics.hpp"
#include <cstdio>
#include <cstring>
#include <string>
#include <atomic>
#include <thread>

int wmain(int argc, wchar_t **argv) {
    if (argc < 2 || argc > 3) {
        std::fwprintf(stderr, L"Usage: ffvr-panel-fixture.exe path-to-FFVRHost.exe [--stereo|--no-eye]\n");
        return 2;
    }
    const bool automatic = argc == 3 && std::wcscmp(argv[2], L"--auto") == 0;
    const bool stereo = automatic || (argc == 3 && std::wcscmp(argv[2], L"--stereo") == 0);
    const bool noEye = argc == 3 && std::wcscmp(argv[2], L"--no-eye") == 0;
    if (argc == 3 && !stereo && !noEye)
        return 2;
    const DWORD pid = GetCurrentProcessId();
    wchar_t name[96]{};
    ffvr::MappingName(name, 96, pid);
    HANDLE mapping =
        CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, ffvr::kMappingBytes, name);
    if (!mapping || GetLastError() == ERROR_ALREADY_EXISTS)
        return 3;
    auto *shared = static_cast<ffvr::SharedFrame *>(
        MapViewOfFile(mapping, FILE_MAP_ALL_ACCESS, 0, 0, ffvr::kMappingBytes));
    if (!shared)
        return 4;
    std::memset(shared, 0, sizeof(*shared));
    auto &h = shared->header;
    h.magic = ffvr::kMagic;
    h.version = ffvr::kVersion;
    h.headerBytes = sizeof(h);
    h.mappingBytes = ffvr::kMappingBytes;
    h.gamePid = pid;
    ffvr::diagnostics::Mapping native;
    native.Open(pid, true);
    std::wstring command = L"\"" + std::wstring(argv[1]) + L"\" --game-pid " + std::to_wstring(pid) +
                           L" --smoke-seconds 10 --context " +
                           (automatic           ? L"auto"
                            : (stereo || noEye) ? L"gameplay"
                                                : L"menu");
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION host{};
    if (!CreateProcessW(argv[1], command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr,
                        &startup, &host))
        return 5;
    const DWORD began = GetTickCount();
    unsigned published = 0, eyes[2]{}, handPackets = 0;
    std::uint64_t previousRequest = 0;
    // Keep native availability independent of the slow CPU image publisher.
    std::atomic<bool> stopDiagnostic{false};
    std::thread diagnostic([&] {
        while (!stopDiagnostic.load()) {
            ffvr::diagnostics::State status{};
            status.tick = GetTickCount();
            status.flags = ffvr::diagnostics::Supported | ffvr::diagnostics::Installed;
            if (!automatic || GetTickCount() - began > 500) {
                status.flags |= ffvr::diagnostics::CameraCandidate;
                status.candidateTick = status.tick;
            }
            native.Write(status);
            Sleep(20);
        }
    });
    HANDLE trackingMap = nullptr;
    ffvr::SharedTracking *tracking = nullptr;
    while (WaitForSingleObject(host.hProcess, 0) == WAIT_TIMEOUT && GetTickCount() - began < 30000) {
        ffvr::TrackingPose request{};
        bool publish = !stereo;
        if (stereo) {
            if (!trackingMap) {
                ffvr::TrackingName(name, 96, pid);
                trackingMap = OpenFileMappingW(FILE_MAP_ALL_ACCESS, FALSE, name);
                if (trackingMap)
                    tracking = static_cast<ffvr::SharedTracking *>(
                        MapViewOfFile(trackingMap, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(ffvr::SharedTracking)));
            }
            if (tracking && ffvr::ValidTracking(*tracking, pid) && ffvr::ReadTracking(*tracking, request)) {
                const auto flags = ffvr::kRenderStereo | ffvr::kRenderRequestValid;
                publish = (request.renderFlags & flags) == flags && request.requestedEye < 2 &&
                          request.requestId != previousRequest;
                if (request.sampleId && request.predictedDisplayTime > 0 &&
                    (request.hands[0].gripFlags & 3) == 3 && (request.hands[1].gripFlags & 3) == 3 &&
                    (request.hands[0].aimFlags & 3) == 3 && (request.hands[1].aimFlags & 3) == 3 &&
                    request.hands[0].grip.position[0] < request.hands[1].grip.position[0])
                    ++handPackets;
            }
        }
        const unsigned width = stereo ? request.renderWidth : 640,
                       height = stereo ? request.renderHeight : 360;
        if (publish && ffvr::ValidDimensions(width, height, width * 4) &&
            InterlockedCompareExchange(&h.hostReady, 0, 0) == 1) {
            InterlockedIncrement(&h.sequence);
            MemoryBarrier();
            for (unsigned y = 0; y < height; ++y)
                for (unsigned x = 0; x < width; ++x) {
                    const unsigned band = x / (width / 8), index = (y * width + x) * 4;
                    shared->pixels[index] = band & 1 ? 220 : 20;
                    shared->pixels[index + 1] = band & 2 ? 220 : 20;
                    shared->pixels[index + 2] = band & 4 ? 220 : 20;
                    shared->pixels[index + 3] = 255;
                    if (stereo) {
                        const auto gray = std::uint8_t(
                            request.requestedEye == ffvr::kEyeLeft ? 40 + x % 100 : 120 + y % 100);
                        shared->pixels[index] = shared->pixels[index + 1] = shared->pixels[index + 2] = gray;
                    }
                    if (x > published % 560 && x < published % 560 + 80 && y > 140 && y < 220)
                        shared->pixels[index] = shared->pixels[index + 1] = shared->pixels[index + 2] = 255;
                }
            h.width = width;
            h.height = height;
            h.stride = width * 4;
            h.frameTick = GetTickCount();
            h.frameId = ++published;
            h.eyeIndex = stereo ? request.requestedEye : ffvr::kEyeMono;
            h.pairId = stereo ? request.pairId : 0;
            h.requestId = stereo ? request.requestId : 0;
            h.sampleId = stereo ? request.renderSampleId : 0;
            h.requestTick = stereo ? request.requestTick : 0;
            h.captureFlags = stereo ? ffvr::kCaptureCameraApplied | ffvr::kCaptureProjectionApplied : 0;
            MemoryBarrier();
            InterlockedIncrement(&h.sequence);
            if (stereo) {
                previousRequest = request.requestId;
                ++eyes[request.requestedEye];
            }
        }
        Sleep(stereo ? 5 : 33);
    }
    stopDiagnostic = true;
    diagnostic.join();
    DWORD result = 1;
    if (WaitForSingleObject(host.hProcess, 0) != WAIT_OBJECT_0) {
        TerminateProcess(host.hProcess, 10);
        WaitForSingleObject(host.hProcess, 5000);
        result = 10;
    } else
        GetExitCodeProcess(host.hProcess, &result);
    std::printf("Synthetic %s fixture: pid=%lu published=%u left=%u right=%u handPackets=%u hostExit=%lu; no "
                "game launched, input disabled\n",
                stereo ? "stereo" : "panel", pid, published, eyes[0], eyes[1], handPackets, result);
    if (tracking)
        UnmapViewOfFile(tracking);
    if (trackingMap)
        CloseHandle(trackingMap);
    CloseHandle(host.hThread);
    CloseHandle(host.hProcess);
    UnmapViewOfFile(shared);
    CloseHandle(mapping);
    if (!result && stereo && (!eyes[0] || !eyes[1]))
        return 11;
    return int(result);
}
