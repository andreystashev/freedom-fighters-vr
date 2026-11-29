#pragma once
#include <windows.h>
#include <d3d8.h>
#include <unordered_map>
#include <vector>
#include "ffvr_buffer_shadow_math.hpp"
namespace ffvr::buffers {
// Capture CPU bytes before the game's own successful Unlock. Never read-lock
// a WRITEONLY GPU resource. Private-data generations prevent COM pointer reuse
// from treating a new buffer as the previous allocation.
inline const GUID generationId = {
    0x6e992f18, 0x1123, 0x46ed, {0xac, 0x73, 0x3c, 0x4d, 0xab, 0x95, 0x20, 0x66}};
struct Pending {
    UINT offset = 0, size = 0;
    const BYTE *pointer = nullptr;
};
struct Entry {
    std::uint64_t generation = 0, touched = 0;
    Bytes bytes;
    Pending pending;
    unsigned locks = 0;
    bool nested = false;
};
struct Stats {
    std::uint64_t locks = 0, bytesCopied = 0, reads = 0, misses = 0, dropped = 0;
    std::size_t memory = 0;
};
inline SRWLOCK mutex = SRWLOCK_INIT;
inline std::unordered_map<std::uintptr_t, Entry> entries;
inline std::uint64_t nextGeneration = 1;
inline Stats statistics;
constexpr std::size_t MaxMemory = 64 * 1024 * 1024, MaxBuffer = 16 * 1024 * 1024, MaxEntries = 64;
inline bool GameCaller(std::uintptr_t caller) {
    const auto base = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    return caller >= base + 0x1000 && caller < base + 0x275618;
}
inline bool Generation(IDirect3DResource8 *resource, std::uint64_t &generation) {
    DWORD size = sizeof(generation);
    return SUCCEEDED(resource->GetPrivateData(generationId, &generation, &size)) &&
           size == sizeof(generation) && generation;
}
inline UINT Size(IDirect3DResource8 *resource) {
    const auto type = resource->GetType();
    if (type == D3DRTYPE_VERTEXBUFFER) {
        D3DVERTEXBUFFER_DESC desc{};
        return SUCCEEDED(reinterpret_cast<IDirect3DVertexBuffer8 *>(resource)->GetDesc(&desc)) ? desc.Size
                                                                                               : 0;
    }
    if (type == D3DRTYPE_INDEXBUFFER) {
        D3DINDEXBUFFER_DESC desc{};
        return SUCCEEDED(reinterpret_cast<IDirect3DIndexBuffer8 *>(resource)->GetDesc(&desc)) ? desc.Size : 0;
    }
    return 0;
}
inline void Begin(IDirect3DResource8 *resource, UINT offset, UINT size, const BYTE *pointer, DWORD flags) {
    if (!resource || !pointer)
        return;
    const UINT total = Size(resource);
    if (!total || total > MaxBuffer || offset >= total)
        return;
    if (!size)
        size = total - offset;
    if (size > total - offset)
        return;
    std::uint64_t generation = 0;
    AcquireSRWLockExclusive(&mutex);
    struct Unlock {
        ~Unlock() { ReleaseSRWLockExclusive(&mutex); }
    } unlock;
    if (!Generation(resource, generation)) {
        generation = nextGeneration++;
        if (FAILED(resource->SetPrivateData(generationId, &generation, sizeof(generation), 0))) {
            ++statistics.dropped;
            return;
        }
    }
    const auto key = reinterpret_cast<std::uintptr_t>(resource);
    auto found = entries.find(key);
    if (found != entries.end() &&
        (found->second.generation != generation || found->second.bytes.Size() != total)) {
        statistics.memory -= found->second.bytes.Size();
        entries.erase(found);
        found = entries.end();
    }
    if (found == entries.end()) {
        while (entries.size() >= MaxEntries || statistics.memory + total > MaxMemory) {
            auto oldest = entries.end();
            for (auto it = entries.begin(); it != entries.end(); ++it)
                if (!it->second.locks &&
                    (oldest == entries.end() || it->second.touched < oldest->second.touched))
                    oldest = it;
            if (oldest == entries.end()) {
                ++statistics.dropped;
                return;
            }
            statistics.memory -= oldest->second.bytes.Size();
            entries.erase(oldest);
            ++statistics.dropped;
        }
        auto &entry = entries[key];
        entry.generation = generation;
        entry.bytes.Reset(total);
        statistics.memory += total;
        found = entries.find(key);
    }
    auto &entry = found->second;
    entry.touched = GetTickCount64();
    if (flags & D3DLOCK_DISCARD)
        entry.bytes.Discard();
    if (entry.locks++) {
        entry.nested = true;
        entry.bytes.Discard();
        ++statistics.dropped;
    } else {
        entry.pending = {offset, size, pointer};
        entry.nested = false;
    }
    ++statistics.locks;
}
inline void End(IDirect3DResource8 *resource) {
    AcquireSRWLockExclusive(&mutex);
    const auto found = entries.find(reinterpret_cast<std::uintptr_t>(resource));
    if (found != entries.end() && found->second.locks) {
        auto &entry = found->second;
        const auto pending = entry.pending;
        if (!--entry.locks && !entry.nested) {
            if (entry.bytes.Write(pending.offset, pending.pointer, pending.size))
                statistics.bytesCopied += pending.size;
            else
                ++statistics.dropped;
        }
        entry.touched = GetTickCount64();
    }
    ReleaseSRWLockExclusive(&mutex);
}
inline bool Read(IDirect3DResource8 *resource, UINT offset, void *target, UINT size) {
    if (!resource)
        return false;
    std::uint64_t generation = 0;
    const bool identified = Generation(resource, generation);
    AcquireSRWLockExclusive(&mutex);
    ++statistics.reads;
    const auto found = entries.find(reinterpret_cast<std::uintptr_t>(resource));
    const bool okay = identified && found != entries.end() && found->second.generation == generation &&
                      !found->second.locks && found->second.bytes.Read(offset, target, size);
    if (okay)
        found->second.touched = GetTickCount64();
    else
        ++statistics.misses;
    ReleaseSRWLockExclusive(&mutex);
    return okay;
}
inline Stats GetStats() {
    AcquireSRWLockShared(&mutex);
    const auto result = statistics;
    ReleaseSRWLockShared(&mutex);
    return result;
}
inline void Invalidate(IDirect3DResource8 *resource) {
    AcquireSRWLockExclusive(&mutex);
    const auto it = entries.find(reinterpret_cast<std::uintptr_t>(resource));
    if (it != entries.end())
        it->second.bytes.Discard();
    ReleaseSRWLockExclusive(&mutex);
}
inline void Clear() {
    AcquireSRWLockExclusive(&mutex);
    entries.clear();
    statistics.memory = 0;
    ReleaseSRWLockExclusive(&mutex);
}
} // namespace ffvr::buffers
