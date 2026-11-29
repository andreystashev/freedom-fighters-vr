#pragma once
#include <windows.h>
#include <cstdio>
#include <cwchar>
#include <cstring>
#include <vector>
#include <set>
#include <string>
#include "ffvr_camera_math.hpp"
namespace ffvr::character {
// Bounded read-only snapshot from the owned private-desktop process. Never
// enabled in a normal user session; it neither scans nor opens another process.
inline void Research(std::uintptr_t image, std::uintptr_t actor, std::uintptr_t source, std::uintptr_t route,
                     const camera::Pose &root, const camera::Pose &view) {
    static bool captured = false;
    if (captured)
        return;
    wchar_t enabled[2]{};
    if (GetEnvironmentVariableW(L"FFVR_BACKGROUND_TEST", enabled, 2) != 1 || enabled[0] != L'1')
        return;
    if (GetEnvironmentVariableW(L"FFVR_CHARACTER_RESEARCH", enabled, 2) != 1 || enabled[0] != L'1')
        return;
    wchar_t config[32768]{};
    if (!GetEnvironmentVariableW(L"FFVR_CONFIG", config, 32768))
        return;
    auto *tail = std::wcsrchr(config, L'\\');
    if (!tail)
        return;
    *tail = 0;
    captured = true;
    const auto folder = std::wstring(config) + L"\\character-research";
    CreateDirectoryW(folder.c_str(), nullptr);
    FILE *index = _wfopen((folder + L"\\index.json").c_str(), L"wb");
    if (!index)
        return;
    std::fprintf(index, "{\"image\":%u,\"actor\":%u,\"source\":%u,\"route\":%u,\"root\":[", unsigned(image),
                 unsigned(actor), unsigned(source), unsigned(route));
    for (unsigned i = 0; i < 12; ++i)
        std::fprintf(index, "%s%.7g", i ? "," : "", double(reinterpret_cast<const float *>(&root)[i]));
    std::fputs("],\"view\":[", index);
    for (unsigned i = 0; i < 12; ++i)
        std::fprintf(index, "%s%.7g", i ? "," : "", double(reinterpret_cast<const float *>(&view)[i]));
    std::fputs("]", index);
    struct Node {
        std::uintptr_t at;
        unsigned depth;
    };
    std::vector<Node> queue{{actor, 0}, {source, 0}, {route, 0}};
    std::uintptr_t geometry = 0, engine = 0;
    SIZE_T got = 0;
    if (ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<void *>(actor + 8), &geometry, 4, &got) &&
        geometry)
        queue.push_back({geometry, 0});
    if (ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<void *>(image + 0x30039C), &engine, 4,
                          &got) &&
        engine)
        queue.push_back({engine, 0});
    const auto read = [&](std::uintptr_t at, std::uintptr_t &out) {
        return at && ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<void *>(at), &out, 4, &got) &&
               got == 4;
    };
    // Prioritize the held weapon and its locator chain before the bounded BFS.
    std::uintptr_t weapon = 0, locator = 0;
    if (read(actor + 0x658, weapon) && weapon) {
        queue.push_back({weapon, 0});
        if (read(weapon + 8, locator))
            for (unsigned i = 0; locator && i < 5; ++i) {
                queue.push_back({locator, 0});
                std::uintptr_t parent = 0;
                if (!read(locator + 0x50, parent) || parent == locator)
                    break;
                locator = parent;
            }
    }
    std::uintptr_t renderer = 0, resources = 0, table = 0, standing = 0, inverse = 0, primitive = 0,
                   cacheManager = 0, cache = 0, bones = 0;
    if (read(engine + 0x1AA3, renderer) && read(renderer + 0x18, resources) && read(resources, table) &&
        read(geometry + 0x6C, primitive)) {
        queue.push_back({renderer, 0});
        queue.push_back({resources, 0});
        std::uintptr_t get = 0;
        read(table + 0xBC, get);
        standing = get;
        read(table + 0xC0, get);
        inverse = get;
    }
    if (read(engine + 0x190F, cacheManager) && read(cacheManager, table)) {
        read(cacheManager + 0xBD, cache);
        queue.push_back({cacheManager, 0});
        if (bones)
            queue.push_back({bones, 0});
    }
    std::uintptr_t base = 0, definition = 0, lookup = 0, entry = 0, countBones = 0;
    if (read(renderer + 0x20, base) && base && primitive) {
        std::uintptr_t offset = 0;
        const auto record = base + primitive;
        queue.push_back({record, 0});
        if (read(record + 0x88, offset) && offset) {
            standing = base + offset;
            queue.push_back({standing, 0});
        }
        if (read(record + 0x8C, offset) && offset) {
            inverse = base + offset;
            queue.push_back({inverse, 0});
        }
        if (read(record + 0x90, offset) && offset) {
            definition = base + offset;
            queue.push_back({definition, 0});
        }
        if (read(record + 0x94, offset) && offset) {
            lookup = base + offset;
            queue.push_back({lookup, 0});
        }
        read(record + 0x7C, countBones);
    }
    if (cache) {
        std::uintptr_t tableAt = 0;
        std::uint16_t handle = 0;
        ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<void *>(geometry + 0x5A), &handle, 2, &got);
        if (handle && read(cache + 0x68, tableAt) && read(tableAt + 4 * (handle & 0xFFFu), entry) && entry) {
            unsigned char active = 0;
            ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<void *>(entry + 0x3F), &active, 1, &got);
            if (active && read(entry + 0x48, bones) && bones) {
                bones += 0x90;
                queue.push_back({bones, 0});
            }
            queue.push_back({entry, 0});
        }
        queue.push_back({cache, 0});
    }
    std::fprintf(
        index, ",\"resourceBase\":%u,\"definitions\":%u,\"lookup\":%u,\"countBones\":%u,\"cacheEntry\":%u",
        unsigned(base), unsigned(definition), unsigned(lookup), unsigned(countBones), unsigned(entry));
    std::fprintf(index,
                 ",\"renderer\":%u,\"resources\":%u,\"primitive\":%u,\"standing\":%u,\"inverse\":%u,"
                 "\"cacheManager\":%u,\"cache\":%u,\"bones\":%u,\"blocks\":[",
                 unsigned(renderer), unsigned(resources), unsigned(primitive), unsigned(standing),
                 unsigned(inverse), unsigned(cacheManager), unsigned(cache), unsigned(bones));
    std::set<std::uintptr_t> seen;
    unsigned count = 0;
    for (std::size_t n = 0; n < queue.size() && count < 128; ++n) {
        const auto node = queue[n];
        if (!node.at || !seen.insert(node.at).second)
            continue;
        MEMORY_BASIC_INFORMATION info{};
        if (!VirtualQuery(reinterpret_cast<void *>(node.at), &info, sizeof(info)) ||
            info.State != MEM_COMMIT || info.Type != MEM_PRIVATE ||
            (info.Protect & (PAGE_NOACCESS | PAGE_GUARD)))
            continue;
        const auto available = reinterpret_cast<std::uintptr_t>(info.BaseAddress) + info.RegionSize - node.at;
        const auto limit = node.at == engine ? 8192u : 4096u;
        const auto bytes = available < limit ? available : limit;
        std::vector<unsigned char> data(bytes);
        if (bytes < 64 ||
            !ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<void *>(node.at), data.data(), bytes,
                               &got) ||
            got != bytes)
            continue;
        wchar_t name[64]{};
        std::swprintf(name, 64, L"%08x.bin", unsigned(node.at));
        FILE *output = _wfopen((folder + L"\\" + name).c_str(), L"wb");
        if (!output)
            continue;
        std::fwrite(data.data(), data.size(), 1, output);
        std::fclose(output);
        std::fprintf(index, "%s{\"address\":%u,\"bytes\":%u,\"depth\":%u}", count ? "," : "",
                     unsigned(node.at), unsigned(bytes), node.depth);
        ++count;
        if (node.depth < 2 && queue.size() < 2048)
            for (std::size_t i = 0; i + 4 <= bytes; ++i) {
                std::uint32_t pointer = 0;
                std::memcpy(&pointer, data.data() + i, 4);
                if (pointer >= 0x10000 && pointer < 0x70000000 && !(pointer & 3) && !seen.count(pointer)) {
                    MEMORY_BASIC_INFORMATION target{};
                    if (VirtualQuery(reinterpret_cast<void *>(pointer), &target, sizeof(target)) &&
                        target.State == MEM_COMMIT && target.Type == MEM_PRIVATE &&
                        !(target.Protect & (PAGE_NOACCESS | PAGE_GUARD)))
                        queue.push_back({pointer, node.depth + 1});
                }
            }
    }
    std::fputs("]}\n", index);
    std::fclose(index);
}
} // namespace ffvr::character
