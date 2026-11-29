#pragma once
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <vector>
namespace ffvr::buffers {
struct Range {
    std::size_t begin = 0, end = 0;
};
class Bytes {
    std::vector<unsigned char> data;
    std::vector<Range> valid;

  public:
    void Reset(std::size_t size) {
        data.assign(size, 0);
        valid.clear();
    }
    void Discard() { valid.clear(); }
    std::size_t Size() const { return data.size(); }
    bool Write(std::size_t offset, const void *source, std::size_t size) {
        if (!source || !size || offset > data.size() || size > data.size() - offset)
            return false;
        std::memcpy(data.data() + offset, source, size);
        Range added{offset, offset + size};
        std::vector<Range> merged;
        merged.reserve(valid.size() + 1);
        for (const auto &range : valid) {
            if (range.end < added.begin)
                merged.push_back(range);
            else if (added.end < range.begin) {
                merged.push_back(added);
                added = range;
            } else {
                added.begin = std::min(added.begin, range.begin);
                added.end = std::max(added.end, range.end);
            }
        }
        merged.push_back(added);
        if (merged.size() > 128) {
            valid.clear();
            valid.push_back({offset, offset + size});
        } else
            valid = std::move(merged);
        return true;
    }
    bool Read(std::size_t offset, void *target, std::size_t size) const {
        if (!target || !size || offset > data.size() || size > data.size() - offset)
            return false;
        for (const auto &range : valid)
            if (range.begin <= offset && offset + size <= range.end) {
                std::memcpy(target, data.data() + offset, size);
                return true;
            }
        return false;
    }
};
} // namespace ffvr::buffers
