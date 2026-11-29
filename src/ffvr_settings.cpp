#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <bcrypt.h>
#include <tlhelp32.h>
#include <cstdio>
#include <cwchar>
#include <string>
#include <vector>
#include <algorithm>
#include <memory>
#include <cmath>
#include "vr_mod_shared/window.hpp"
#include "vr_mod_shared/ini.hpp"
#include "vr_mod_shared/connection.hpp"
#include "ffvr_input_settings.hpp"
#include "ffvr_resolution.hpp"

namespace {
using namespace VrModLauncher;
constexpr auto kGameHash = L"eaeab2ed4431fdc528864c81e2a410f47e1ff3a783d671da84d3af721e7e506f";
struct Handle {
    HANDLE h = nullptr;
    explicit Handle(HANDLE value = nullptr) : h(value) {}
    ~Handle() {
        if (h && h != INVALID_HANDLE_VALUE)
            CloseHandle(h);
    }
    Handle(const Handle &) = delete;
};
std::wstring folder;
std::wstring Hash(const std::wstring &path) {
    Handle file(CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr));
    if (file.h == INVALID_HANDLE_VALUE)
        return {};
    BCRYPT_ALG_HANDLE algorithm = nullptr;
    BCRYPT_HASH_HANDLE hash = nullptr;
    if (BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0) < 0)
        return {};
    unsigned char digest[32]{}, buffer[65536]{};
    DWORD count = 0;
    bool good = false;
    if (BCryptCreateHash(algorithm, &hash, nullptr, 0, nullptr, 0, 0) >= 0) {
        good = true;
        for (;;) {
            if (!ReadFile(file.h, buffer, sizeof(buffer), &count, nullptr)) {
                good = false;
                break;
            }
            if (!count)
                break;
            if (BCryptHashData(hash, buffer, count, 0) < 0) {
                good = false;
                break;
            }
        }
        if (good)
            good = BCryptFinishHash(hash, digest, sizeof(digest), 0) >= 0;
        BCryptDestroyHash(hash);
    }
    BCryptCloseAlgorithmProvider(algorithm, 0);
    if (!good)
        return {};
    std::wstring result;
    for (auto byte : digest) {
        wchar_t part[3]{};
        std::swprintf(part, 3, L"%02x", byte);
        result += part;
    }
    return result;
}
bool Exists(const std::wstring &path) {
    const DWORD attributes = GetFileAttributesW(path.c_str());
    return attributes != INVALID_FILE_ATTRIBUTES && !(attributes & FILE_ATTRIBUTE_DIRECTORY);
}
std::wstring DiscoverGame() {
    using VrModConnection::Detail::Registry;
    for (auto root : {HKEY_LOCAL_MACHINE, HKEY_CURRENT_USER})
        for (auto view : {KEY_WOW64_32KEY, KEY_WOW64_64KEY}) {
            auto path = Registry(root, L"SOFTWARE\\GOG.com\\Games\\1756362098", L"path", view);
            if (!path.empty() && Exists(path + L"\\Freedom.Exe"))
                return path + L"\\Freedom.Exe";
        }
    return {};
}
std::wstring Runtime(const Model &model, std::wstring &error) {
    const auto backend = model.Get(L"Backend").value;
    auto custom = model.Get(L"runtime").value;
    if (!custom.empty()) {
        if (VrModConnection::ValidateRuntime(custom, error))
            return custom;
        return {};
    }
    std::wstring found;
    if (backend == L"Meta") {
        for (const auto *variable : {L"ProgramW6432", L"ProgramFiles"}) {
            auto base = VrModConnection::Detail::Environment(variable);
            auto candidate = base + L"\\Oculus\\Support\\oculus-runtime\\oculus_openxr_64.json";
            if (!base.empty() && VrModConnection::ValidateRuntime(candidate, error)) {
                found = candidate;
                break;
            }
        }
    } else
        found = VrModConnection::DiscoverRuntime(VrModConnection::Parse(backend));
    if (found.empty())
        error = L"The selected 64-bit OpenXR runtime was not found. Choose its runtime JSON.";
    else
        error.clear();
    return found;
}
bool Number(const Model &model, const wchar_t *name, double low, double high, std::wstring &error) {
    const auto &value = model.Get(name).value;
    wchar_t *end = nullptr;
    double number = std::wcstod(value.c_str(), &end);
    if (value.empty() || end == value.c_str() || *end || !std::isfinite(number) || number < low ||
        number > high) {
        error = L"Invalid value: " + model.Get(name).label;
        return false;
    }
    return true;
}
bool Validate(Model &model, std::wstring &error) {
    const auto &resolution = model.Get(L"RenderResolution").value;
    if (resolution != L"1280x720" && resolution != L"1600x900" && resolution != L"1920x1080" &&
        resolution != L"Game settings") {
        error = L"Choose a listed render resolution.";
        return false;
    }
    if (!Exists(model.Get(L"game").value)) {
        error = L"Choose your installed Freedom.Exe.";
        return false;
    }
    if (model.Get(L"Stereo").value == L"1" &&
        (model.Get(L"FirstPerson").value != L"1" || model.Get(L"Tracking").value != L"1")) {
        error = L"Immersive stereo requires the first-person camera and head tracking. Enable both, or "
                L"select the diagnostic mono panel.";
        return false;
    }
    if (!Number(model, L"EyeHeight", 0, 250, error) || !Number(model, L"UnitsPerMeter", 1, 1000, error) ||
        !Number(model, L"Deadzone", 0.05, 0.8, error) || !Number(model, L"SnapDegrees", 10, 90, error) ||
        !Number(model, L"SmoothDegreesPerSecond", 10, 360, error))
        return false;
    for (const auto *key : {L"ForwardKey", L"BackwardKey", L"LeftKey", L"RightKey", L"JumpKey", L"CrouchKey",
                            L"UseKey", L"ReloadKey", L"WalkKey", L"InventoryKey", L"MapKey", L"MeleeKey",
                            L"SquadAttackKey", L"SquadDefendKey", L"SquadFollowKey"}) {
        if (ffvr::input::ParseKey(model.Get(key).value, 256) > 255) {
            error = L"Invalid key: " + model.Get(key).label;
            return false;
        }
    }
    error.clear();
    return true;
}
std::wstring Quote(const std::wstring &text) {
    std::wstring out = L"\"";
    unsigned slashes = 0;
    for (auto c : text) {
        if (c == L'\\') {
            ++slashes;
            continue;
        }
        if (c == L'\"') {
            out.append(slashes * 2 + 1, L'\\');
            out += c;
        } else {
            out.append(slashes, L'\\');
            out += c;
        }
        slashes = 0;
    }
    out.append(slashes * 2, L'\\');
    return out + L"\"";
}
std::vector<wchar_t> Environment(const Model &model, const std::wstring &runtime) {
    std::vector<std::wstring> values;
    LPWCH block = GetEnvironmentStringsW();
    if (block) {
        for (const wchar_t *at = block; *at; at += std::wcslen(at) + 1) {
            std::wstring item(at);
            const auto equal = item.find(L'=');
            const auto name = item.substr(0, equal);
            if (_wcsicmp(name.c_str(), L"XR_RUNTIME_JSON") && _wcsicmp(name.c_str(), L"FFVR_CAPTURE") &&
                _wcsicmp(name.c_str(), L"FFVR_CONFIG"))
                values.push_back(item);
        }
        FreeEnvironmentStringsW(block);
    }
    values.push_back(L"XR_RUNTIME_JSON=" + runtime);
    values.push_back(L"FFVR_CAPTURE=1");
    values.push_back(L"FFVR_CONFIG=" + folder + L"\\ffvr.ini");
    (void)model;
    std::sort(values.begin(), values.end(),
              [](const auto &a, const auto &b) { return _wcsicmp(a.c_str(), b.c_str()) < 0; });
    std::vector<wchar_t> result;
    for (const auto &value : values) {
        result.insert(result.end(), value.begin(), value.end());
        result.push_back(0);
    }
    result.push_back(0);
    return result;
}
bool Spawn(const std::wstring &exe, const std::wstring &arguments, std::vector<wchar_t> &environment,
           PROCESS_INFORMATION &child, std::wstring &error, HANDLE job = nullptr) {
    std::wstring command = Quote(exe) + L" " + arguments;
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    if (!CreateProcessW(exe.c_str(), command.data(), nullptr, nullptr, FALSE,
                        CREATE_UNICODE_ENVIRONMENT | CREATE_NO_WINDOW | (job ? CREATE_SUSPENDED : 0),
                        environment.data(), folder.c_str(), &startup, &child)) {
        error = L"Could not start " + exe + L" (Win32 " + std::to_wstring(GetLastError()) + L").";
        return false;
    }
    if (job && (!AssignProcessToJobObject(job, child.hProcess) || ResumeThread(child.hThread) == DWORD(-1))) {
        const DWORD problem = GetLastError();
        TerminateProcess(child.hProcess, 1);
        WaitForSingleObject(child.hProcess, 5000);
        CloseHandle(child.hThread);
        CloseHandle(child.hProcess);
        child = {};
        error = L"Could not establish bootstrap lifecycle (Win32 " + std::to_wstring(problem) + L").";
        return false;
    }
    return true;
}
bool Inspect(const Model &model, std::wstring &report) {
    const auto hash = Hash(model.Get(L"game").value);
    std::wstring error;
    auto runtime = Runtime(model, error);
    const bool known = hash == kGameHash;
    report = L"Freedom Fighters VR 0.3.2 development prototype\r\nEXE SHA256: " + hash + L"\r\n" +
             (known ? L"Known local GOG profile.\r\n"
                    : L"Unknown EXE: native camera writes will be refused.\r\n") +
             L"OpenXR: " + (runtime.empty() ? error : runtime) + L"\r\n";
    report += L"VR activation: " + model.Get(L"Context").value + L"; stereo=" + model.Get(L"Stereo").value +
              L"; hands=" + model.Get(L"Hands").value + L"; firstPerson=" + model.Get(L"FirstPerson").value +
              L"; tracking=" + model.Get(L"Tracking").value + L"\r\nRender resolution for this VR launch: " +
              model.Get(L"RenderResolution").value + L"\r\n";
    for (const auto *backend : {L"Meta", L"VDXR", L"SteamVR"}) {
        Model candidate = model;
        candidate.Get(L"Backend").value = backend;
        candidate.Get(L"runtime").value.clear();
        std::wstring issue;
        const auto installed = Runtime(candidate, issue);
        report += std::wstring(backend) + L" runtime manifest: " +
                  (installed.empty() ? L"not found" : installed) + L"\r\n";
    }
    bool packaged = true;
    for (const auto *file :
         {L"LaunchProbe.exe", L"FreedomFightersVRProbe.dll", L"FFVRHost.exe", L"openxr_loader.dll"})
        if (!Exists(folder + L"\\" + file)) {
            report += L"Missing package file: " + std::wstring(file) + L"\r\n";
            packaged = false;
        }
    report += L"Experimental native stereo, HEAD bone camera, controller aiming and protagonist arm IK. "
              L"Native hands use the original character mesh and scene depth. Physical gameplay calibration "
              L"is pending. Stereo uses adjacent game frames. If no eye pair arrives, a flat panel is shown. "
              L"Runtime discovery does not confirm a connected headset.\r\n";
    return known && !runtime.empty() && packaged;
}
bool GameRunning() {
    Handle snapshot(CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0));
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    if (snapshot.h != INVALID_HANDLE_VALUE && Process32FirstW(snapshot.h, &entry))
        do {
            if (!_wcsicmp(entry.szExeFile, L"Freedom.Exe"))
                return true;
        } while (Process32NextW(snapshot.h, &entry));
    return false;
}
bool Launch(const Model &model, std::wstring &report, std::function<void(const std::wstring &)> progress) {
    if (!Inspect(model, report))
        return false;
    if (GameRunning()) {
        report = L"Close the running Freedom Fighters before starting this prototype.";
        return false;
    }
    ffvr::resolution::Lease resolutionLease;
    const auto gameIni =
        VrModConnection::Detail::Environment(L"APPDATA") + L"\\IO Interactive\\Freedom Fighters\\freedom.ini";
    if (!resolutionLease.Begin(gameIni, model.Get(L"RenderResolution").value,
                               folder + L"\\ffvr-resolution-lease.ini")) {
        report = L"Could not apply the VR render resolution safely. Close other Freedom Fighters launchers "
                 L"or choose Game settings for resolution.";
        return false;
    }
    std::wstring error;
    auto runtime = Runtime(model, error);
    auto environment = Environment(model, runtime);
    const auto pidFile = folder + L"\\ffvr-child-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
                         std::to_wstring(GetTickCount64()) + L".pid";
    struct PidCleanup {
        const std::wstring &path;
        ~PidCleanup() { DeleteFileW(path.c_str()); }
    } cleanup{pidFile};
    Handle bootstrapJob(CreateJobObjectW(nullptr, nullptr));
    if (!bootstrapJob.h) {
        report = L"Could not create the bootstrap process group.";
        return false;
    }
    PROCESS_INFORMATION bootstrap{};
    progress(L"Starting Freedom Fighters and its D3D8 adapter...");
    const auto resolution = model.Get(L"RenderResolution").value;
    std::wstring arguments = Quote(model.Get(L"game").value) + L" --pid-file " + Quote(pidFile);
    if (resolution != L"Game settings")
        arguments += L" --game-args " + Quote(L"-D Resolution=" + resolution + L" -D Antialias=0");
    if (!Spawn(folder + L"\\LaunchProbe.exe", arguments, environment, bootstrap, report, bootstrapJob.h))
        return false;
    Handle bootstrapProcess(bootstrap.hProcess), bootstrapThread(bootstrap.hThread);
    const DWORD waited = WaitForSingleObject(bootstrap.hProcess, 60000);
    DWORD code = 1;
    if (waited != WAIT_OBJECT_0 || !GetExitCodeProcess(bootstrap.hProcess, &code) || code) {
        TerminateJobObject(bootstrapJob.h, 1);
        WaitForSingleObject(bootstrap.hProcess, 5000);
        report = L"Game bootstrap failed. Its newly created processes were stopped. Check "
                 L"FreedomFightersVR.trace.jsonl.";
        return false;
    }
    FILE *input = _wfopen(pidFile.c_str(), L"rb");
    unsigned long pid = 0;
    if (input) {
        const int read = std::fscanf(input, "%lu", &pid);
        std::fclose(input);
        if (read != 1)
            pid = 0;
    }
    DeleteFileW(pidFile.c_str());
    if (!pid) {
        report = L"Bootstrap did not publish a valid game PID.";
        return false;
    }
    Handle game(OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid));
    if (!game.h) {
        report = L"Game exited before the OpenXR host could start.";
        return false;
    }
    PROCESS_INFORMATION host{};
    if (!Spawn(folder + L"\\FFVRHost.exe", L"--game-pid " + std::to_wstring(pid), environment, host, report))
        return false;
    Handle hostProcess(host.hProcess), hostThread(host.hThread);
    progress(L"Game running. Auto enters VR when the player camera is available. F6 or both thumbsticks "
             L"select a manual Menu / Gameplay override. The flat panel shows why VR is waiting; detailed "
             L"status is saved in FFVR-status.jsonl. Close the game to finish.");
    HANDLE both[] = {game.h, host.hProcess};
    const DWORD first = WaitForMultipleObjects(2, both, FALSE, INFINITE);
    if (first == WAIT_OBJECT_0 + 1 && WaitForSingleObject(game.h, 0) == WAIT_TIMEOUT) {
        DWORD hostCode = 1;
        GetExitCodeProcess(host.hProcess, &hostCode);
        report = L"OpenXR host exited (code " + std::to_wstring(hostCode) +
                 L"). Game remains open. See FFVRHost.log; connect the headset with the selected PC runtime "
                 L"before retrying.";
        return false;
    }
    WaitForSingleObject(host.hProcess, 10000);
    report = L"Freedom Fighters session ended. Logs remain beside this settings program.";
    if (!resolutionLease.Restore()) {
        report += L" Resolution restore failed; ffvr-resolution-lease.ini retains the original value for "
                  L"recovery on the next launch.";
        return false;
    }
    return first == WAIT_OBJECT_0;
}
struct Setting {
    const wchar_t *id;
    const wchar_t *section;
    const wchar_t *key;
};
const Setting settings[] = {{L"game", L"VR", L"GameExecutable"},
                            {L"Backend", L"VR", L"Backend"},
                            {L"runtime", L"VR", L"RuntimeJson"},
                            {L"Stereo", L"VR", L"Stereo"},
                            {L"Hands", L"VR", L"Hands"},
                            {L"ControllerAim", L"Camera", L"ControllerAim"},
                            {L"RenderResolution", L"VR", L"RenderResolution"},
                            {L"HandMode", L"VR", L"HandMode"},
                            {L"HideHead", L"Camera", L"HideHead"},
                            {L"StabilizeHead", L"Camera", L"StabilizeHead"},
                            {L"MuzzleReticle", L"Camera", L"MuzzleReticle"},
                            {L"FirstPerson", L"Camera", L"FirstPerson"},
                            {L"Tracking", L"Camera", L"Tracking"},
                            {L"BodyTurn", L"Camera", L"BodyTurn"},
                            {L"EyeHeight", L"Camera", L"EyeHeight"},
                            {L"UnitsPerMeter", L"Camera", L"UnitsPerMeter"},
                            {L"Enabled", L"Input", L"Enabled"},
                            {L"Context", L"Input", L"Context"},
                            {L"Deadzone", L"Input", L"Deadzone"},
                            {L"TurnMode", L"Input", L"TurnMode"},
                            {L"HeadRelativeMovement", L"Input", L"HeadRelativeMovement"},
                            {L"WeaponReady", L"Input", L"WeaponReady"},
                            {L"SnapDegrees", L"Input", L"SnapDegrees"},
                            {L"SmoothDegreesPerSecond", L"Input", L"SmoothDegreesPerSecond"},
                            {L"ForwardKey", L"Input", L"ForwardKey"},
                            {L"BackwardKey", L"Input", L"BackwardKey"},
                            {L"LeftKey", L"Input", L"LeftKey"},
                            {L"RightKey", L"Input", L"RightKey"},
                            {L"JumpKey", L"Input", L"JumpKey"},
                            {L"CrouchKey", L"Input", L"CrouchKey"},
                            {L"UseKey", L"Input", L"UseKey"},
                            {L"ReloadKey", L"Input", L"ReloadKey"},
                            {L"WalkKey", L"Input", L"WalkKey"},
                            {L"InventoryKey", L"Input", L"InventoryKey"},
                            {L"MapKey", L"Input", L"MapKey"},
                            {L"MeleeKey", L"Input", L"MeleeKey"},
                            {L"InventoryMouse", L"Input", L"InventoryMouse"},
                            {L"SquadAttackKey", L"Input", L"SquadAttackKey"},
                            {L"SquadDefendKey", L"Input", L"SquadDefendKey"},
                            {L"SquadFollowKey", L"Input", L"SquadFollowKey"}};
