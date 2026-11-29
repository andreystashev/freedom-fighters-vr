#pragma once
#include <windows.h>
#include <cstdio>
#include <cwchar>
#include <string>
namespace ffvr {
// Every process retains a live latest log and an immutable per-launch path.
// Hard links let existing fprintf calls update both without a second logger.
inline FILE *OpenSessionLog(const std::wstring &folder, const wchar_t *name) {
    const auto logs = folder + L"\\logs";
    CreateDirectoryW(logs.c_str(), nullptr);
    wchar_t stamp[96]{};
    SYSTEMTIME time{};
    GetSystemTime(&time);
    std::swprintf(stamp, 96, L"%04u%02u%02u-%02u%02u%02u-%lu-%llu", time.wYear, time.wMonth, time.wDay,
                  time.wHour, time.wMinute, time.wSecond, GetCurrentProcessId(), GetTickCount64());
    const auto session = logs + L"\\" + stamp;
    CreateDirectoryW(session.c_str(), nullptr);
    const auto latest = folder + L"\\" + name;
    // Detach the previous hard link before truncating the new latest file.
    const auto previous = session + L"\\previous-" + name;
    if (GetFileAttributesW(latest.c_str()) != INVALID_FILE_ATTRIBUTES &&
        !MoveFileW(latest.c_str(), previous.c_str()))
        return nullptr;
    FILE *file = _wfopen(latest.c_str(), L"wb");
    if (file)
        CreateHardLinkW((session + L"\\" + name).c_str(), latest.c_str(), nullptr);
    return file;
}
} // namespace ffvr
