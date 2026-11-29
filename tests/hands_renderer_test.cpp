#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <d3d11.h>
#include "../src/ffvr_hands_renderer.hpp"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace {
unsigned checks = 0;
void Check(bool ok, const char *text) {
    ++checks;
    if (!ok) {
        std::fprintf(stderr, "FAIL: %s (Win32 %lu)\n", text, GetLastError());
        std::exit(1);
    }
}
void HR(HRESULT hr, const char *text) {
    if (FAILED(hr)) {
        std::fprintf(stderr, "HRESULT 0x%08lx: %s\n", static_cast<unsigned long>(hr), text);
        std::exit(1);
    }
}
void Save(const wchar_t *path, const std::vector<unsigned char> &pixels, unsigned width, unsigned height) {
    FILE *file = _wfopen(path, L"wb");
    Check(file != nullptr, "fixture output writable");
    BITMAPFILEHEADER header{};
    header.bfType = 0x4d42;
    header.bfOffBits = sizeof(header) + sizeof(BITMAPINFOHEADER);
    header.bfSize = header.bfOffBits + static_cast<DWORD>(pixels.size());
    BITMAPINFOHEADER info{};
    info.biSize = sizeof(info);
    info.biWidth = width;
    info.biHeight = -static_cast<LONG>(height);
    info.biPlanes = 1;
    info.biBitCount = 32;
    info.biCompression = BI_RGB;
    info.biSizeImage = static_cast<DWORD>(pixels.size());
    Check(std::fwrite(&header, sizeof(header), 1, file) == 1 &&
              std::fwrite(&info, sizeof(info), 1, file) == 1 &&
              std::fwrite(pixels.data(), pixels.size(), 1, file) == 1,
          "fixture pixels written");
    std::fclose(file);
}
std::vector<unsigned char> Read(ID3D11DeviceContext *context, ID3D11Texture2D *source,
                                ID3D11Texture2D *staging, unsigned width, unsigned height) {
    context->CopyResource(staging, source);
    D3D11_MAPPED_SUBRESOURCE map{};
    HR(context->Map(staging, 0, D3D11_MAP_READ, 0, &map), "readback map");
    std::vector<unsigned char> pixels(width * height * 4);
    for (unsigned y = 0; y < height; ++y)
        std::memcpy(pixels.data() + y * width * 4, static_cast<unsigned char *>(map.pData) + y * map.RowPitch,
                    width * 4);
    context->Unmap(staging, 0);
    return pixels;
}
} // namespace
int wmain(int argc, wchar_t **argv) {
    // Pure offscreen WARP fixture: creates no window, XR session, game process or input.
    ID3D11Device *device = nullptr;
    ID3D11DeviceContext *context = nullptr;
    D3D_FEATURE_LEVEL level{};
    HR(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &device,
                         &level, &context),
       "offscreen WARP device");
    constexpr unsigned size = 640;
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = desc.Height = size;
    desc.MipLevels = desc.ArraySize = 1;
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.Usage = D3D11_USAGE_DEFAULT;
    desc.BindFlags = D3D11_BIND_RENDER_TARGET;
    ID3D11Texture2D *target = nullptr;
    ID3D11Texture2D *staging = nullptr;
    ID3D11RenderTargetView *view = nullptr;
    HR(device->CreateTexture2D(&desc, nullptr, &target), "fixture color target");
    HR(device->CreateRenderTargetView(target, nullptr, &view), "fixture RTV");
    desc.Usage = D3D11_USAGE_STAGING;
    desc.BindFlags = 0;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    HR(device->CreateTexture2D(&desc, nullptr, &staging), "fixture staging texture");
    {
        ffvr::hands::Renderer renderer;
        Check(renderer.Initialize(device), "renderer shaders and D3D state initialize");
        std::array<ffvr::hands::Controller, 2> hands{};
        for (unsigned side = 0; side < 2; ++side) {
            auto &hand = hands[side];
            hand.gripValid = hand.aimValid = true;
            hand.sampleTick = 100;
            hand.grip.position = {side ? .18f : -.18f, -.12f, -.48f};
            hand.aim = hand.grip;
            hand.trigger = side ? .7f : .2f;
            hand.squeeze = side ? .5f : .1f;
        }
        D3D11_VIEWPORT viewport{0, 0, float(size), float(size), 0, 1};
        const float background[4] = {.025f, .035f, .05f, 1};
        unsigned counts[2][2]{};
        std::vector<unsigned char> left;
        for (unsigned eyeIndex = 0; eyeIndex < 2; ++eyeIndex) {
            ffvr::hands::Eye eye;
            eye.pose.position.x = eyeIndex ? .032f : -.032f;
            eye.angleLeft = eyeIndex ? -.72f : -.84f;
            eye.angleRight = eyeIndex ? .84f : .72f;
            context->ClearRenderTargetView(view, background);
            Check(renderer.Render(context, view, viewport, eye, hands, 120, true), "per-eye proxy draw");
            Check(renderer.LastVertexCount() > 1000, "draw submits procedural mesh");
            auto pixels = Read(context, target, staging, size, size);
            for (std::size_t p = 0; p < pixels.size(); p += 4) {
                if (pixels[p] > 100 && pixels[p + 2] < 80)
                    ++counts[eyeIndex][0];
                if (pixels[p + 2] > 150 && pixels[p] < 100)
                    ++counts[eyeIndex][1];
            }
            Check(counts[eyeIndex][0] > 100 && counts[eyeIndex][1] > 100,
                  "both colored hands rasterize in eye");
            if (argc > 1) {
                const std::wstring path = std::wstring(argv[1]) + (eyeIndex ? L"-right.bmp" : L"-left.bmp");
                Save(path.c_str(), pixels, size, size);
            }
            if (!eyeIndex)
                left = pixels;
            else
                Check(pixels != left, "eye poses and FOV produce distinct stereo pixels");
        }
        context->ClearRenderTargetView(view, background);
        const auto blank = Read(context, target, staging, size, size);
        ffvr::hands::Eye eye;
        Check(renderer.Render(context, view, viewport, eye, hands, 251, true) &&
                  renderer.LastVertexCount() == 0,
              "stale tracking emits no geometry");
        Check(Read(context, target, staging, size, size) == blank, "hidden hand pass preserves background");
        Check(renderer.Render(context, view, viewport, eye, hands, 120, false) &&
                  renderer.LastVertexCount() == 0,
              "unfocused session emits no geometry");
        Check(Read(context, target, staging, size, size) == blank, "focus loss preserves background");
        std::printf("WARP hand pixels L=(%u blue,%u orange) R=(%u blue,%u orange)\n", counts[0][0],
                    counts[0][1], counts[1][0], counts[1][1]);
    }
    context->ClearState();
    staging->Release();
    view->Release();
    target->Release();
    context->Release();
    device->Release();
    std::printf("Hands renderer checks passed: %u\n", checks);
}
