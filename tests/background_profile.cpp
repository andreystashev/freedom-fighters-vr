// Test mirror only: redirect this EXE's known-folder lookup before WinMain.
// The installed game's files and the user's roaming profile are not patched.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <shlobj.h>
#include <knownfolders.h>
#include <cwchar>
#include <cstring>
#include <initializer_list>
#include <cstdio>
#include <xinput.h>
#include "../src/ffvr_diagnostics.hpp"
static wchar_t profile[32768]{};
using KnownFolderFn = HRESULT(WINAPI *)(REFKNOWNFOLDERID, DWORD, HANDLE, PWSTR *);
static KnownFolderFn originalKnownFolder = nullptr;
static HWND ownedWindow = nullptr;
static WNDPROC originalWindowProc = nullptr;
using CreateWindowFn = HWND(WINAPI *)(DWORD, LPCSTR, LPCSTR, DWORD, int, int, int, int, HWND, HMENU,
                                      HINSTANCE, LPVOID);
static CreateWindowFn originalCreateWindow = nullptr;
static LRESULT CALLBACK BackgroundWindowProc(HWND window, UINT message, WPARAM w, LPARAM l) {
    if (message == WM_ACTIVATEAPP)
        w = TRUE;
    if (message == WM_ACTIVATE)
        w = WA_ACTIVE;
    if (message == WM_NCACTIVATE)
        w = TRUE;
    if (message == WM_KILLFOCUS)
        return 0;
    return CallWindowProcA(originalWindowProc, window, message, w, l);
}
static void ActivateOwned() {
    if (ownedWindow) {
        PostMessageA(ownedWindow, WM_ACTIVATEAPP, TRUE, GetCurrentThreadId());
        PostMessageA(ownedWindow, WM_ACTIVATE, WA_ACTIVE, 0);
        PostMessageA(ownedWindow, WM_SETFOCUS, 0, 0);
    }
}
static HWND WINAPI BackgroundCreateWindow(DWORD ex, LPCSTR type, LPCSTR title, DWORD style, int x, int y,
                                          int width, int height, HWND parent, HMENU menu, HINSTANCE instance,
                                          LPVOID param) {
    HWND window =
        originalCreateWindow(ex, type, title, style, x, y, width, height, parent, menu, instance, param);
    if (window && !parent && !(style & WS_CHILD) && width >= 320 && height >= 200 && !ownedWindow) {
        ownedWindow = window;
        originalWindowProc = reinterpret_cast<WNDPROC>(
            SetWindowLongPtrA(window, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&BackgroundWindowProc)));
        ActivateOwned();
    }
    return window;
}
static BOOL WINAPI BackgroundForeground(HWND window) {
    DWORD pid = 0;
    GetWindowThreadProcessId(window, &pid);
    if (pid != GetCurrentProcessId())
        return FALSE;
    ActivateOwned();
    return TRUE; // Virtual acknowledgement only; no OS focus call.
}
static BOOL WINAPI BackgroundClip(const RECT *) { return TRUE; }
static BOOL WINAPI BackgroundCursorPosition(int, int) { return TRUE; }
static BOOL WINAPI BackgroundGetCursorPosition(POINT *point) {
    if (!point)
        return FALSE;
    *point = {0, 0};
    return TRUE;
}
static HWND WINAPI BackgroundCapture(HWND) { return nullptr; }
static BOOL WINAPI BackgroundReleaseCapture() { return TRUE; }
static BYTE localKeys[256]{};
static SHORT WINAPI BackgroundKeyState(int key) {
    return key >= 0 && key < 256 && localKeys[key] ? SHORT(0x8000) : 0;
}
static BOOL WINAPI BackgroundKeyboardState(PBYTE keys) {
    if (!keys)
        return FALSE;
    std::memcpy(keys, localKeys, 256);
    return TRUE;
}
static DWORD WINAPI BackgroundXInput(DWORD, XINPUT_STATE *state) {
    if (state)
        std::memset(state, 0, sizeof(*state));
    return ERROR_DEVICE_NOT_CONNECTED;
}
static HCURSOR WINAPI BackgroundCursor(HCURSOR cursor) { return cursor; }
static int WINAPI BackgroundMessageBox(HWND, LPCSTR text, LPCSTR caption, UINT type) {
    wchar_t path[32768]{};
    std::swprintf(path, 32768, L"%ls\\dialogs.txt", profile);
    HANDLE file = CreateFileW(path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                              OPEN_ALWAYS, 0, nullptr);
    if (file != INVALID_HANDLE_VALUE) {
        DWORD written = 0;
        for (const char *part : {caption ? caption : "", "\r\n", text ? text : "", "\r\n"})
            WriteFile(file, part, DWORD(std::strlen(part)), &written, nullptr);
        CloseHandle(file);
    }
    return (type & MB_TYPEMASK) == MB_OK ? IDOK : IDCANCEL;
}
static HRESULT WINAPI BackgroundKnownFolder(REFKNOWNFOLDERID id, DWORD flags, HANDLE token, PWSTR *path) {
    if (IsEqualGUID(id, FOLDERID_RoamingAppData) || IsEqualGUID(id, FOLDERID_LocalAppData) ||
        IsEqualGUID(id, FOLDERID_SavedGames)) {
        if (!path)
            return E_INVALIDARG;
        const auto bytes = (std::wcslen(profile) + 1) * sizeof(wchar_t);
        *path = static_cast<PWSTR>(CoTaskMemAlloc(bytes));
        if (!*path)
            return E_OUTOFMEMORY;
        std::memcpy(*path, profile, bytes);
        return S_OK;
    }
    return originalKnownFolder(id, flags, token, path);
}
// Optional scripted input exists only in the private-desktop test DLL. It
// uses this process's console command; no OS input or live device data.
static bool combatTest = false;
static ffvr::diagnostics::Mapping combatDiagnostics;
static DWORD combatStart = 0;
static bool gaveItems = false;
static BOOL CALLBACK FindTestWindow(HWND window, LPARAM) {
    DWORD pid = 0;
    GetWindowThreadProcessId(window, &pid);
    RECT rect{};
    if (pid == GetCurrentProcessId() && GetClientRect(window, &rect) && rect.right >= 320 &&
        rect.bottom >= 200) {
        ownedWindow = window;
        return FALSE;
    }
    return TRUE;
}
static unsigned CombatTime() {
    ffvr::diagnostics::State state{};
    const auto now = GetTickCount();
    if (!combatTest)
        return 0;
    combatDiagnostics.Open(GetCurrentProcessId());
    if (!combatDiagnostics.ReadCurrent(state) || !state.applied || !state.actor)
        return 0;
    if (!combatStart) {
        combatStart = now;
    }
    if (!gaveItems) {
        // Audited CGiveAllCommand::Execute(const char*) sends the engine's own
        // GiveAll command to this isolated actor; installed saves are never opened.
        auto image = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
        std::uintptr_t command = 0, table = 0, owner = 0;
        SIZE_T got = 0;
        if (ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<void *>(state.actor + 0x636), &command, 4,
                              &got) &&
            command &&
            ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<void *>(command), &table, 4, &got) &&
            table == image + 0x28B628 &&
            ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<void *>(command + 0x104), &owner, 4,
                              &got) &&
            owner == state.actor) {
            gaveItems = true;
            using Execute = void(__thiscall *)(void *, const char *);
            reinterpret_cast<Execute>(image + 0x83250)(reinterpret_cast<void *>(command), "");
        }
    }
    const auto time = now - combatStart;
    DWORD windowPid = 0;
    if (ownedWindow) {
        GetWindowThreadProcessId(ownedWindow, &windowPid);
        if (windowPid != GetCurrentProcessId())
            ownedWindow = nullptr;
    }
    if (!ownedWindow)
        EnumWindows(&FindTestWindow, 0);
    unsigned events = 0;
    if (ownedWindow) {
        BYTE next[256]{};
        if (time >= 3000 && time < 4000)
            next['W'] = 0x80;
        if (time >= 12000 && time < 13000)
            next['A'] = 0x80;
        if (time >= 7000 && time < 11000) {
            next[VK_RBUTTON] = 0x80;
            next[VK_LBUTTON] = ((time / 300) % 2) ? 0x80 : 0;
        }
        for (unsigned key : {unsigned('W'), unsigned('A'), unsigned(VK_LBUTTON), unsigned(VK_RBUTTON)})
            if (next[key] != localKeys[key]) {
                const bool down = next[key] != 0;
                UINT message = down ? WM_KEYDOWN : WM_KEYUP;
                WPARAM w = key;
                LPARAM l = LPARAM(MapVirtualKeyW(key, MAPVK_VK_TO_VSC)) << 16;
                if (!down)
                    l |= LPARAM(3u << 30);
                l |= 1;
                if (key == VK_LBUTTON || key == VK_RBUTTON) {
                    message = key == VK_LBUTTON ? (down ? WM_LBUTTONDOWN : WM_LBUTTONUP)
                                                : (down ? WM_RBUTTONDOWN : WM_RBUTTONUP);
                    w = down ? (key == VK_LBUTTON ? MK_LBUTTON : MK_RBUTTON) : 0;
                    l = MAKELPARAM(320, 240);
                }
                PostMessageW(ownedWindow, message, w, l);
                localKeys[key] = next[key];
                ++events;
            }
        static bool wheel = false;
        if (time >= 5000 && !wheel) {
            PostMessageW(ownedWindow, WM_MOUSEWHEEL, MAKEWPARAM(0, WHEEL_DELTA), MAKELPARAM(320, 240));
            wheel = true;
            ++events;
        }
    }
    static unsigned ticks = 0, totalEvents = 0;
    totalEvents += events;
    if (++ticks % 120 == 0) {
        wchar_t path[32768]{};
        std::swprintf(path, 32768, L"%ls\\input-script.json", profile);
        FILE *file = _wfopen(path, L"wb");
        if (file) {
            std::fprintf(file,
                         "{\"privateWindowMessages\":true,\"systemInput\":false,\"timeMs\":%lu,\"giveAll\":%"
                         "s,\"events\":%u,\"ownedWindow\":%s}\n",
                         time, gaveItems ? "true" : "false", totalEvents, ownedWindow ? "true" : "false");
            std::fclose(file);
        }
    }
    return time;
}
extern "C" __declspec(dllexport) void FFVR_TestInputTick() { CombatTime(); }
BOOL WINAPI DllMain(HINSTANCE module, DWORD reason, LPVOID) {
    if (reason != DLL_PROCESS_ATTACH)
        return TRUE;
    DisableThreadLibraryCalls(module);
    wchar_t enabled[2]{};
    if (GetEnvironmentVariableW(L"FFVR_BACKGROUND_TEST", enabled, 2) != 1 || enabled[0] != L'1')
        return FALSE;
    wchar_t desktop[128]{};
    DWORD needed = 0;
    if (!GetUserObjectInformationW(GetThreadDesktop(GetCurrentThreadId()), UOI_NAME, desktop, sizeof(desktop),
                                   &needed) ||
        std::wcsncmp(desktop, L"FFVR-Test-", 10))
        return FALSE;
    combatTest = GetEnvironmentVariableW(L"FFVR_COMBAT_TEST", enabled, 2) == 1 && enabled[0] == L'1';
    const DWORD length = GetEnvironmentVariableW(L"FFVR_BACKGROUND_PROFILE", profile, 32768);
    if (!length || length >= 32768)
        return FALSE;
    const DWORD attributes = GetFileAttributesW(profile);
    if (attributes == INVALID_FILE_ATTRIBUTES || !(attributes & FILE_ATTRIBUTE_DIRECTORY))
        return FALSE;
    auto *base = reinterpret_cast<unsigned char *>(GetModuleHandleW(nullptr));
    const auto *dos = reinterpret_cast<const IMAGE_DOS_HEADER *>(base);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE)
        return FALSE;
    const auto *nt = reinterpret_cast<const IMAGE_NT_HEADERS *>(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE)
        return FALSE;
    const auto directory = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!directory.VirtualAddress)
        return FALSE;
    bool redirected = false;
    for (auto *dll = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR *>(base + directory.VirtualAddress); dll->Name;
         ++dll) {
        if (!dll->OriginalFirstThunk)
            continue;
        auto *names = reinterpret_cast<IMAGE_THUNK_DATA *>(base + dll->OriginalFirstThunk);
        auto *slots = reinterpret_cast<IMAGE_THUNK_DATA *>(base + dll->FirstThunk);
        for (; names->u1.AddressOfData; ++names, ++slots) {
            if (IMAGE_SNAP_BY_ORDINAL(names->u1.Ordinal))
                continue;
            const auto *name = reinterpret_cast<const IMAGE_IMPORT_BY_NAME *>(base + names->u1.AddressOfData);
            void *replacement = nullptr;
            if (!std::strcmp(reinterpret_cast<const char *>(name->Name), "SHGetKnownFolderPath")) {
                originalKnownFolder = reinterpret_cast<KnownFolderFn>(slots->u1.Function);
                replacement = reinterpret_cast<void *>(&BackgroundKnownFolder);
                redirected = true;
            } else if (!std::strcmp(reinterpret_cast<const char *>(name->Name), "MessageBoxA"))
                replacement = reinterpret_cast<void *>(&BackgroundMessageBox);
            else if (!std::strcmp(reinterpret_cast<const char *>(name->Name), "CreateWindowExA")) {
                originalCreateWindow = reinterpret_cast<CreateWindowFn>(slots->u1.Function);
                replacement = reinterpret_cast<void *>(&BackgroundCreateWindow);
            } else if (!std::strcmp(reinterpret_cast<const char *>(name->Name), "SetForegroundWindow"))
                replacement = reinterpret_cast<void *>(&BackgroundForeground);
            else if (!std::strcmp(reinterpret_cast<const char *>(name->Name), "ClipCursor"))
                replacement = reinterpret_cast<void *>(&BackgroundClip);
            else if (!std::strcmp(reinterpret_cast<const char *>(name->Name), "SetCursorPos"))
                replacement = reinterpret_cast<void *>(&BackgroundCursorPosition);
            else if (!std::strcmp(reinterpret_cast<const char *>(name->Name), "GetCursorPos"))
                replacement = reinterpret_cast<void *>(&BackgroundGetCursorPosition);
            else if (!std::strcmp(reinterpret_cast<const char *>(name->Name), "SetCapture"))
                replacement = reinterpret_cast<void *>(&BackgroundCapture);
            else if (!std::strcmp(reinterpret_cast<const char *>(name->Name), "ReleaseCapture"))
                replacement = reinterpret_cast<void *>(&BackgroundReleaseCapture);
            else if (!std::strcmp(reinterpret_cast<const char *>(name->Name), "GetAsyncKeyState"))
                replacement = reinterpret_cast<void *>(&BackgroundKeyState);
            else if (!std::strcmp(reinterpret_cast<const char *>(name->Name), "GetKeyboardState"))
                replacement = reinterpret_cast<void *>(&BackgroundKeyboardState);
            else if (!std::strcmp(reinterpret_cast<const char *>(name->Name), "XInputGetState"))
                replacement = reinterpret_cast<void *>(&BackgroundXInput);
            else if (!std::strcmp(reinterpret_cast<const char *>(name->Name), "SetCursor"))
                replacement = reinterpret_cast<void *>(&BackgroundCursor);
            else
                continue;
            DWORD old = 0;
            if (!VirtualProtect(&slots->u1.Function, sizeof(slots->u1.Function), PAGE_READWRITE, &old))
                return FALSE;
            InterlockedExchangePointer(reinterpret_cast<void *volatile *>(&slots->u1.Function), replacement);
            DWORD unused = 0;
            VirtualProtect(&slots->u1.Function, sizeof(slots->u1.Function), old, &unused);
        }
    }
    return redirected ? TRUE : FALSE; // Never run with an unredirected profile.
}
