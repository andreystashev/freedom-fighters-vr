// Diagnostic launcher: starts only the explicitly selected x86 game.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <tlhelp32.h>
#include <cstdio>
#include <cstdint>
#include <cwchar>
#include <string>
#include <vector>

namespace {
struct Handle {
    HANDLE value = nullptr;
    explicit Handle(HANDLE h = nullptr) : value(h) {}
    ~Handle() {
        if (value && value != INVALID_HANDLE_VALUE)
            CloseHandle(value);
    }
    Handle(const Handle &) = delete;
    Handle &operator=(const Handle &) = delete;
};

std::wstring FullPath(const wchar_t *input) {
    DWORD size = GetFullPathNameW(input, 0, nullptr, nullptr);
    if (!size)
        return {};
    std::vector<wchar_t> buffer(size);
    if (!GetFullPathNameW(input, size, buffer.data(), nullptr))
        return {};
    return buffer.data();
}

bool IsX86(const std::wstring &path) {
    Handle file(CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                            FILE_ATTRIBUTE_NORMAL, nullptr));
    if (file.value == INVALID_HANDLE_VALUE)
        return false;
    IMAGE_DOS_HEADER dos{};
    DWORD read = 0;
    if (!ReadFile(file.value, &dos, sizeof(dos), &read, nullptr) || read != sizeof(dos) ||
        dos.e_magic != IMAGE_DOS_SIGNATURE || dos.e_lfanew < 0)
        return false;
    LARGE_INTEGER size{};
    if (!GetFileSizeEx(file.value, &size) ||
        static_cast<LONGLONG>(dos.e_lfanew) + sizeof(DWORD) + sizeof(IMAGE_FILE_HEADER) > size.QuadPart)
        return false;
    LARGE_INTEGER offset{};
    offset.QuadPart = dos.e_lfanew;
    if (!SetFilePointerEx(file.value, offset, nullptr, FILE_BEGIN))
        return false;
    DWORD signature = 0;
    IMAGE_FILE_HEADER header{};
    if (!ReadFile(file.value, &signature, sizeof(signature), &read, nullptr) || read != sizeof(signature) ||
        signature != IMAGE_NT_SIGNATURE)
        return false;
    return ReadFile(file.value, &header, sizeof(header), &read, nullptr) && read == sizeof(header) &&
           header.Machine == IMAGE_FILE_MACHINE_I386;
}

std::uintptr_t RemoteModule(DWORD pid, const wchar_t *name) {
    // Toolhelp may report transient ERROR_BAD_LENGTH during loader activity.
    for (unsigned attempt = 0; attempt < 8; ++attempt) {
        Handle snapshot(CreateToolhelp32Snapshot(TH32CS_SNAPMODULE, pid));
        if (snapshot.value == INVALID_HANDLE_VALUE) {
            if (GetLastError() == ERROR_BAD_LENGTH)
                continue;
            return 0;
        }
        MODULEENTRY32W entry{};
        entry.dwSize = sizeof(entry);
        if (Module32FirstW(snapshot.value, &entry))
            do {
                if (_wcsicmp(entry.szModule, name) == 0)
                    return reinterpret_cast<std::uintptr_t>(entry.modBaseAddr);
            } while (Module32NextW(snapshot.value, &entry));
        return 0;
    }
    return 0;
}

std::uintptr_t RemoteLoadLibrary(DWORD pid) {
    const auto proc = GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "LoadLibraryW");
    HMODULE owner = nullptr;
    if (!proc || !GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                                         GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                     reinterpret_cast<LPCWSTR>(proc), &owner))
        return 0;
    wchar_t path[32768]{};
    if (!GetModuleFileNameW(owner, path, 32768))
        return 0;
    const wchar_t *name = wcsrchr(path, L'\\');
    name = name ? name + 1 : path;
    const auto base = RemoteModule(pid, name);
    if (!base)
        return 0;
    return base + (reinterpret_cast<std::uintptr_t>(proc) - reinterpret_cast<std::uintptr_t>(owner));
}

bool RunRemote(HANDLE process, std::uintptr_t address, void *argument, DWORD &result) {
    Handle thread(CreateRemoteThread(process, nullptr, 0, reinterpret_cast<LPTHREAD_START_ROUTINE>(address),
                                     argument, 0, nullptr));
    if (!thread.value)
        return false;
    // The caller terminates its newly created child on failure, including timeout.
    const DWORD waited = WaitForSingleObject(thread.value, 15000);
    if (waited != WAIT_OBJECT_0) {
        if (waited == WAIT_TIMEOUT)
            SetLastError(ERROR_TIMEOUT);
        return false;
    }
    return GetExitCodeThread(thread.value, &result) != FALSE;
}
} // namespace