Field F(const wchar_t *id, const wchar_t *label, Kind kind, const wchar_t *value, const wchar_t *help = L"",
        std::vector<std::wstring> choices = {}) {
    return {id, label, help, value, kind, std::move(choices), true};
}
App Application() {
    App app;
    app.id = L"FreedomFightersVR";
    app.title = L"Freedom Fighters VR — Settings";
    app.heading = L"Freedom Fighters VR";
    app.description = L"0.3.2 development prototype — first-person tracking and native skeleton";
    app.model.pages = {
        {L"connection",
         L"Game & headset",
         {F(L"game", L"Freedom.Exe", Kind::File, L"",
            L"Installed GOG game; original files are kept in place."),
          F(L"Backend", L"Headset connection", Kind::Choice, L"VDXR",
            L"Meta = Quest Link / Air Link; VDXR = Virtual Desktop; SteamVR = SteamVR / Steam Link.",
            {L"Meta", L"VDXR", L"SteamVR"}),
          F(L"runtime", L"Custom OpenXR runtime JSON", Kind::File, L"",
            L"Optional 64-bit runtime override for this launch. Leave blank to discover the selected "
            L"runtime."),
          F(L"Stereo", L"Experimental immersive stereo", Kind::Boolean, L"1",
            L"Requires the verified gameplay camera. Disable for a diagnostic mono panel."),
          F(L"RenderResolution", L"Game render resolution", Kind::Choice, L"1280x720",
            L"1280x720 reduces GPU readback cost. Applied only to this VR launch; Game settings keeps the "
            L"normal resolution.",
            {L"1280x720", L"1600x900", L"1920x1080", L"Game settings"}),
          F(L"Hands", L"Track the protagonist's hands", Kind::Boolean, L"1",
            L"Controller grip poses drive the original upper arms, forearms, wrists and fingers."),
          F(L"HandMode", L"Hand model", Kind::Choice, L"Native",
            L"Native uses the protagonist. DiagnosticProxies draws separate test hands.",
            {L"Native", L"DiagnosticProxies"}),
          F(L"limits", L"Prototype status", Kind::Note,
            L"First-person camera, stereo and aiming still need gameplay calibration. Menu uses a floating "
            L"screen.")}},
        {L"camera",
         L"Camera",
         {F(L"FirstPerson", L"Experimental first-person camera", Kind::Boolean, L"1",
            L"Only the fingerprinted GOG EXE and identified camera route are patched. Needs in-game visual "
            L"calibration."),
          F(L"Tracking", L"Head position and orientation", Kind::Boolean, L"1",
            L"Experimental 6DoF camera tracking. Scale and height need gameplay calibration."),
          F(L"HideHead", L"Hide the protagonist's head in VR", Kind::Boolean, L"1",
            L"Keeps the camera view clear while retaining the native animation skeleton."),
          F(L"StabilizeHead", L"Experimental standing head position", Kind::Boolean, L"0",
            L"Suppresses animated forward/sideways head shifts. Leave off to follow the current head bone."),
          F(L"BodyTurn", L"Stick turning", Kind::Boolean, L"1",
            L"Experimental camera and native player turning."),
          F(L"ControllerAim", L"Aim with right controller", Kind::Boolean, L"1",
            L"Uses the right controller aim direction. Weapon model alignment and shot direction need "
            L"gameplay verification."),
          F(L"WeaponReady", L"Keep the native weapon ready", Kind::Boolean, L"1",
            L"Holds native precision-ready in VR gameplay. Inventory, menu, lost tracking and focus release "
            L"it."),
          F(L"MuzzleReticle", L"Aim marker follows the muzzle", Kind::Boolean, L"1",
            L"Replaces the screen-centred crosshair with a stereo marker along the weapon direction. It does "
            L"not confirm a hit."),
          F(L"EyeHeight", L"Fallback eye height (game units)", Kind::Text, L"165",
            L"Used only when the native HEAD bone cannot be read."),
          F(L"UnitsPerMeter", L"Game units per metre", Kind::Text, L"100",
            L"Initial scale estimate for head translation and eye separation.")}},
        {L"controls",
         L"Controllers",
         {F(L"Enabled", L"Enable controller translation", Kind::Boolean, L"1"),
          F(L"HeadRelativeMovement", L"Move relative to head direction", Kind::Boolean, L"1",
            L"Compensates for aiming the right controller away from the head direction."),
          F(L"Context", L"VR activation", Kind::Choice, L"Auto",
            L"Auto enables VR when the native player camera is available. F6 or both thumbsticks select a "
            L"manual override.",
            {L"Auto", L"Menu", L"Gameplay"}),
          F(L"Deadzone", L"Stick deadzone", Kind::Text, L"0.2"),
          F(L"TurnMode", L"Turn mode", Kind::Choice, L"Snap", L"Experimental native camera turning.",
            {L"Snap", L"Smooth"}),
          F(L"SnapDegrees", L"Snap turn (degrees)", Kind::Text, L"30"),
          F(L"SmoothDegreesPerSecond", L"Smooth turn (degrees / second)", Kind::Text, L"90")}},
        {L"keys",
         L"Game key bindings",
         {F(L"bindingNote", L"Keyboard profile", Kind::Note,
            L"Defaults follow the official PC manual. Use names (W, Space, Ctrl, F1) or virtual-key numbers. "
            L"0 disables an action. Your remapped game keys may differ."),
          F(L"ForwardKey", L"Forward (W = 87)", Kind::Text, L"87"),
          F(L"BackwardKey", L"Backward (S = 83)", Kind::Text, L"83"),
          F(L"LeftKey", L"Left (A = 65)", Kind::Text, L"65"),
          F(L"RightKey", L"Right (D = 68)", Kind::Text, L"68"), F(L"JumpKey", L"Jump", Kind::Text, L"Space"),
          F(L"CrouchKey", L"Crouch", Kind::Text, L"Lctrl"), F(L"UseKey", L"Use / interact", Kind::Text, L"E"),
          F(L"ReloadKey", L"Reload (manual binding unspecified)", Kind::Text, L"0"),
          F(L"WalkKey", L"Walk", Kind::Text, L"Lshift"),
          F(L"InventoryMouse", L"Inventory uses middle mouse", Kind::Boolean, L"1"),
          F(L"InventoryKey", L"Inventory key override", Kind::Text, L"0"),
          F(L"MapKey", L"Map", Kind::Text, L"M"), F(L"MeleeKey", L"Melee", Kind::Text, L"Q"),
          F(L"SquadAttackKey", L"Squad attack", Kind::Text, L"2"),
          F(L"SquadDefendKey", L"Squad defend", Kind::Text, L"3"),
          F(L"SquadFollowKey", L"Squad follow", Kind::Text, L"1")}},
        {L"support",
         L"Diagnostics",
         {F(L"supportNote", L"Local logs", Kind::Note,
            L"FFVR-status.jsonl contains the VR blocking reason, input/tracking, camera and stereo counters. "
            L"FFVRHost.log and FreedomFightersVR.trace.jsonl remain beside this program; logs/ preserves "
            L"each run. No logs are uploaded automatically.")}}};
    auto snapshots = std::make_shared<std::vector<VrModIni::File>>(1);
    std::wstring error;
    if (!VrModIni::Load(folder + L"\\ffvr.ini", snapshots->front(), error))
        throw std::runtime_error("Cannot read ffvr.ini");
    for (const auto &setting : settings) {
        auto &field = app.model.Get(setting.id);
        field.value = VrModIni::Read(snapshots->front(), setting.section, setting.key, field.value);
    }
    if (app.model.Get(L"game").value.empty())
        app.model.Get(L"game").value = DiscoverGame();
    app.validate = Validate;
    app.inspect = Inspect;
    app.launch = Launch;
    app.discover = DiscoverGame;
    app.save = [snapshots](Model &model, std::wstring &problem) {
        auto updated = *snapshots;
        for (const auto &setting : settings) {
            const auto &value = model.Get(setting.id).value;
            if (!VrModIni::Scalar(value)) {
                problem = L"Settings must be single-line values.";
                return false;
            }
            VrModIni::Patch(updated.front(), setting.section, setting.key, value);
        }
        return VrModIni::Save(*snapshots, std::move(updated), problem);
    };
    return app;
}
} // namespace
int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int) {
    folder = VrModLauncher::PackageFolder();
    try {
        auto app = Application();
        int count = 0;
        auto args = CommandLineToArgvW(GetCommandLineW(), &count);
        bool check = false;
        for (int i = 1; i < count; ++i)
            if (!std::wcscmp(args[i], L"--check"))
                check = true;
        if (args)
            LocalFree(args);
        if (check) {
            std::wstring report;
            bool okay = Inspect(app.model, report);
            FILE *file = _wfopen((folder + L"\\settings-check.txt").c_str(), L"wb");
            if (file) {
                const int bytes = WideCharToMultiByte(CP_UTF8, 0, report.data(), int(report.size()), nullptr,
                                                      0, nullptr, nullptr);
                std::string text(bytes, 0);
                WideCharToMultiByte(CP_UTF8, 0, report.data(), int(report.size()), text.data(), bytes,
                                    nullptr, nullptr);
                std::fwrite(text.data(), 1, text.size(), file);
                std::fclose(file);
            }
            return okay ? 0 : 1;
        }
        return VrModLauncher::Run(instance, std::move(app), VrModLauncher::SmokeRequested());
    } catch (const std::exception &) {
        MessageBoxW(nullptr, L"Could not load Freedom Fighters VR settings.", L"Freedom Fighters VR",
                    MB_ICONERROR);
        return 2;
    }
}
