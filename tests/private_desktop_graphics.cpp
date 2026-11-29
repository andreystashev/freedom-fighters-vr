#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <cstdio>
#include <cwchar>
#include <initializer_list>
#ifdef FFVR_D3D9
#include <d3d9.h>
#else
#include <d3d8.h>
#endif
int wmain() {
    HDESK original = GetThreadDesktop(GetCurrentThreadId());
    wchar_t name[80]{};
    std::swprintf(name, 80, L"FFVR-Capability-%lu", GetCurrentProcessId());
    HDESK test = CreateDesktopW(name, nullptr, nullptr, 0, GENERIC_ALL, nullptr);
    if (!test || !SetThreadDesktop(test)) {
        std::printf("private desktop unavailable %lu\n", GetLastError());
        return 2;
    }
    WNDCLASSW wc{};
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"FFVRCapability";
    RegisterClassW(&wc);
    HWND window = CreateWindowExW(WS_EX_NOACTIVATE, wc.lpszClassName, L"", WS_OVERLAPPED, 0, 0, 64, 64,
                                  nullptr, nullptr, wc.hInstance, nullptr);
#ifdef FFVR_D3D9
#ifdef FFVR_D3D9EX
    IDirect3D9Ex *d3d = nullptr;
    Direct3DCreate9Ex(D3D_SDK_VERSION, &d3d);
    IDirect3DDevice9Ex *device = nullptr;
#else
    auto *d3d = Direct3DCreate9(D3D_SDK_VERSION);
    IDirect3DDevice9 *device = nullptr;
#endif
#else
    auto *d3d = Direct3DCreate8(D3D_SDK_VERSION);
    IDirect3DDevice8 *device = nullptr;
#endif
    std::printf("interface=%d adapters=%u\n", d3d != nullptr, d3d ? d3d->GetAdapterCount() : 0);
    if (d3d) {
        D3DDISPLAYMODE mode{};
        HRESULT hr = d3d->GetAdapterDisplayMode(0, &mode);
        std::printf("displayMode=0x%08lx format=%u size=%ux%u\n", static_cast<unsigned long>(hr), mode.Format,
                    mode.Width, mode.Height);
        for (auto format : {D3DFMT_UNKNOWN, D3DFMT_X8R8G8B8}) {
            D3DPRESENT_PARAMETERS pp{};
            pp.Windowed = TRUE;
            pp.SwapEffect = D3DSWAPEFFECT_DISCARD;
            pp.hDeviceWindow = window;
            pp.BackBufferWidth = pp.BackBufferHeight = 64;
            pp.BackBufferFormat = format;
            DWORD flags = D3DCREATE_SOFTWARE_VERTEXPROCESSING | D3DCREATE_MULTITHREADED;
#ifdef FFVR_D3D9
            flags |= D3DCREATE_NOWINDOWCHANGES;
#endif
#ifdef FFVR_D3D9EX
#ifdef FFVR_BASE_CREATE
            hr = d3d->CreateDevice(0, D3DDEVTYPE_HAL, window, flags, &pp,
                                   reinterpret_cast<IDirect3DDevice9 **>(&device));
#else
            hr = d3d->CreateDeviceEx(0, D3DDEVTYPE_HAL, window, flags, &pp, nullptr, &device);
#endif
#else
            hr = d3d->CreateDevice(0, D3DDEVTYPE_HAL, window, flags, &pp, &device);
#endif
            std::printf("CreateDevice format=%u hr=0x%08lx\n", format, static_cast<unsigned long>(hr));
            if (device) {
#ifdef FFVR_D3D9
                IDirect3DTexture9 *texture = nullptr;
                HRESULT managed =
                    device->CreateTexture(32, 32, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &texture, nullptr);
                std::printf("managedTexture=0x%08lx\n", static_cast<unsigned long>(managed));
                if (texture)
                    texture->Release();
#endif
                device->Release();
                device = nullptr;
            }
        }
        d3d->Release();
    }
    if (window)
        DestroyWindow(window);
    UnregisterClassW(wc.lpszClassName, wc.hInstance);
    SetThreadDesktop(original);
    CloseDesktop(test);
    return 0;
}
