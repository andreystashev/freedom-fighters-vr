// Test-only isolated-desktop runner. No SwitchDesktop, SendInput or real XR.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <cstdio>
#include <string>
#include <vector>
#include <array>
#include <cstring>
#include <algorithm>
#include <stdexcept>
#include <mmdeviceapi.h>
#include <audiopolicy.h>
#include "../src/ffvr_ipc.hpp"
#include "../src/ffvr_stereo.hpp"
struct Handle {
    HANDLE h = nullptr;
    ~Handle() {
        if (h && h != INVALID_HANDLE_VALUE)
            CloseHandle(h);
    }
};
struct Desktop {
    HDESK h = nullptr;
    ~Desktop() {
        if (h)
            CloseDesktop(h);
    }
};
struct View {
    void *p = nullptr;
    ~View() {
        if (p)
            UnmapViewOfFile(p);
    }
};
static std::wstring Quote(const std::wstring &s) {
    std::wstring out = L"\"";
    unsigned n = 0;
    for (wchar_t c : s) {
        if (c == L'\\') {
            ++n;
            continue;
        }
        out.append(c == L'"' ? n * 2 + 1 : n, L'\\');
        n = 0;
        out += c;
    }
    out.append(n * 2, L'\\');
    return out + L"\"";
}
static void Require(bool okay, const char *message) {
    if (!okay) {
        std::fprintf(stderr, "%s (Win32 %lu)\n", message, GetLastError());
        throw std::runtime_error(message);
    }
}
static void MuteOwnedAudio(DWORD pid) {
    IMMDeviceEnumerator *enumerator = nullptr;
    IMMDeviceCollection *devices = nullptr;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_INPROC_SERVER,
                                __uuidof(IMMDeviceEnumerator), reinterpret_cast<void **>(&enumerator))))
        return;
    if (SUCCEEDED(enumerator->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, &devices))) {
        UINT count = 0;
        devices->GetCount(&count);
        for (UINT i = 0; i < count; ++i) {
            IMMDevice *endpoint = nullptr;
            IAudioSessionManager2 *manager = nullptr;
            IAudioSessionEnumerator *sessions = nullptr;
            if (SUCCEEDED(devices->Item(i, &endpoint)) &&
                SUCCEEDED(endpoint->Activate(__uuidof(IAudioSessionManager2), CLSCTX_INPROC_SERVER, nullptr,
                                             reinterpret_cast<void **>(&manager))) &&
                SUCCEEDED(manager->GetSessionEnumerator(&sessions))) {
                int size = 0;
                sessions->GetCount(&size);
                for (int j = 0; j < size; ++j) {
                    IAudioSessionControl *control = nullptr;
                    IAudioSessionControl2 *identity = nullptr;
                    ISimpleAudioVolume *volume = nullptr;
                    DWORD owner = 0;
                    if (SUCCEEDED(sessions->GetSession(j, &control)) &&
                        SUCCEEDED(control->QueryInterface(__uuidof(IAudioSessionControl2),
                                                          reinterpret_cast<void **>(&identity))) &&
                        SUCCEEDED(identity->GetProcessId(&owner)) && owner == pid &&
                        SUCCEEDED(control->QueryInterface(__uuidof(ISimpleAudioVolume),
                                                          reinterpret_cast<void **>(&volume))))
                        volume->SetMute(TRUE, nullptr);
                    if (volume)
                        volume->Release();
                    if (identity)
                        identity->Release();
                    if (control)
                        control->Release();
                }
            }
            if (sessions)
                sessions->Release();
            if (manager)
                manager->Release();
            if (endpoint)
                endpoint->Release();
        }
        devices->Release();
    }
    enumerator->Release();
}
static void Bitmap(const wchar_t *path, const ffvr::FrameHeader &h,
                   const std::vector<unsigned char> &pixels) {
    FILE *f = _wfopen(path, L"wb");
    if (!f)
        return;
    BITMAPFILEHEADER b{};
    b.bfType = 0x4d42;
    b.bfOffBits = sizeof(b) + sizeof(BITMAPINFOHEADER);
    b.bfSize = b.bfOffBits + DWORD(pixels.size());
    BITMAPINFOHEADER i{};
    i.biSize = sizeof(i);
    i.biWidth = h.width;
    i.biHeight = -LONG(h.height);
    i.biPlanes = 1;
    i.biBitCount = 32;
    i.biSizeImage = DWORD(pixels.size());
    std::fwrite(&b, sizeof(b), 1, f);
    std::fwrite(&i, sizeof(i), 1, f);
    std::fwrite(pixels.data(), pixels.size(), 1, f);
    std::fclose(f);
}
int wmain(int argc, wchar_t **argv) {
    if (argc != 5 && argc != 6) {
        std::fprintf(stderr, "Usage: background-runner LaunchProbe.exe game.exe seconds engine-arguments "
                             "[isolated-mock-host.exe]\n");
        return 2;
    }
    try {
        const bool externalHost = argc == 6;
        CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        wchar_t *end = nullptr;
        const unsigned seconds = std::wcstoul(argv[3], &end, 10);
        Require(end && !*end && seconds >= 5 && seconds <= 120, "Duration must be 5..120 seconds");
        const auto desktopName =
            L"FFVR-Test-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64());
        Desktop desktop;
        desktop.h = CreateDesktopW(desktopName.c_str(), nullptr, nullptr, 0, GENERIC_ALL, nullptr);
        Require(desktop.h != nullptr, "CreateDesktop");
        Handle job;
        job.h = CreateJobObjectW(nullptr, nullptr);
        Require(job.h != nullptr, "CreateJobObject");
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
        limits.BasicLimitInformation.LimitFlags =
            JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE | JOB_OBJECT_LIMIT_ACTIVE_PROCESS;
        limits.BasicLimitInformation.ActiveProcessLimit = 4;
        Require(SetInformationJobObject(job.h, JobObjectExtendedLimitInformation, &limits, sizeof(limits)) !=
                    FALSE,
                "Configure job");
        SetEnvironmentVariableW(L"FFVR_CAPTURE", L"1");
        SetEnvironmentVariableW(L"FFVR_BACKGROUND_TEST", L"1");
        wchar_t cwd[32768]{};
        Require(GetCurrentDirectoryW(32768, cwd) != 0, "Current directory");
        SetEnvironmentVariableW(L"FFVR_CONFIG", (std::wstring(cwd) + L"\\ffvr.ini").c_str());
        SetEnvironmentVariableW(L"FFVR_BACKGROUND_PROFILE", (std::wstring(cwd) + L"\\profile").c_str());
        const auto pidPath =
            std::wstring(cwd) + L"\\child-" + std::to_wstring(GetCurrentProcessId()) + L".pid";
        std::wstring command = Quote(argv[1]) + L" " + Quote(argv[2]) + L" --pid-file " + Quote(pidPath) +
                               L" --game-args " + Quote(argv[4]);
        STARTUPINFOW startup{};
        startup.cb = sizeof(startup);
        startup.lpDesktop = const_cast<wchar_t *>(desktopName.c_str());
        PROCESS_INFORMATION child{};
        Require(CreateProcessW(argv[1], command.data(), nullptr, nullptr, FALSE,
                               CREATE_SUSPENDED | CREATE_NO_WINDOW | IDLE_PRIORITY_CLASS, nullptr, cwd,
                               &startup, &child) != FALSE,
                "Launch private-desktop bootstrap");
        Handle bootstrap, thread;
        bootstrap.h = child.hProcess;
        thread.h = child.hThread;
        if (!AssignProcessToJobObject(job.h, bootstrap.h)) {
            TerminateProcess(bootstrap.h, 1);
            Require(false, "Assign bootstrap to test-only job");
        }
        Require(ResumeThread(thread.h) != DWORD(-1), "Resume bootstrap");
        const ULONGLONG deadline = GetTickCount64() + 30000;
        while (WaitForSingleObject(bootstrap.h, 50) == WAIT_TIMEOUT && GetTickCount64() < deadline) {
        }
        DWORD exitCode = 1;
        Require(GetExitCodeProcess(bootstrap.h, &exitCode) && exitCode == 0,
                "Bootstrap did not finish successfully");
        FILE *pf = _wfopen(pidPath.c_str(), L"rb");
        DWORD pid = 0;
        if (pf) {
            unsigned long value = 0;
            if (std::fscanf(pf, "%lu", &value) == 1)
                pid = value;
            std::fclose(pf);
        }
        DeleteFileW(pidPath.c_str());
        Require(pid != 0, "Child PID missing");
        Handle game;
        game.h = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
        Require(game.h != nullptr, "Open owned game child");
        wchar_t name[128]{};
        ffvr::TrackingName(name, 128, pid);
        Handle trackingMap;
        if (!externalHost)
            trackingMap.h = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0,
                                               sizeof(ffvr::SharedTracking), name);
        Require(externalHost || (trackingMap.h && GetLastError() != ERROR_ALREADY_EXISTS),
                "Tracking mapping must be new");
        View trackingView;
        Handle hostProcess, hostThread;
        if (externalHost) {
            SetEnvironmentVariableW(L"FFVR_MOCK_TYPELESS", L"1");
            SetEnvironmentVariableW(L"FFVR_MOCK_REPORT",
                                    (std::wstring(cwd) + L"\\mock-runtime.json").c_str());
            SetEnvironmentVariableW(L"FFVR_MOCK_CAPTURE_DIR", cwd);
            SetEnvironmentVariableW(L"FFVR_MOCK_NATIVE_CHARACTER", L"1");
            std::wstring hostCommand = Quote(argv[5]) + L" --game-pid " + std::to_wstring(pid) +
                                       L" --context auto --smoke-seconds " + std::to_wstring(seconds);
            PROCESS_INFORMATION host{};
            Require(CreateProcessW(argv[5], hostCommand.data(), nullptr, nullptr, FALSE,
                                   CREATE_SUSPENDED | CREATE_NO_WINDOW | IDLE_PRIORITY_CLASS, nullptr, cwd,
                                   &startup, &host) != FALSE,
                    "Start isolated synthetic OpenXR host");
            hostProcess.h = host.hProcess;
            hostThread.h = host.hThread;
            if (!AssignProcessToJobObject(job.h, hostProcess.h)) {
                TerminateProcess(hostProcess.h, 1);
                Require(false, "Assign mock host to owned job");
            }
            Require(ResumeThread(hostThread.h) != DWORD(-1), "Resume mock host");
        }
        if (!externalHost) {
            trackingView.p =
                MapViewOfFile(trackingMap.h, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(ffvr::SharedTracking));
            Require(trackingView.p != nullptr, "Map tracking");
        }
        auto *tracking = static_cast<ffvr::SharedTracking *>(trackingView.p);
        if (tracking) {
            tracking->magic = ffvr::kTrackingMagic;
            tracking->version = ffvr::kVersion;
            tracking->bytes = sizeof(*tracking);
            tracking->gamePid = pid;
        }
        Handle frameMap;
        View frameView;
        ffvr::SharedFrame *frames = nullptr;
        ffvr::StereoRequests requests;
        std::array<ffvr::EyeView, 2> eyes{};
        for (unsigned i = 0; i < 2; ++i) {
            eyes[i].pose.orientation[3] = 1;
            eyes[i].pose.position[0] = i ? .032f : -.032f;
            eyes[i].pose.position[1] = 1.6f;
            eyes[i].fov[0] = -.8f;
            eyes[i].fov[1] = .8f;
            eyes[i].fov[2] = .8f;
            eyes[i].fov[3] = -.8f;
        }
        std::uint64_t samples = 0, lastFrame = 0, captured = 0, pairs = 0;
        unsigned foregroundViolations = 0;
        bool probeUnavailable = false;
        ffvr::FrameHeader saved{}, leftHeader{};
        std::vector<unsigned char> pixels, leftPixels;
        wchar_t motionValue[2]{};
        const bool motion = externalHost &&
                            GetEnvironmentVariableW(L"FFVR_MOCK_MOTION", motionValue, 2) == 1 &&
                            motionValue[0] == L'1';
        unsigned motionBucket = 0, motionSnapshots = 0;
        const ULONGLONG began = GetTickCount64();
        while (GetTickCount64() - began < seconds * 1000ull &&
               WaitForSingleObject(game.h, 0) == WAIT_TIMEOUT) {
            const DWORD tick = GetTickCount();
            DWORD foreground = 0;
            GetWindowThreadProcessId(GetForegroundWindow(), &foreground);
            if (foreground == pid || foreground == child.dwProcessId ||
                (externalHost && foreground == GetProcessId(hostProcess.h)))
                ++foregroundViolations;
            if (samples % 25 == 0)
                MuteOwnedAudio(pid);
            if (samples % 50 == 0) {
                FILE *log = _wfopen(L"FreedomFightersVR.trace.jsonl", L"rb");
                if (log) {
                    std::fseek(log, 0, SEEK_END);
                    const long size = std::ftell(log);
                    std::fseek(log, std::max(0L, size - 4096), SEEK_SET);
                    char text[4097]{};
                    std::fread(text, 1, 4096, log);
                    std::fclose(log);
                    if (std::strstr(text, "initialization_failed")) {
                        probeUnavailable = true;
                        break;
                    }
                }
            }
            if (!frames) {
                ffvr::MappingName(name, 128, pid);
                frameMap.h = OpenFileMappingW(FILE_MAP_ALL_ACCESS, FALSE, name);
                if (frameMap.h) {
                    frameView.p = MapViewOfFile(frameMap.h, FILE_MAP_ALL_ACCESS, 0, 0, ffvr::kMappingBytes);
                    Require(frameView.p != nullptr, "Map captured frames");
                    frames = static_cast<ffvr::SharedFrame *>(frameView.p);
                }
            }
            if (frames && ffvr::ValidHeader(frames->header, pid)) {
                if (!externalHost) {
                    InterlockedExchange(&frames->header.hostHeartbeat, LONG(tick));
                    InterlockedExchange(&frames->header.hostReady, 1);
                }
                const LONG before = InterlockedCompareExchange(&frames->header.sequence, 0, 0);
                const auto h = frames->header;
                if (!(before & 1) && h.frameId && h.frameId != lastFrame &&
                    ffvr::ValidDimensions(h.width, h.height, h.stride)) {
                    std::vector<unsigned char> copy(std::size_t(h.stride) * h.height);
                    std::memcpy(copy.data(), frames->pixels, copy.size());
                    MemoryBarrier();
                    if (before == InterlockedCompareExchange(&frames->header.sequence, 0, 0)) {
                        lastFrame = h.frameId;
                        saved = h;
                        pixels = std::move(copy);
                        ++captured;
                        auto accepted =
                            externalHost ? ffvr::StereoRequests::Result::Rejected : requests.Accept(h, tick);
                        if (externalHost && (h.captureFlags & 3) == 3 && tick - h.frameTick < 150) {
                            if (h.eyeIndex == ffvr::kEyeLeft) {
                                leftHeader = h;
                                leftPixels = pixels;
                                accepted = ffvr::StereoRequests::Result::LeftAccepted;
                            } else if (h.eyeIndex == ffvr::kEyeRight && h.pairId == leftHeader.pairId &&
                                       h.sampleId == leftHeader.sampleId && h.frameId > leftHeader.frameId &&
                                       h.frameTick - leftHeader.frameTick <= 100) {
                                accepted = ffvr::StereoRequests::Result::PairCompleted;
                                requests.lastEyeDeltaMs = h.frameTick - leftHeader.frameTick;
                                requests.lastPairAgeMs = tick - leftHeader.requestTick;
                            }
                        }
                        if (!pairs && accepted == ffvr::StereoRequests::Result::LeftAccepted) {
                            leftHeader = h;
                            leftPixels = pixels;
                        }
                        if (accepted == ffvr::StereoRequests::Result::PairCompleted) {
                            const unsigned bucket = unsigned((GetTickCount64() - began) / 2000);
                            if (motion && bucket > motionBucket && motionSnapshots < 10) {
                                motionBucket = bucket;
                                ++motionSnapshots;
                                const auto prefix = L"motion-" + std::to_wstring(bucket * 2000) + L"ms";
                                Bitmap((prefix + L"-left.bmp").c_str(), leftHeader, leftPixels);
                                Bitmap((prefix + L"-right.bmp").c_str(), h, pixels);
                                FILE *record = _wfopen((prefix + L".json").c_str(), L"wb");
                                if (record) {
                                    std::fprintf(record,
                                                 "{\"elapsedMs\":%u,\"pairId\":%llu,\"sampleId\":%llu,"
                                                 "\"leftFrameId\":%llu,\"rightFrameId\":%llu}\n",
                                                 bucket * 2000, static_cast<unsigned long long>(h.pairId),
                                                 static_cast<unsigned long long>(h.sampleId),
                                                 static_cast<unsigned long long>(leftHeader.frameId),
                                                 static_cast<unsigned long long>(h.frameId));
                                    std::fclose(record);
                                }
                            }
                            if (!pairs) {
                                Bitmap(L"eye-left.bmp", leftHeader, leftPixels);
                                Bitmap(L"eye-right.bmp", h, pixels);
                                FILE *stereo = _wfopen(L"stereo-pair.json", L"wb");
                                if (stereo) {
                                    std::fprintf(stereo,
                                                 "{\"pairId\":%llu,\"sampleId\":%llu,\"leftFrameId\":%llu,"
                                                 "\"rightFrameId\":%llu,\"eyeDeltaMs\":%u,\"pairAgeMs\":%u,"
                                                 "\"width\":%u,\"height\":%u,\"differentPixels\":%s,"
                                                 "\"syntheticTracking\":true}\n",
                                                 static_cast<unsigned long long>(h.pairId),
                                                 static_cast<unsigned long long>(h.sampleId),
                                                 static_cast<unsigned long long>(leftHeader.frameId),
                                                 static_cast<unsigned long long>(h.frameId),
                                                 requests.lastEyeDeltaMs, requests.lastPairAgeMs, h.width,
                                                 h.height, leftPixels != pixels ? "true" : "false");
                                    std::fclose(stereo);
                                }
                            }
                            ++pairs;
                        }
                    }
                }
            }
            ++samples;
            if (externalHost) {
                Sleep(10);
                continue;
            }
            if (!requests.active || requests.Expired(tick))
                requests.Begin(eyes, static_cast<std::int64_t>(GetTickCount64()) * 1000000, samples, tick);
            ffvr::TrackingPose pose{};
            pose.flags = ffvr::kOrientationValid | ffvr::kPositionValid | ffvr::kOrientationTracked |
                         ffvr::kPositionTracked | ffvr::kSessionFocused | ffvr::kGameplay;
            pose.tick = tick;
            pose.recenterId = 1;
            pose.hostPid = GetCurrentProcessId();
            pose.orientation[3] = 1;
            pose.position[1] = 1.6f;
            pose.sampleId = samples;
            pose.predictedDisplayTime = static_cast<std::int64_t>(GetTickCount64()) * 1000000;
            for (unsigned i = 0; i < 2; ++i) {
                auto &h = pose.hands[i];
                h.gripFlags = h.aimFlags = ffvr::kOrientationValid | ffvr::kPositionValid |
                                           ffvr::kOrientationTracked | ffvr::kPositionTracked;
                h.grip.orientation[3] = h.aim.orientation[3] = 1;
                h.grip.position[0] = h.aim.position[0] = i ? .18f : -.18f;
                h.grip.position[1] = h.aim.position[1] = 1.45f;
                h.grip.position[2] = h.aim.position[2] = -.45f;
            }
            std::copy(eyes.begin(), eyes.end(), pose.eyes);
            pose.renderPredictedDisplayTime = requests.predictedTime;
            pose.renderSampleId = requests.sampleId;
            pose.pairId = requests.pairId;
            pose.requestId = requests.requestId;
            pose.requestedEye = requests.eye;
            pose.renderFlags = ffvr::kRenderStereo | ffvr::kRenderRequestValid;
            pose.requestTick = requests.requestTick;
            pose.renderWidth = requests.width;
            pose.renderHeight = requests.height;
            ffvr::WriteTracking(*tracking, pose);
            Sleep(10);
        }
        if (frames && !externalHost)
            InterlockedExchange(&frames->header.hostReady, 0);
        if (!pixels.empty())
            Bitmap(L"last-frame.bmp", saved, pixels);
        DWORD gameExit = STILL_ACTIVE;
        GetExitCodeProcess(game.h, &gameExit);
        const bool exitedEarly = gameExit != STILL_ACTIVE;
        const DWORD lastFrameAge = saved.frameId ? GetTickCount() - saved.frameTick : 0xffffffffu;
        const bool renderStalled = captured < 5 || lastFrameAge > 2000;
        DWORD hostExit = 0;
        if (externalHost) {
            WaitForSingleObject(hostProcess.h, 5000);
            GetExitCodeProcess(hostProcess.h, &hostExit);
        }
        Require(TerminateJobObject(job.h, 0) != FALSE, "Stop only owned test job");
        WaitForSingleObject(game.h, 5000);
        FILE *report = _wfopen(L"background-report.json", L"wb");
        if (report) {
            std::fprintf(report,
                         "{\"isolatedDesktop\":true,\"gamePid\":%lu,\"foregroundViolations\":%u,"
                         "\"capturedFrames\":%llu,\"stereoPairs\":%llu,",
                         pid, foregroundViolations, static_cast<unsigned long long>(captured),
                         static_cast<unsigned long long>(pairs));
            std::fprintf(report,
                         "\"probeUnavailable\":%s,\"exitedEarly\":%s,\"exitCodeBeforeCleanup\":%lu,"
                         "\"renderStalled\":%s,\"lastFrameAgeMs\":%lu,",
                         probeUnavailable ? "true" : "false", exitedEarly ? "true" : "false", gameExit,
                         renderStalled ? "true" : "false", lastFrameAge);
            std::fprintf(report,
                         "\"mockHost\":%s,\"mockHostExitCode\":%lu,\"syntheticTracking\":true,"
                         "\"syntheticActivation\":true,\"systemInput\":false,\"realOpenXR\":false}\n",
                         externalHost ? "true" : "false", hostExit);
            std::fclose(report);
        }
        std::printf("Background test: frames=%llu pairs=%llu foregroundViolations=%u; synthetic tracking, no "
                    "system input or XR\n",
                    static_cast<unsigned long long>(captured), static_cast<unsigned long long>(pairs),
                    foregroundViolations);
        return foregroundViolations ? 4 : exitedEarly ? 5 : renderStalled ? 3 : hostExit ? 6 : 0;
    } catch (const std::exception &) {
        return 1;
    }
}