int wmain(int argc, wchar_t **argv) {
    if (argc < 2) {
        std::fwprintf(
            stderr,
            L"Usage: LaunchProbe.exe game.exe [--pid-file new-file] [--game-args engine-arguments]\n");
        return 2;
    }
    const wchar_t *pidPath = nullptr;
    std::wstring gameArgs;
    for (int i = 2; i < argc; ++i) {
        if (!std::wcscmp(argv[i], L"--pid-file") && i + 1 < argc && !pidPath)
            pidPath = argv[++i];
        else if (!std::wcscmp(argv[i], L"--game-args") && i + 1 < argc && gameArgs.empty())
            gameArgs = argv[++i];
        else {
            std::fwprintf(stderr, L"Unknown or incomplete launcher option.\n");
            return 2;
        }
    }
    const auto game = FullPath(argv[1]);
    if (game.empty() || game.find(L'\"') != std::wstring::npos || !IsX86(game)) {
        std::fwprintf(stderr, L"Expected a readable Windows x86 game EXE.\n");
        return 2;
    }
    wchar_t self[32768]{};
    DWORD n = GetModuleFileNameW(nullptr, self, 32768);
    if (!n || n >= 32768)
        return 2;
    std::wstring folder(self);
    folder.resize(folder.find_last_of(L"\\/") + 1);
    const std::wstring dll = folder + L"FreedomFightersVRProbe.dll";
    if (!IsX86(dll)) {
        std::fwprintf(stderr, L"Missing x86 DLL beside launcher: %ls\n", dll.c_str());
        return 2;
    }
    // Resolve our own export without executing DllMain in the launcher.
    HMODULE local = LoadLibraryExW(dll.c_str(), nullptr, DONT_RESOLVE_DLL_REFERENCES);
    if (!local)
        return 2;
    const auto start = GetProcAddress(local, "FFVR_Start");
    const std::uintptr_t startRva =
        start ? reinterpret_cast<std::uintptr_t>(start) - reinterpret_cast<std::uintptr_t>(local) : 0;
    FreeLibrary(local);
    if (!startRva) {
        std::fwprintf(stderr, L"Probe has no FFVR_Start export.\n");
        return 2;
    }
    const std::wstring working = game.substr(0, game.find_last_of(L"\\/"));
    std::wstring command = L"\"" + game + L"\"";
    if (!gameArgs.empty())
        command += L" " + gameArgs;
    wchar_t backgroundTest[2]{};
    if (GetEnvironmentVariableW(L"FFVR_BACKGROUND_TEST", backgroundTest, 2) == 1 &&
        backgroundTest[0] == L'1') {
        FILE *log = _wfopen((folder + L"game-command.txt").c_str(), L"wb");
        if (log) {
            std::fwprintf(log, L"%ls\n", command.c_str());
            std::fclose(log);
        }
    }
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION child{};
    if (!CreateProcessW(game.c_str(), command.data(), nullptr, nullptr, FALSE, 0, nullptr, working.c_str(),
                        &startup, &child)) {
        std::fwprintf(stderr, L"CreateProcess failed: %lu\n", GetLastError());
        return 1;
    }
    Handle process(child.hProcess), primary(child.hThread);
    auto fail = [&](const wchar_t *step) {
        DWORD error = GetLastError();
        TerminateProcess(process.value, 1);
        WaitForSingleObject(process.value, 5000);
        std::fwprintf(stderr, L"%ls failed (Win32 %lu). The newly started child was stopped.\n", step, error);
        return 1;
    };
    // Let the child's loader initialize Kernel32/KernelBase and its module list.
    // Toolhelp cannot reliably enumerate a newly created suspended process.
    std::uintptr_t loadAddress = 0;
    const ULONGLONG deadline = GetTickCount64() + 10000;
    while (GetTickCount64() < deadline) {
        if (WaitForSingleObject(process.value, 0) == WAIT_OBJECT_0) {
            std::fwprintf(stderr, L"Game exited before diagnostic bootstrap.\n");
            return 1;
        }
        loadAddress = RemoteLoadLibrary(child.dwProcessId);
        if (loadAddress)
            break;
        Sleep(100);
    }
    if (!loadAddress)
        SetLastError(ERROR_TIMEOUT);
    if (!loadAddress)
        return fail(L"Resolving remote LoadLibraryW");
    const SIZE_T bytes = (dll.size() + 1) * sizeof(wchar_t);
    void *remotePath =
        VirtualAllocEx(process.value, nullptr, bytes, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    SIZE_T written = 0;
    if (!remotePath || !WriteProcessMemory(process.value, remotePath, dll.c_str(), bytes, &written) ||
        written != bytes)
        return fail(L"Writing probe path");
    DWORD remoteDll = 0;
    if (!RunRemote(process.value, loadAddress, remotePath, remoteDll) || !remoteDll)
        return fail(L"Loading diagnostic DLL");
    VirtualFreeEx(process.value, remotePath, 0, MEM_RELEASE);
    const auto probeBase = RemoteModule(child.dwProcessId, L"FreedomFightersVRProbe.dll");
    if (!probeBase || probeBase != static_cast<std::uintptr_t>(remoteDll)) {
        SetLastError(ERROR_DLL_INIT_FAILED);
        return fail(L"Validating loaded probe module");
    }
    DWORD started = 0;
    if (!RunRemote(process.value, probeBase + startRva, nullptr, started))
        return fail(L"Starting diagnostic worker");
    if (started != 1) {
        SetLastError(ERROR_DLL_INIT_FAILED);
        return fail(L"Starting diagnostic worker");
    }
    if (pidPath) {
        Handle pidFile(
            CreateFileW(pidPath, GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr));
        char text[32]{};
        const int length = std::snprintf(text, sizeof(text), "%lu", child.dwProcessId);
        DWORD count = 0;
        if (pidFile.value == INVALID_HANDLE_VALUE ||
            !WriteFile(pidFile.value, text, DWORD(length), &count, nullptr) || count != DWORD(length))
            return fail(L"Writing new game PID file");
    }
    std::wprintf(L"Freedom Fighters adapter started. PID=%lu\nTrace: %lsFreedomFightersVR.trace.jsonl\n"
                 L"Headset display and controllers use the separate FFVRHost.exe process.\n",
                 child.dwProcessId, folder.c_str());
    return 0;
}
