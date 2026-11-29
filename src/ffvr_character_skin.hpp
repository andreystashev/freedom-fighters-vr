#pragma once
#include "ffvr_character_math.hpp"
namespace ffvr::character {
// Fingerprinted Freedom GPU skin stream, observed at the owned protagonist's
// 618113 upload / DrawIndexedPrimitive: XYZ, 3 weights, packed register offsets,
// normal, ARGB diffuse, UV. Offsets address c17..c94 in three-register matrices.
struct SkinVertex {
    Vec3 position;
    float weights[3];
    unsigned char offsets[4];
    Vec3 normal;
    std::uint32_t diffuse;
    float uv[2];
};
struct SkinResult {
    Vec3 position;
    std::uint32_t diffuse;
    float uv[2];
};
static_assert(sizeof(SkinVertex) == 52 && sizeof(SkinResult) == 24);
inline bool Skin(const SkinVertex &source, const float *constants, SkinResult &result) {
    if (!constants || !Finite(source.position) || !Finite(source.normal) || !std::isfinite(source.uv[0]) ||
        !std::isfinite(source.uv[1]))
        return false;
    float weights[4] = {source.weights[0], source.weights[1], source.weights[2],
                        1 - source.weights[0] - source.weights[1] - source.weights[2]};
    Vec3 position{}, normal{};
    for (unsigned i = 0; i < 4; ++i) {
        const float weight = weights[i];
        if (!std::isfinite(weight) || weight < -.001f || weight > 1.001f)
            return false;
        if (weight <= 0)
            continue;
        const unsigned offset = source.offsets[i];
        if (offset % 3 || offset > 75)
            return false;
        const auto *matrix = constants + (17 + offset) * 4;
        for (unsigned row = 0; row < 3; ++row) {
            const auto *r = matrix + row * 4;
            for (unsigned j = 0; j < 4; ++j)
                if (!std::isfinite(r[j]))
                    return false;
            reinterpret_cast<float *>(&position)[row] +=
                weight *
                (r[0] * source.position.x + r[1] * source.position.y + r[2] * source.position.z + r[3]);
            reinterpret_cast<float *>(&normal)[row] +=
                weight * (r[0] * source.normal.x + r[1] * source.normal.y + r[2] * source.normal.z);
        }
    }
    if (!Finite(position) || !Finite(normal))
        return false;
    float colour[3] = {constants[16 * 4], constants[16 * 4 + 1], constants[16 * 4 + 2]};
    for (unsigned light = 0; light < 4; ++light) {
        const auto *direction = constants + (8 + 2 * light) * 4;
        const auto *rgb = direction + 4;
        const float strength =
            std::max(0.f, normal.x * direction[0] + normal.y * direction[1] + normal.z * direction[2]);
        for (unsigned channel = 0; channel < 3; ++channel)
            colour[channel] += strength * rgb[channel];
    }
    std::uint32_t diffuse = source.diffuse & 0xFF000000;
    for (unsigned channel = 0; channel < 3; ++channel) {
        if (!std::isfinite(colour[channel]))
            return false;
        const unsigned shift = (2 - channel) * 8;
        const auto value = unsigned(
            std::lround(std::clamp(colour[channel], 0.f, 1.f) * float((source.diffuse >> shift) & 255)));
        diffuse |= value << shift;
    }
    result = {position, diffuse, {source.uv[0], source.uv[1]}};
    return true;
}
inline bool CameraVertex(const SkinResult &source, const float *clip, const float *projection,
                         SkinResult &result) {
    if (!clip || !projection || projection[0] <= 0 || projection[5] <= 0)
        return false;
    const auto point = [&](unsigned row) {
        return clip[row * 4] * source.position.x + clip[row * 4 + 1] * source.position.y +
               clip[row * 4 + 2] * source.position.z + clip[row * 4 + 3];
    };
    const float z = point(3);
    const Vec3 position{(point(0) - projection[8] * z) / projection[0],
                        (point(1) - projection[9] * z) / projection[5], z};
    if (!Finite(position))
        return false;
    result = source;
    result.position = position;
    return true;
}
} // namespace ffvr::character
