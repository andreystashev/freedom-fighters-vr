#pragma once
#include <d3d8.h>
#include <array>
#include <cstdint>
#include <cstring>
#include "ffvr_native_camera.hpp"
namespace ffvr::skinpass {
// Replay the original GPU skin stream and shader. Never lock WRITEONLY buffers,
// copy unrelated engine geometry, or reskin vertices on the CPU.
struct Appearance {
    IDirect3DBaseTexture8 *texture = nullptr;
    DWORD shader = 0;
    UINT minimum = 0, vertices = 0, start = 0, triangles = 0;
    float lighting[36]{};
    bool valid = false;
};
struct Draw {
    D3DPRIMITIVETYPE type{};
    UINT minimum = 0, vertices = 0, start = 0, triangles = 0, base = 0, stride = 0;
    std::uint64_t request = 0;
    unsigned appearance = 8;
    IDirect3DVertexBuffer8 *vertex = nullptr;
    IDirect3DIndexBuffer8 *index = nullptr;
    float constants[384]{};
};
inline thread_local std::array<Appearance, 8> appearances{};
inline thread_local std::array<Draw, 8> draws{};
inline thread_local std::uint64_t owner = 0;
inline thread_local unsigned count = 0;
inline thread_local bool replaying = false;
inline std::uint64_t rendered = 0, failed = 0;
inline thread_local DWORD restoreState = 0;
inline HRESULT lastFailure = S_OK;
inline void Reset(Draw &draw) {
    if (draw.vertex)
        draw.vertex->Release();
    if (draw.index)
        draw.index->Release();
    draw = {};
}
inline void Clear(IDirect3DDevice8 *) {
    for (unsigned i = 0; i < count; ++i)
        Reset(draws[i]);
    count = 0;
}
inline void ClearAppearances(IDirect3DDevice8 *device) {
    Clear(device);
    for (auto &appearance : appearances) {
        if (appearance.texture)
            appearance.texture->Release();
        appearance = {};
    }
    owner = 0;
    if (restoreState && device)
        device->DeleteStateBlock(restoreState);
    restoreState = 0;
}
inline void Capture(IDirect3DDevice8 *device, D3DPRIMITIVETYPE type, UINT minimum, UINT vertices, UINT start,
                    UINT triangles) {
    if (replaying || count >= draws.size() || !vertices || vertices > 20000 || triangles > 20000 ||
        (type != D3DPT_TRIANGLELIST && type != D3DPT_TRIANGLESTRIP))
        return;
    const auto identity = FFVRNativeCamera::SkinIdentity();
    if (!identity)
        return;
    if (identity != owner) {
        ClearAppearances(device);
        owner = identity;
    }
    unsigned appearance = 8, empty = 8;
    for (unsigned i = 0; i < 8; ++i) {
        const auto &candidate = appearances[i];
        if (!candidate.valid) {
            if (empty == 8)
                empty = i;
            continue;
        }
        if (candidate.minimum == minimum && candidate.vertices == vertices && candidate.start == start &&
            candidate.triangles == triangles) {
            appearance = i;
            break;
        }
    }
    IDirect3DSurface8 *target = nullptr, *backbuffer = nullptr;
    const bool colour = SUCCEEDED(device->GetRenderTarget(&target)) &&
                        SUCCEEDED(device->GetBackBuffer(0, D3DBACKBUFFER_TYPE_MONO, &backbuffer)) && target &&
                        target == backbuffer;
    if (target)
        target->Release();
    if (backbuffer)
        backbuffer->Release();
    if (colour) {
        IDirect3DBaseTexture8 *texture = nullptr;
        DWORD writes = 0, shader = 0;
        device->GetRenderState(D3DRS_COLORWRITEENABLE, &writes);
        if ((writes & 7) && SUCCEEDED(device->GetVertexShader(&shader)) && shader &&
            SUCCEEDED(device->GetTexture(0, &texture)) && texture) {
            const auto slot = appearance != 8 ? appearance : empty;
            if (slot != 8) {
                auto &saved = appearances[slot];
                if (saved.texture)
                    saved.texture->Release();
                saved = {texture, shader, minimum, vertices, start, triangles, {}, true};
                device->GetVertexShaderConstant(8, saved.lighting, 9);
                appearance = slot;
                texture = nullptr;
            }
        }
        if (texture)
            texture->Release();
    }
    if (appearance == 8)
        return;
    float matrix[16]{};
    std::uint64_t request = 0;
    if (!FFVRNativeCamera::SkinView(matrix, request))
        return;
    for (unsigned i = 0; i < count; ++i)
        if (draws[i].minimum == minimum && draws[i].vertices == vertices && draws[i].start == start &&
            draws[i].triangles == triangles)
            return;
    auto &draw = draws[count];
    draw.type = type;
    draw.minimum = minimum;
    draw.vertices = vertices;
    draw.start = start;
    draw.triangles = triangles;
    draw.request = request;
    draw.appearance = appearance;
    HRESULT result = device->GetStreamSource(0, &draw.vertex, &draw.stride);
    if (SUCCEEDED(result))
        result = device->GetIndices(&draw.index, &draw.base);
    if (SUCCEEDED(result) && draw.vertex && draw.index && draw.stride == 52)
        result = device->GetVertexShaderConstant(0, draw.constants, 96);
    else
        result = D3DERR_INVALIDCALL;
    if (SUCCEEDED(result))
        ++count;
    else {
        Reset(draw);
        ++failed;
        lastFailure = result;
    }
}
inline void Render(IDirect3DDevice8 *device) {
    if (!count)
        return;
    float matrix[16]{}, projection[16]{};
    std::uint64_t request = 0;
    if (!FFVRNativeCamera::SkinView(matrix, request, projection)) {
        Clear(device);
        return;
    }
    DWORD vertexShader = 0, pixelShader = 0;
    UINT base = 0, stride = 0;
    IDirect3DIndexBuffer8 *indices = nullptr;
    IDirect3DVertexBuffer8 *vertex = nullptr;
    D3DVIEWPORT8 viewport{};
    IDirect3DSurface8 *target = nullptr, *depth = nullptr;
    HRESULT result = restoreState ? device->CaptureStateBlock(restoreState)
                                  : device->CreateStateBlock(D3DSBT_ALL, &restoreState);
    const bool saved = SUCCEEDED(result) && restoreState && SUCCEEDED(device->GetViewport(&viewport)) &&
                       SUCCEEDED(device->GetRenderTarget(&target)) && target &&
                       SUCCEEDED(device->GetDepthStencilSurface(&depth)) && depth &&
                       SUCCEEDED(device->GetIndices(&indices, &base)) &&
                       SUCCEEDED(device->GetStreamSource(0, &vertex, &stride)) &&
                       SUCCEEDED(device->GetVertexShader(&vertexShader)) &&
                       SUCCEEDED(device->GetPixelShader(&pixelShader));
    if (saved)
        result = device->BeginScene();
    else
        result = D3DERR_INVALIDCALL;
    if (SUCCEEDED(result)) {
        replaying = true;
        device->SetPixelShader(0);
        device->SetRenderState(D3DRS_LIGHTING, FALSE);
        device->SetRenderState(D3DRS_FOGENABLE, FALSE);
        device->SetRenderState(D3DRS_CLIPPLANEENABLE, 0);
        device->SetRenderState(D3DRS_ZENABLE, D3DZB_TRUE);
        device->SetRenderState(D3DRS_ZWRITEENABLE, TRUE);
        device->SetRenderState(D3DRS_ZFUNC, D3DCMP_LESSEQUAL);
        device->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
        device->SetRenderState(D3DRS_STENCILENABLE, FALSE);
        device->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
        device->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
        device->SetRenderState(D3DRS_COLORWRITEENABLE, 15);
        device->SetRenderState(D3DRS_FILLMODE, D3DFILL_SOLID);
        device->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_MODULATE);
        device->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
        device->SetTextureStageState(0, D3DTSS_COLORARG2, D3DTA_DIFFUSE);
        device->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
        device->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
        device->SetTextureStageState(0, D3DTSS_TEXCOORDINDEX, 0);
        device->SetTextureStageState(0, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_DISABLE);
        device->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
        device->SetTextureStageState(1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
        for (unsigned i = 0; i < count; ++i) {
            const auto &draw = draws[i];
            if (draw.request != request || draw.appearance >= 8)
                continue;
            const auto &appearance = appearances[draw.appearance];
            result = device->SetVertexShader(appearance.shader);
            if (SUCCEEDED(result))
                result = device->SetStreamSource(0, draw.vertex, draw.stride);
            if (SUCCEEDED(result))
                result = device->SetIndices(draw.index, draw.base);
            if (SUCCEEDED(result))
                result = device->SetVertexShaderConstant(0, draw.constants, 96);
            if (SUCCEEDED(result))
                result = device->SetVertexShaderConstant(0, matrix, 4);
            if (SUCCEEDED(result))
                result = device->SetVertexShaderConstant(8, appearance.lighting, 9);
            if (SUCCEEDED(result))
                result = device->SetTexture(0, appearance.texture);
            if (SUCCEEDED(result))
                result = device->DrawIndexedPrimitive(draw.type, draw.minimum, draw.vertices, draw.start,
                                                      draw.triangles);
            if (SUCCEEDED(result))
                ++rendered;
            else {
                ++failed;
                lastFailure = result;
            }
        }
        device->EndScene();
        replaying = false;
        device->ApplyStateBlock(restoreState);
        device->SetIndices(indices, base);
        device->SetStreamSource(0, vertex, stride);
        device->SetVertexShader(vertexShader);
        device->SetPixelShader(pixelShader);
        device->SetRenderTarget(target, depth);
        device->SetViewport(&viewport);
    } else {
        ++failed;
        lastFailure = result;
    }
    if (target)
        target->Release();
    if (depth)
        depth->Release();
    if (indices)
        indices->Release();
    if (vertex)
        vertex->Release();
    Clear(device);
}
} // namespace ffvr::skinpass
