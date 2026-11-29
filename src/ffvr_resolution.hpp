#pragma once
#include <windows.h>
#include <string>
#include <vector>
#include <cctype>
namespace ffvr::resolution {
inline bool Locate(const std::string &text, std::size_t &begin, std::size_t &end) {
    if (text.find('\0') != std::string::npos)
        return false;
    unsigned count = 0;
    for (std::size_t line = 0; line < text.size();) {
        const auto newline = text.find('\n', line);
        const auto stop = newline == std::string::npos ? text.size() : newline;
        auto at = line;
        while (at < stop && (text[at] == ' ' || text[at] == '\t' ||
                             (at == 0 && text.compare(0, 3, "\xef\xbb\xbf") == 0))) {
            if (at == 0 && text.compare(0, 3, "\xef\xbb\xbf") == 0)
                at = 3;
            else
                ++at;
        }
        constexpr char key[] = "resolution";
        unsigned matched = 0;
        while (matched < 10 && at + matched < stop &&
               std::tolower(static_cast<unsigned char>(text[at + matched])) == key[matched])
            ++matched;
        if (matched == 10 && at + 10 < stop &&
            (text[at + 10] == ' ' || text[at + 10] == '\t' || text[at + 10] == '=')) {
            at += 10;
            while (at < stop && (text[at] == ' ' || text[at] == '\t' || text[at] == '='))
                ++at;
            auto tail = at;
            while (tail < stop && !std::isspace(static_cast<unsigned char>(text[tail])) && text[tail] != ';')
                ++tail;
            if (tail == at)
                return false;
            begin = at;
            end = tail;
            ++count;
        }
        if (newline == std::string::npos)
            break;
        line = newline + 1;
    }
    return count == 1;
}
inline bool Replace(const std::wstring &path, const std::string &expected, const std::string &value,
                    std::string *original = nullptr) {
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ, nullptr,
                              OPEN_EXISTING, 0, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return false;
    struct Close {
        HANDLE file;
        ~Close() { CloseHandle(file); }
    } close{file};
    LARGE_INTEGER size{};
    if (!GetFileSizeEx(file, &size) || size.QuadPart <= 0 || size.QuadPart > 1024 * 1024)
        return false;
    std::string text(std::size_t(size.QuadPart), '\0');
    DWORD read = 0;
    if (!ReadFile(file, text.data(), DWORD(text.size()), &read, nullptr) || read != text.size())
        return false;
    std::size_t begin = 0, end = 0;
    if (!Locate(text, begin, end))
        return false;
    const auto previous = text.substr(begin, end - begin);
    if (original)
        *original = previous;
    if (!expected.empty() && previous != expected)
        return true; // User changed it; preserve their value.
    if (previous == value)
        return true;
    text.replace(begin, end - begin, value);
    LARGE_INTEGER start{};
    DWORD written = 0;
    return SetFilePointerEx(file, start, nullptr, FILE_BEGIN) &&
           WriteFile(file, text.data(), DWORD(text.size()), &written, nullptr) && written == text.size() &&
           SetEndOfFile(file) && FlushFileBuffers(file);
}
class Lease {
    std::wstring path_, journal_;
    std::string before_, applied_;
    HANDLE mutex_ = nullptr;
    bool owns_ = false;
    static std::wstring Get(const std::wstring &file, const wchar_t *key) {
        wchar_t value[32768]{};
        GetPrivateProfileStringW(L"ResolutionLease", key, L"", value, 32768, file.c_str());
        return value;
    }
    static std::string Narrow(const std::wstring &value) { return {value.begin(), value.end()}; }

  public:
    ~Lease() {
        Restore();
        if (mutex_) {
            ReleaseMutex(mutex_);
            CloseHandle(mutex_);
        }
    }
    bool Begin(const std::wstring &path, const std::wstring &wanted, const std::wstring &journal) {
        if (wanted == L"Game settings" && GetFileAttributesW(journal.c_str()) == INVALID_FILE_ATTRIBUTES)
            return true;
        if (wanted != L"Game settings" && wanted != L"1280x720" && wanted != L"1600x900" &&
            wanted != L"1920x1080")
            return false;
        path_ = path;
        journal_ = journal;
        mutex_ = CreateMutexW(nullptr, FALSE, L"Local\\FreedomFightersVR-ResolutionLease");
        if (!mutex_)
            return false;
        const auto waited = WaitForSingleObject(mutex_, 0);
        if (waited != WAIT_OBJECT_0 && waited != WAIT_ABANDONED) {
            CloseHandle(mutex_);
            mutex_ = nullptr;
            return false;
        }
        const auto savedPath = Get(journal_, L"Path");
        if (!savedPath.empty()) {
            if (savedPath != path_)
                return false;
            const auto before = Get(journal_, L"Before"), applied = Get(journal_, L"Applied");
            if (!before.empty() && !applied.empty() && !Replace(path_, Narrow(applied), Narrow(before)))
                return false;
            DeleteFileW(journal_.c_str());
        }
        if (wanted == L"Game settings")
            return true;
        // Read without changing first, then journal before the actual update.
        applied_ = Narrow(wanted);
        if (!Replace(path_, applied_, applied_, &before_))
            return false;
        const std::wstring previous(before_.begin(), before_.end());
        if (!WritePrivateProfileStringW(L"ResolutionLease", L"Path", path_.c_str(), journal_.c_str()) ||
            !WritePrivateProfileStringW(L"ResolutionLease", L"Before", previous.c_str(), journal_.c_str()) ||
            !WritePrivateProfileStringW(L"ResolutionLease", L"Applied", wanted.c_str(), journal_.c_str()))
            return false;
        owns_ = true;
        std::string actualBefore;
        return Replace(path_, before_, applied_, &actualBefore) && actualBefore == before_;
    }
    bool Restore() {
        if (!owns_)
            return true;
        if (!Replace(path_, applied_, before_))
            return false;
        owns_ = false;
        DeleteFileW(journal_.c_str());
        return true;
    }
};
} // namespace ffvr::resolution
