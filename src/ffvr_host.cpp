// OpenXR bridge: a menu panel plus a bounded, acknowledged alternating-eye
// gameplay path. Two game simulation frames are used per frozen XR view pair.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#define XR_USE_PLATFORM_WIN32
#define XR_USE_GRAPHICS_API_D3D11
#define XR_NO_PROTOTYPES
#include <windows.h>
#include <d3d11.h>
#include <dxgi1_2.h>
#include "openxr/openxr.h"
#include "openxr/openxr_platform.h"
#include "ffvr_ipc.hpp"
#include "ffvr_stereo.hpp"
#include "ffvr_input.hpp"
#include "ffvr_input_win32.hpp"
#include "ffvr_input_settings.hpp"
#include "ffvr_hands_renderer.hpp"
#include "ffvr_context.hpp"
#include "ffvr_diagnostics.hpp"
#include "ffvr_session_log.hpp"
#include "ffvr_status_overlay.hpp"
#include "ffvr_gameplay_overlay.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdarg>
#include <cstring>
#include <string>
#include <vector>
#include <stdexcept>

namespace {
FILE *logFile = nullptr;
void Log(const char *format, ...) {
    va_list args;
    va_start(args, format);
    std::vfprintf(stdout, format, args);
    va_end(args);
    std::fflush(stdout);
    if (logFile) {
        va_start(args, format);
        std::vfprintf(logFile, format, args);
        va_end(args);
        std::fflush(logFile);
    }
}
void Check(XrResult result, const char *operation) {
    if (XR_FAILED(result)) {
        Log("%s failed: XrResult %d\n", operation, result);
        throw std::runtime_error(operation);
    }
}
void CheckHR(HRESULT result, const char *operation) {
    if (FAILED(result)) {
        Log("%s failed: HRESULT 0x%08lx\n", operation, static_cast<unsigned long>(result));
        throw std::runtime_error(operation);
    }
}
struct Snapshot {
    std::uint64_t id = 0;
    std::uint32_t width = 0, height = 0, stride = 0;
    ffvr::FrameHeader metadata{};
    std::vector<std::uint8_t> pixels;
};
ffvr::WirePose Wire(const XrPosef &pose) {
    return {{pose.orientation.x, pose.orientation.y, pose.orientation.z, pose.orientation.w},
            {pose.position.x, pose.position.y, pose.position.z}};
}
XrPosef Pose(const ffvr::WirePose &pose) {
    return {{pose.orientation[0], pose.orientation[1], pose.orientation[2], pose.orientation[3]},
            {pose.position[0], pose.position[1], pose.position[2]}};
}
std::uint32_t PoseFlags(XrSpaceLocationFlags flags) {
    return ((flags & XR_SPACE_LOCATION_ORIENTATION_VALID_BIT) ? ffvr::kOrientationValid : 0) |
           ((flags & XR_SPACE_LOCATION_POSITION_VALID_BIT) ? ffvr::kPositionValid : 0) |
           ((flags & XR_SPACE_LOCATION_ORIENTATION_TRACKED_BIT) ? ffvr::kOrientationTracked : 0) |
           ((flags & XR_SPACE_LOCATION_POSITION_TRACKED_BIT) ? ffvr::kPositionTracked : 0);
}
ffvr::hands::Pose HandPose(const ffvr::WirePose &pose) {
    return {{pose.position[0], pose.position[1], pose.position[2]},
            {pose.orientation[0], pose.orientation[1], pose.orientation[2], pose.orientation[3]}};
}
ffvr::hands::Eye HandEye(const ffvr::EyeView &eye) {
    return {HandPose(eye.pose), eye.fov[0], eye.fov[1], eye.fov[2], eye.fov[3]};
}
std::array<ffvr::hands::Controller, 2> HandModels(const std::array<ffvr::TrackedHand, 2> &source,
                                                  std::uint32_t tick) {
    std::array<ffvr::hands::Controller, 2> result{};
    constexpr auto valid =
        ffvr::kOrientationValid | ffvr::kPositionValid | ffvr::kOrientationTracked | ffvr::kPositionTracked;
    for (unsigned i = 0; i < 2; ++i)
        result[i] = {HandPose(source[i].grip),
                     HandPose(source[i].aim),
                     (source[i].gripFlags & valid) == valid,
                     (source[i].aimFlags & valid) == valid,
                     source[i].trigger,
                     source[i].squeeze,
                     tick};
    return result;
}
struct Mapping {
    HANDLE handle = nullptr;
    ffvr::SharedFrame *shared = nullptr;
    DWORD gamePid = 0;
    ~Mapping() {
        if (shared) {
            InterlockedExchange(&shared->header.hostReady, 0);
            UnmapViewOfFile(shared);
        }
        if (handle)
            CloseHandle(handle);
    }
    bool Open(DWORD pid) {
        wchar_t name[96]{};
        ffvr::MappingName(name, 96, pid);
        handle = OpenFileMappingW(FILE_MAP_READ | FILE_MAP_WRITE, FALSE, name);
        if (!handle)
            return false;
        shared = static_cast<ffvr::SharedFrame *>(
            MapViewOfFile(handle, FILE_MAP_READ | FILE_MAP_WRITE, 0, 0, ffvr::kMappingBytes));
        if (!shared) {
            CloseHandle(handle);
            handle = nullptr;
            return false;
        }
        if (!ffvr::ValidHeader(shared->header, pid)) {
            UnmapViewOfFile(shared);
            shared = nullptr;
            CloseHandle(handle);
            handle = nullptr;
            return false;
        }
        gamePid = pid;
        return true;
    }
    bool Read(Snapshot &out) {
        if (!shared || !ffvr::ValidHeader(shared->header, gamePid))
            return false;
        auto &h = shared->header;
        for (int attempt = 0; attempt < 3; ++attempt) {
            const LONG before = InterlockedCompareExchange(&h.sequence, 0, 0);
            if (before & 1)
                continue;
            const auto id = h.frameId;
            const auto width = h.width, height = h.height, stride = h.stride;
            if (!id || id == out.id || !ffvr::ValidDimensions(width, height, stride))
                return false;
            out.pixels.resize(static_cast<std::size_t>(stride) * height);
            out.metadata = h;
            std::memcpy(out.pixels.data(), shared->pixels, out.pixels.size());
            MemoryBarrier();
            if (before == InterlockedCompareExchange(&h.sequence, 0, 0)) {
                out.id = id;
                out.width = width;
                out.height = height;
                out.stride = stride;
                return true;
            }
        }
        return false;
    }
    void Heartbeat() {
        if (shared)
            InterlockedExchange(&shared->header.hostHeartbeat, static_cast<LONG>(GetTickCount()));
    }
};
struct TrackingWriter {
    HANDLE handle = nullptr;
    ffvr::SharedTracking *shared = nullptr;
    explicit TrackingWriter(DWORD pid) {
        wchar_t name[96]{};
        ffvr::TrackingName(name, 96, pid);
        handle = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0,
                                    sizeof(ffvr::SharedTracking), name);
        if (handle && GetLastError() == ERROR_ALREADY_EXISTS) {
            CloseHandle(handle);
            handle = nullptr;
            throw std::runtime_error("Tracking mapping already has a publisher; close that game session "
                                     "before restarting the host");
        }
        if (handle)
            shared = static_cast<ffvr::SharedTracking *>(
                MapViewOfFile(handle, FILE_MAP_READ | FILE_MAP_WRITE, 0, 0, sizeof(ffvr::SharedTracking)));
        if (!shared) {
            if (handle)
                CloseHandle(handle);
            handle = nullptr;
            throw std::runtime_error("Tracking mapping creation failed");
        }
        std::memset(shared, 0, sizeof(*shared));
        shared->magic = ffvr::kTrackingMagic;
        shared->version = ffvr::kVersion;
        shared->bytes = sizeof(*shared);
        shared->gamePid = pid;
    }
    ~TrackingWriter() {
        if (shared) {
            ffvr::TrackingPose pose{};
            pose.tick = GetTickCount();
            ffvr::WriteTracking(*shared, pose);
            UnmapViewOfFile(shared);
        }
        if (handle)
            CloseHandle(handle);
    }
    void Write(const ffvr::TrackingPose &pose) { ffvr::WriteTracking(*shared, pose); }
};
bool SaveBitmap(const wchar_t *path, const Snapshot &s) {
    FILE *file = _wfopen(path, L"wb");
    if (!file)
        return false;
    BITMAPFILEHEADER f{};
    f.bfType = 0x4d42;
    f.bfOffBits = sizeof(f) + sizeof(BITMAPINFOHEADER);
    f.bfSize = f.bfOffBits + static_cast<DWORD>(s.pixels.size());
    BITMAPINFOHEADER i{};
    i.biSize = sizeof(i);
    i.biWidth = s.width;
    i.biHeight = -static_cast<LONG>(s.height);
    i.biPlanes = 1;
    i.biBitCount = 32;
    i.biCompression = BI_RGB;
    i.biSizeImage = static_cast<DWORD>(s.pixels.size());
    const bool ok = std::fwrite(&f, sizeof(f), 1, file) == 1 && std::fwrite(&i, sizeof(i), 1, file) == 1 &&
                    std::fwrite(s.pixels.data(), s.pixels.size(), 1, file) == 1;
    const int closed = std::fclose(file);
    return ok && closed == 0;
}

struct XR {
    struct EyeTarget {
        XrSwapchain chain = XR_NULL_HANDLE;
        std::vector<XrSwapchainImageD3D11KHR> images;
        ID3D11Texture2D *base = nullptr;
        ID3D11Texture2D *composite = nullptr;
        ID3D11RenderTargetView *target = nullptr;
    };
    HMODULE loader = nullptr;
    XrInstance instance = XR_NULL_HANDLE;
    XrSystemId system = XR_NULL_SYSTEM_ID;
    XrSession session = XR_NULL_HANDLE;
    XrSpace local = XR_NULL_HANDLE, view = XR_NULL_HANDLE;
    XrSwapchain swapchain = XR_NULL_HANDLE;
    XrActionSet actionSet = XR_NULL_HANDLE;
    ID3D11Device *device = nullptr;
    ID3D11DeviceContext *context = nullptr;
    std::vector<XrSwapchainImageD3D11KHR> images;
    std::array<EyeTarget, 2> eyes;
    DXGI_FORMAT format = DXGI_FORMAT_B8G8R8A8_UNORM;
#define XR_FUNCTIONS(X)                                                                                      \
    X(GetInstanceProcAddr)                                                                                   \
    X(CreateInstance) X(DestroyInstance) X(GetInstanceProperties) X(GetSystem) X(GetSystemProperties)        \
        X(GetD3D11GraphicsRequirementsKHR) X(CreateSession) X(DestroySession) X(CreateReferenceSpace)        \
            X(CreateActionSpace) X(DestroySpace) X(LocateSpace) X(LocateViews) X(EnumerateSwapchainFormats)  \
                X(CreateSwapchain) X(DestroySwapchain) X(EnumerateSwapchainImages) X(AcquireSwapchainImage)  \
                    X(WaitSwapchainImage) X(ReleaseSwapchainImage) X(PollEvent) X(BeginSession)              \
                        X(EndSession) X(RequestExitSession) X(WaitFrame) X(BeginFrame) X(EndFrame)           \
                            X(StringToPath) X(CreateActionSet) X(DestroyActionSet) X(CreateAction)           \
                                X(SuggestInteractionProfileBindings) X(AttachSessionActionSets)              \
                                    X(SyncActions) X(GetActionStateBoolean) X(GetActionStateFloat)           \
                                        X(GetActionStateVector2f) X(GetActionStatePose)
#define DECL(name) PFN_xr##name name = nullptr;
    XR_FUNCTIONS(DECL)
#undef DECL
    ~XR() {
        if (context) {
            context->ClearState();
            context->Flush();
        }
        for (auto &eye : eyes) {
            if (eye.target)
                eye.target->Release();
            if (eye.composite)
                eye.composite->Release();
            if (eye.base)
                eye.base->Release();
            if (eye.chain)
                DestroySwapchain(eye.chain);
        }
        if (swapchain)
            DestroySwapchain(swapchain);
        if (view)
            DestroySpace(view);
        if (local)
            DestroySpace(local);
        if (session)
            DestroySession(session);
        if (actionSet)
            DestroyActionSet(actionSet);
        if (context)
            context->Release();
        if (device)
            device->Release();
        if (instance)
            DestroyInstance(instance);
        if (loader)
            FreeLibrary(loader);
    }
    template <class T> void Load(T &function, const char *name) {
        PFN_xrVoidFunction value = nullptr;
        Check(GetInstanceProcAddr(instance, name, &value), name);
        function = reinterpret_cast<T>(value);
    }
    void Initialize(const std::wstring &directory, bool checkOnly) {
        const std::wstring dll = directory + L"\\openxr_loader.dll";
        loader = LoadLibraryExW(dll.c_str(), nullptr,
                                LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
        if (!loader)
            throw std::runtime_error("openxr_loader.dll missing or cannot load");
        GetInstanceProcAddr =
            reinterpret_cast<PFN_xrGetInstanceProcAddr>(GetProcAddress(loader, "xrGetInstanceProcAddr"));
        if (!GetInstanceProcAddr)
            throw std::runtime_error("xrGetInstanceProcAddr missing");
        Load(CreateInstance, "xrCreateInstance");
        const char *extensions[] = {XR_KHR_D3D11_ENABLE_EXTENSION_NAME};
        XrInstanceCreateInfo create{XR_TYPE_INSTANCE_CREATE_INFO};
        std::strcpy(create.applicationInfo.applicationName, "Freedom Fighters VR tracking prototype");
        create.applicationInfo.applicationVersion = 2;
        create.applicationInfo.apiVersion = XR_API_VERSION_1_0;
        create.enabledExtensionCount = 1;
        create.enabledExtensionNames = extensions;
        Check(CreateInstance(&create, &instance), "xrCreateInstance");
#define LOAD(name) Load(name, "xr" #name);
        XR_FUNCTIONS(LOAD)
#undef LOAD
        XrInstanceProperties runtime{XR_TYPE_INSTANCE_PROPERTIES};
        Check(GetInstanceProperties(instance, &runtime), "xrGetInstanceProperties");
        Log("OpenXR runtime: %s; version %llu\n", runtime.runtimeName,
            static_cast<unsigned long long>(runtime.runtimeVersion));
        XrSystemGetInfo get{XR_TYPE_SYSTEM_GET_INFO};
        get.formFactor = XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY;
        Check(GetSystem(instance, &get, &system), "xrGetSystem (headset must be connected)");
        XrSystemProperties properties{XR_TYPE_SYSTEM_PROPERTIES};
        Check(GetSystemProperties(instance, system, &properties), "xrGetSystemProperties");
        Log("Headset: %s; orientationTracking=%u positionTracking=%u\n", properties.systemName,
            properties.trackingProperties.orientationTracking,
            properties.trackingProperties.positionTracking);
        XrGraphicsRequirementsD3D11KHR requirements{XR_TYPE_GRAPHICS_REQUIREMENTS_D3D11_KHR};
        Check(GetD3D11GraphicsRequirementsKHR(instance, system, &requirements),
              "xrGetD3D11GraphicsRequirementsKHR");
        Log("Runtime adapter LUID: %08lx:%08lx; minimum feature level=0x%x\n",
            static_cast<unsigned long>(requirements.adapterLuid.HighPart), requirements.adapterLuid.LowPart,
            requirements.minFeatureLevel);
        if (checkOnly)
            return;
        IDXGIFactory1 *factory = nullptr;
        CheckHR(CreateDXGIFactory1(__uuidof(IDXGIFactory1), reinterpret_cast<void **>(&factory)),
                "CreateDXGIFactory1");
        IDXGIAdapter1 *adapter = nullptr;
        for (UINT i = 0;; ++i) {
            IDXGIAdapter1 *candidate = nullptr;
            const HRESULT enumerated = factory->EnumAdapters1(i, &candidate);
            if (FAILED(enumerated))
                break;
            DXGI_ADAPTER_DESC1 desc{};
            candidate->GetDesc1(&desc);
            if (desc.AdapterLuid.LowPart == requirements.adapterLuid.LowPart &&
                desc.AdapterLuid.HighPart == requirements.adapterLuid.HighPart) {
                adapter = candidate;
                break;
            }
            candidate->Release();
        }
        factory->Release();
        if (!adapter)
            throw std::runtime_error("OpenXR graphics adapter not found");
        const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0,
                                            D3D_FEATURE_LEVEL_10_1, D3D_FEATURE_LEVEL_10_0};
        D3D_FEATURE_LEVEL chosen{};
        const HRESULT created =
            D3D11CreateDevice(adapter, D3D_DRIVER_TYPE_UNKNOWN, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                              levels, 4, D3D11_SDK_VERSION, &device, &chosen, &context);
        adapter->Release();
        CheckHR(created, "D3D11CreateDevice");
        if (chosen < requirements.minFeatureLevel)
            throw std::runtime_error("GPU feature level below runtime minimum");
        XrGraphicsBindingD3D11KHR binding{XR_TYPE_GRAPHICS_BINDING_D3D11_KHR};
        binding.device = device;
        XrSessionCreateInfo sessionInfo{XR_TYPE_SESSION_CREATE_INFO};
        sessionInfo.next = &binding;
        sessionInfo.systemId = system;
        Check(CreateSession(instance, &sessionInfo, &session), "xrCreateSession");
        XrReferenceSpaceCreateInfo space{XR_TYPE_REFERENCE_SPACE_CREATE_INFO};
        space.poseInReferenceSpace.orientation.w = 1;
        space.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_LOCAL;
        Check(CreateReferenceSpace(session, &space, &local), "xrCreateReferenceSpace LOCAL");
        space.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_VIEW;
        Check(CreateReferenceSpace(session, &space, &view), "xrCreateReferenceSpace VIEW");
        std::uint32_t count = 0;
        Check(EnumerateSwapchainFormats(session, 0, &count, nullptr), "xrEnumerateSwapchainFormats count");
        std::vector<std::int64_t> formats(count);
        Check(EnumerateSwapchainFormats(session, count, &count, formats.data()),
              "xrEnumerateSwapchainFormats");
        bool foundFormat = false;
        for (const auto candidate : {DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_FORMAT_R8G8B8A8_UNORM,
                                     DXGI_FORMAT_B8G8R8A8_UNORM_SRGB, DXGI_FORMAT_R8G8B8A8_UNORM_SRGB})
            if (std::find(formats.begin(), formats.end(), static_cast<std::int64_t>(candidate)) !=
                formats.end()) {
                format = candidate;
                foundFormat = true;
                break;
            }
        if (!foundFormat)
            throw std::runtime_error("Runtime has no BGRA8/RGBA8 swapchain format");
        XrSwapchainCreateInfo sc{XR_TYPE_SWAPCHAIN_CREATE_INFO};
        sc.usageFlags = XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT | XR_SWAPCHAIN_USAGE_TRANSFER_DST_BIT;
        sc.format = format;
        sc.sampleCount = 1;
        sc.width = ffvr::kMaxWidth;
        sc.height = ffvr::kMaxHeight;
        sc.faceCount = 1;
        sc.arraySize = 1;
        sc.mipCount = 1;
        Check(CreateSwapchain(session, &sc, &swapchain), "xrCreateSwapchain");
        Check(EnumerateSwapchainImages(swapchain, 0, &count, nullptr), "xrEnumerateSwapchainImages count");
        images.resize(count, {XR_TYPE_SWAPCHAIN_IMAGE_D3D11_KHR});
        Check(EnumerateSwapchainImages(swapchain, count, &count,
                                       reinterpret_cast<XrSwapchainImageBaseHeader *>(images.data())),
              "xrEnumerateSwapchainImages");
        for (auto &eye : eyes) {
            Check(CreateSwapchain(session, &sc, &eye.chain), "xrCreateSwapchain eye");
            Check(EnumerateSwapchainImages(eye.chain, 0, &count, nullptr),
                  "xrEnumerateSwapchainImages eye count");
            eye.images.resize(count, {XR_TYPE_SWAPCHAIN_IMAGE_D3D11_KHR});
            Check(EnumerateSwapchainImages(eye.chain, count, &count,
                                           reinterpret_cast<XrSwapchainImageBaseHeader *>(eye.images.data())),
                  "xrEnumerateSwapchainImages eye");
            for (auto &image : eye.images) {
                if (!image.texture)
                    throw std::runtime_error("OpenXR returned a null eye texture");
                D3D11_TEXTURE2D_DESC actual{};
                image.texture->GetDesc(&actual);
                const bool bgra =
                    format == DXGI_FORMAT_B8G8R8A8_UNORM || format == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB;
                const bool compatible = bgra ? (actual.Format == DXGI_FORMAT_B8G8R8A8_UNORM ||
                                                actual.Format == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB ||
                                                actual.Format == DXGI_FORMAT_B8G8R8A8_TYPELESS)
                                             : (actual.Format == DXGI_FORMAT_R8G8B8A8_UNORM ||
                                                actual.Format == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB ||
                                                actual.Format == DXGI_FORMAT_R8G8B8A8_TYPELESS);
                Log("Eye swapchain texture: format=%u selected=%u size=%ux%u array=%u samples=%u bind=0x%x\n",
                    actual.Format, format, actual.Width, actual.Height, actual.ArraySize,
                    actual.SampleDesc.Count, actual.BindFlags);
                if (!compatible || actual.Width < sc.width || actual.Height < sc.height ||
                    !actual.ArraySize || !actual.MipLevels || actual.SampleDesc.Count != 1)
                    throw std::runtime_error(
                        "OpenXR returned an incompatible eye texture; see texture details above");
            }
            D3D11_TEXTURE2D_DESC texture{};
            texture.Width = ffvr::kMaxWidth;
            texture.Height = ffvr::kMaxHeight;
            texture.MipLevels = 1;
            texture.ArraySize = 1;
            texture.Format = format;
            texture.SampleDesc.Count = 1;
            texture.Usage = D3D11_USAGE_DEFAULT;
            CheckHR(device->CreateTexture2D(&texture, nullptr, &eye.base), "CreateTexture2D eye cache");
            // Own the typed render target: OpenXR may return typeless swapchain
            // textures for which CreateRenderTargetView(..., nullptr) fails.
            texture.BindFlags = D3D11_BIND_RENDER_TARGET;
            CheckHR(device->CreateTexture2D(&texture, nullptr, &eye.composite),
                    "CreateTexture2D eye composite");
            CheckHR(device->CreateRenderTargetView(eye.composite, nullptr, &eye.target),
                    "CreateRenderTargetView eye composite");
        }
    }
    bool Views(XrTime time, std::array<ffvr::EyeView, 2> &result) {
        XrViewLocateInfo locate{XR_TYPE_VIEW_LOCATE_INFO};
        locate.viewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
        locate.displayTime = time;
        locate.space = local;
        XrViewState state{XR_TYPE_VIEW_STATE};
        std::array<XrView, 2> views{{{XR_TYPE_VIEW}, {XR_TYPE_VIEW}}};
        std::uint32_t count = 0;
        if (XR_FAILED(LocateViews(session, &locate, &state, 2, &count, views.data())) || count != 2 ||
            !(state.viewStateFlags & XR_VIEW_STATE_ORIENTATION_VALID_BIT) ||
            !(state.viewStateFlags & XR_VIEW_STATE_POSITION_VALID_BIT))
            return false;
        for (unsigned i = 0; i < 2; ++i)
            result[i] = {Wire(views[i].pose),
                         {views[i].fov.angleLeft, views[i].fov.angleRight, views[i].fov.angleUp,
                          views[i].fov.angleDown}};
        return true;
    }
    void UploadEye(unsigned eye, const Snapshot &frame) {
        const auto *data = frame.pixels.data();
        std::vector<std::uint8_t> converted;
        if (format == DXGI_FORMAT_R8G8B8A8_UNORM || format == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB) {
            converted = frame.pixels;
            for (std::size_t i = 0; i < converted.size(); i += 4)
                std::swap(converted[i], converted[i + 2]);
            data = converted.data();
        }
        D3D11_BOX box{0, 0, 0, frame.width, frame.height, 1};
        context->UpdateSubresource(eyes[eye].base, 0, &box, data, frame.stride, 0);
    }
    std::uint32_t AcquireEye(unsigned eye, std::uint32_t width, std::uint32_t height) {
        auto &target = eyes[eye];
        std::uint32_t index = 0;
        XrSwapchainImageAcquireInfo acquire{XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
        Check(AcquireSwapchainImage(target.chain, &acquire, &index), "xrAcquireSwapchainImage eye");
        XrSwapchainImageWaitInfo wait{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};
        wait.timeout = XR_INFINITE_DURATION;
        Check(WaitSwapchainImage(target.chain, &wait), "xrWaitSwapchainImage eye");
        if (index >= target.images.size())
            throw std::runtime_error("OpenXR returned an invalid eye image index");
        D3D11_BOX box{0, 0, 0, width, height, 1};
        context->CopySubresourceRegion(target.composite, 0, 0, 0, 0, target.base, 0, &box);
        return index;
    }
    void ReleaseEye(unsigned eye, std::uint32_t index, std::uint32_t width, std::uint32_t height) {
        auto &target = eyes[eye];
        D3D11_BOX box{0, 0, 0, width, height, 1};
        context->CopySubresourceRegion(target.images[index].texture, 0, 0, 0, 0, target.composite, 0, &box);
        context->Flush();
        XrSwapchainImageReleaseInfo release{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
        Check(ReleaseSwapchainImage(eyes[eye].chain, &release), "xrReleaseSwapchainImage eye");
    }
    XrPath Path(const char *path) {
        XrPath result{};
        Check(StringToPath(instance, path, &result), path);
        return result;
    }
};

struct Actions {
    XR &xr;
    XrAction move{}, turn{}, trigger{}, grip{}, a{}, b{}, x{}, y{}, click{}, menu{}, pose{}, aimPose{};
    std::array<XrPath, 2> hands;
    std::array<XrSpace, 2> handSpaces{}, aimSpaces{};
    unsigned trackingMask = 0;
    std::array<ffvr::TrackedHand, 2> trackedHands{};
    ~Actions() {
        for (auto space : handSpaces)
            if (space)
                xr.DestroySpace(space);
        for (auto space : aimSpaces)
            if (space)
                xr.DestroySpace(space);
    }
    explicit Actions(XR &api) : xr(api), hands{xr.Path("/user/hand/left"), xr.Path("/user/hand/right")} {
        XrActionSetCreateInfo set{XR_TYPE_ACTION_SET_CREATE_INFO};
        std::strcpy(set.actionSetName, "game");
        std::strcpy(set.localizedActionSetName, "Freedom Fighters controls");
        Check(xr.CreateActionSet(xr.instance, &set, &xr.actionSet), "xrCreateActionSet");
        auto create = [&](const char *name, XrActionType type, XrAction &action, bool both = true) {
            XrActionCreateInfo info{XR_TYPE_ACTION_CREATE_INFO};
            std::strcpy(info.actionName, name);
            std::strcpy(info.localizedActionName, name);
            info.actionType = type;
            if (both) {
                info.countSubactionPaths = 2;
                info.subactionPaths = hands.data();
            }
            Check(xr.CreateAction(xr.actionSet, &info, &action), name);
        };
        create("move", XR_ACTION_TYPE_VECTOR2F_INPUT, move);
        create("turn", XR_ACTION_TYPE_VECTOR2F_INPUT, turn);
        create("trigger", XR_ACTION_TYPE_FLOAT_INPUT, trigger);
        create("grip", XR_ACTION_TYPE_FLOAT_INPUT, grip);
        create("a", XR_ACTION_TYPE_BOOLEAN_INPUT, a);
        create("b", XR_ACTION_TYPE_BOOLEAN_INPUT, b);
        create("x", XR_ACTION_TYPE_BOOLEAN_INPUT, x);
        create("y", XR_ACTION_TYPE_BOOLEAN_INPUT, y);
        create("stick_click", XR_ACTION_TYPE_BOOLEAN_INPUT, click);
        create("menu", XR_ACTION_TYPE_BOOLEAN_INPUT, menu);
        create("hand_pose", XR_ACTION_TYPE_POSE_INPUT, pose);
        create("aim_pose", XR_ACTION_TYPE_POSE_INPUT, aimPose);
        for (const char *profile :
             {"/interaction_profiles/oculus/touch_controller", "/interaction_profiles/valve/index_controller",
              "/interaction_profiles/microsoft/motion_controller"}) {
            std::vector<XrActionSuggestedBinding> bindings;
            auto bind = [&](XrAction action, const char *path) {
                bindings.push_back({action, xr.Path(path)});
            };
            bind(move, "/user/hand/left/input/thumbstick");
            bind(turn, "/user/hand/right/input/thumbstick");
            bind(trigger, "/user/hand/left/input/trigger/value");
            bind(trigger, "/user/hand/right/input/trigger/value");
            bind(click, "/user/hand/left/input/thumbstick/click");
            bind(click, "/user/hand/right/input/thumbstick/click");
            bind(pose, "/user/hand/left/input/grip/pose");
            bind(pose, "/user/hand/right/input/grip/pose");
            bind(aimPose, "/user/hand/left/input/aim/pose");
            bind(aimPose, "/user/hand/right/input/aim/pose");
            if (std::strstr(profile, "touch_controller")) {
                bind(grip, "/user/hand/left/input/squeeze/value");
                bind(grip, "/user/hand/right/input/squeeze/value");
                bind(a, "/user/hand/right/input/a/click");
                bind(b, "/user/hand/right/input/b/click");
                bind(x, "/user/hand/left/input/x/click");
                bind(y, "/user/hand/left/input/y/click");
                bind(menu, "/user/hand/left/input/menu/click");
            } else if (std::strstr(profile, "index_controller")) {
                bind(grip, "/user/hand/left/input/squeeze/value");
                bind(grip, "/user/hand/right/input/squeeze/value");
                bind(a, "/user/hand/right/input/a/click");
                bind(b, "/user/hand/right/input/b/click");
                bind(x, "/user/hand/left/input/a/click");
                bind(y, "/user/hand/left/input/b/click");
            } else {
                bind(menu, "/user/hand/left/input/menu/click");
            }
            XrInteractionProfileSuggestedBinding suggest{XR_TYPE_INTERACTION_PROFILE_SUGGESTED_BINDING};
            suggest.interactionProfile = xr.Path(profile);
            suggest.countSuggestedBindings = static_cast<std::uint32_t>(bindings.size());
            suggest.suggestedBindings = bindings.data();
            const auto result = xr.SuggestInteractionProfileBindings(xr.instance, &suggest);
            Log("Controller profile %s: %d\n", profile, result);
        }
        XrSessionActionSetsAttachInfo attach{XR_TYPE_SESSION_ACTION_SETS_ATTACH_INFO};
        attach.countActionSets = 1;
        attach.actionSets = &xr.actionSet;
        Check(xr.AttachSessionActionSets(xr.session, &attach), "xrAttachSessionActionSets");
        for (int hand = 0; hand < 2; ++hand) {
            XrActionSpaceCreateInfo space{XR_TYPE_ACTION_SPACE_CREATE_INFO};
            space.action = pose;
            space.subactionPath = hands[hand];
            space.poseInActionSpace.orientation.w = 1;
            Check(xr.CreateActionSpace(xr.session, &space, &handSpaces[hand]), "xrCreateActionSpace grip");
            space.action = aimPose;
            Check(xr.CreateActionSpace(xr.session, &space, &aimSpaces[hand]), "xrCreateActionSpace aim");
        }
    }
    ffvr::input::Sample Read(bool focused, bool tracking, XrTime time) {
        trackingMask = 0;
        trackedHands = {};
        ffvr::input::Sample sample{};
        sample.focused = focused;
        sample.sessionActive = focused;
        sample.trackingValid = tracking;
        if (!focused)
            return sample;
        XrActiveActionSet active{xr.actionSet, XR_NULL_PATH};
        XrActionsSyncInfo sync{XR_TYPE_ACTIONS_SYNC_INFO};
        sync.countActiveActionSets = 1;
        sync.activeActionSets = &active;
        if (xr.SyncActions(xr.session, &sync) != XR_SUCCESS)
            return {};
        bool handValid[2]{};
        for (int hand = 0; hand < 2; ++hand) {
            auto locate = [&](XrAction action, XrSpace space, ffvr::WirePose &output) -> std::uint32_t {
                XrActionStateGetInfo get{XR_TYPE_ACTION_STATE_GET_INFO};
                get.action = action;
                get.subactionPath = hands[hand];
                XrActionStatePose active{XR_TYPE_ACTION_STATE_POSE};
                if (XR_FAILED(xr.GetActionStatePose(xr.session, &get, &active)) || !active.isActive)
                    return 0;
                XrSpaceLocation location{XR_TYPE_SPACE_LOCATION};
                if (XR_FAILED(xr.LocateSpace(space, xr.local, time, &location)))
                    return 0;
                output = Wire(location.pose);
                return PoseFlags(location.locationFlags);
            };
            auto &output = trackedHands[hand];
            output.gripFlags = locate(pose, handSpaces[hand], output.grip);
            output.aimFlags = locate(aimPose, aimSpaces[hand], output.aim);
            constexpr auto required = ffvr::kOrientationValid | ffvr::kPositionValid |
                                      ffvr::kOrientationTracked | ffvr::kPositionTracked;
            handValid[hand] = (output.gripFlags & required) == required;
        }
        trackingMask = (handValid[0] ? 1u : 0u) | (handValid[1] ? 2u : 0u);
        sample.leftTracked = handValid[0];
        sample.rightTracked = handValid[1];
        sample.trackingValid = tracking && (handValid[0] || handValid[1]);
        auto get = [&](XrAction action, int hand) {
            XrActionStateGetInfo info{XR_TYPE_ACTION_STATE_GET_INFO};
            info.action = action;
            info.subactionPath = hands[hand];
            return info;
        };
        auto scalar = [&](XrAction action, int hand) {
            auto info = get(action, hand);
            XrActionStateFloat state{XR_TYPE_ACTION_STATE_FLOAT};
            return handValid[hand] && XR_SUCCEEDED(xr.GetActionStateFloat(xr.session, &info, &state)) &&
                           state.isActive
                       ? state.currentState
                       : 0.0f;
        };
        auto boolean = [&](XrAction action, int hand) {
            auto info = get(action, hand);
            XrActionStateBoolean state{XR_TYPE_ACTION_STATE_BOOLEAN};
            return handValid[hand] && XR_SUCCEEDED(xr.GetActionStateBoolean(xr.session, &info, &state)) &&
                   state.isActive && state.currentState;
        };
        auto vector = [&](XrAction action, int hand) {
            auto info = get(action, hand);
            XrActionStateVector2f state{XR_TYPE_ACTION_STATE_VECTOR2F};
            if (!handValid[hand] || XR_FAILED(xr.GetActionStateVector2f(xr.session, &info, &state)) ||
                !state.isActive)
                return XrVector2f{};
            return state.currentState;
        };
        const auto left = vector(move, 0), right = vector(turn, 1);
        sample.leftX = left.x;
        sample.leftY = left.y;
        sample.rightX = right.x;
        sample.rightY = right.y;
        sample.leftTrigger = scalar(trigger, 0);
        sample.rightTrigger = scalar(trigger, 1);
        sample.leftGrip = scalar(grip, 0);
        sample.rightGrip = scalar(grip, 1);
        trackedHands[0].trigger = sample.leftTrigger;
        trackedHands[1].trigger = sample.rightTrigger;
        trackedHands[0].squeeze = sample.leftGrip;
        trackedHands[1].squeeze = sample.rightGrip;
        using namespace ffvr::input;
        if (boolean(a, 1))
            sample.buttons |= A;
        if (boolean(b, 1))
            sample.buttons |= B;
        if (boolean(x, 0))
            sample.buttons |= X;
        if (boolean(y, 0))
            sample.buttons |= Y;
        if (boolean(click, 0))
            sample.buttons |= LeftThumb;
        if (boolean(click, 1))
            sample.buttons |= RightThumb;
        if (boolean(menu, 0))
            sample.buttons |= Menu;
        return sample;
    }
};
XrPosef PanelPose(const XrPosef &head) {
    const auto &q = head.orientation;
    const float yaw = std::atan2(2.0f * (q.w * q.y + q.x * q.z), 1.0f - 2.0f * (q.y * q.y + q.x * q.x));
    XrPosef pose{};
    pose.orientation.y = std::sin(yaw * .5f);
    pose.orientation.w = std::cos(yaw * .5f);
    pose.position = {head.position.x - 2.1f * std::sin(yaw), head.position.y,
                     head.position.z - 2.1f * std::cos(yaw)};
    return pose;
}
} // namespace

int wmain(int argc, wchar_t **argv) {
    wchar_t executable[32768]{};
    GetModuleFileNameW(nullptr, executable, 32768);
    std::wstring directory(executable);
    directory.resize(directory.find_last_of(L"\\/"));
    logFile = ffvr::OpenSessionLog(directory, L"FFVRHost.log");
    FILE *statusFile = ffvr::OpenSessionLog(directory, L"FFVR-status.jsonl");
    struct StatusClose {
        FILE *file;
        ~StatusClose() {
            if (file)
                std::fclose(file);
        }
    } statusClose{statusFile};
    const auto profile = ffvr::input::LoadProfile((directory + L"\\ffvr.ini").c_str());
    const auto ini = directory + L"\\ffvr.ini";
    const bool immersive = GetPrivateProfileIntW(L"VR", L"Stereo", 1, ini.c_str()) != 0;
    wchar_t handMode[32]{};
    GetPrivateProfileStringW(L"VR", L"HandMode", L"Native", handMode, 32, ini.c_str());
    const bool handsEnabled = GetPrivateProfileIntW(L"VR", L"Hands", 1, ini.c_str()) != 0 &&
                              !_wcsicmp(handMode, L"DiagnosticProxies");
    const bool statusOverlay = GetPrivateProfileIntW(L"VR", L"StatusOverlay", 1, ini.c_str()) != 0;
    wchar_t contextSetting[32]{};
    GetPrivateProfileStringW(L"Input", L"Context", L"Auto", contextSetting, 32, ini.c_str());
    ffvr::ContextPolicy contextPolicy;
    contextPolicy.mode = !_wcsicmp(contextSetting, L"Menu")       ? ffvr::ContextMode::Menu
                         : !_wcsicmp(contextSetting, L"Gameplay") ? ffvr::ContextMode::Gameplay
                                                                  : ffvr::ContextMode::Auto;
    DWORD gamePid = 0, smokeSeconds = 0;
    bool checkOnly = false, gameplay = profile.context == ffvr::input::Context::Gameplay,
         menuPointer = profile.settings.menuPointer;
    const wchar_t *capturePath = nullptr;
    for (int i = 1; i < argc; ++i) {
        if (std::wcscmp(argv[i], L"--check") == 0)
            checkOnly = true;
        else if (std::wcscmp(argv[i], L"--game-pid") == 0 && i + 1 < argc)
            gamePid = std::wcstoul(argv[++i], nullptr, 10);
        else if (std::wcscmp(argv[i], L"--capture-check") == 0 && i + 1 < argc)
            capturePath = argv[++i];
        else if (std::wcscmp(argv[i], L"--smoke-seconds") == 0 && i + 1 < argc) {
            wchar_t *end = nullptr;
            const unsigned long seconds = std::wcstoul(argv[++i], &end, 10);
            if (*end || seconds < 1 || seconds > 60) {
                Log("Smoke duration must be 1..60 seconds\n");
                return 2;
            }
            smokeSeconds = seconds;
        } else if (std::wcscmp(argv[i], L"--context") == 0 && i + 1 < argc) {
            const wchar_t *value = argv[++i];
            if (std::wcscmp(value, L"gameplay") == 0)
                contextPolicy.mode = ffvr::ContextMode::Gameplay;
            else if (std::wcscmp(value, L"menu") == 0)
                contextPolicy.mode = ffvr::ContextMode::Menu;
            else if (std::wcscmp(value, L"auto") == 0)
                contextPolicy.mode = ffvr::ContextMode::Auto;
            else {
                Log("Invalid context\n");
                return 2;
            }
            gameplay = contextPolicy.mode == ffvr::ContextMode::Gameplay;
        } else if (std::wcscmp(argv[i], L"--menu-pointer") == 0)
            menuPointer = true;
        else {
            Log("Usage: FFVRHost --check | --game-pid N [--context menu|gameplay] [--menu-pointer] "
                "[--capture-check path.bmp] [--smoke-seconds N]\n");
            return 2;
        }
    }
    Log("Freedom Fighters VR tracking prototype. Menus use a mono panel; gameplay requests acknowledged "
        "alternating eye renders. Game simulation is not frozen between the two captures.\n");
    try {
        if (!checkOnly && !gamePid)
            throw std::runtime_error("--game-pid is required");
        Mapping mapping;
        Snapshot frame;
        if (!checkOnly) {
            for (int i = 0; i < 200 && !mapping.Open(gamePid); ++i)
                Sleep(50);
            if (!mapping.shared)
                throw std::runtime_error("Game capture mapping unavailable (10 second timeout)");
            Log("Capture mapping connected, game PID %lu\n", gamePid);
            if (capturePath) {
                InterlockedExchange(&mapping.shared->header.hostReady, 1);
                for (int i = 0; i < 200; ++i) {
                    mapping.Heartbeat();
                    if (mapping.Read(frame))
                        break;
                    Sleep(50);
                }
                if (!frame.id || !SaveBitmap(capturePath, frame))
                    throw std::runtime_error("Capture snapshot unavailable or BMP write failed");
                Log("Capture check: frame %llu, %ux%u BGRA8 saved\n",
                    static_cast<unsigned long long>(frame.id), frame.width, frame.height);
                return 0;
            }
        }
        XR xr;
        xr.Initialize(directory, checkOnly);
        if (checkOnly) {
            Log("OpenXR runtime check succeeded; no session was created.\n");
            return 0;
        }
        Actions actions(xr);
        ffvr::input::Mapper mapper;
        ffvr::input::Win32Sink sink;
        TrackingWriter trackingWriter(gamePid);
        ffvr::hands::Renderer handsRenderer;
        if (handsEnabled && !handsRenderer.Initialize(xr.device))
            throw std::runtime_error("Tracked controller renderer initialization failed");
        ffvr::input::Settings settings = profile.settings;
        settings.menuPointer = menuPointer;
        ffvr::StereoRequests requests;
        requests.maxAgeMs =
            std::clamp(GetPrivateProfileIntW(L"VR", L"StereoMaxPairAgeMs", 150, ini.c_str()), 50u, 250u);
        requests.maxEyeDeltaMs =
            std::clamp(GetPrivateProfileIntW(L"VR", L"StereoMaxEyeDeltaMs", 100, ini.c_str()), 20u, 120u);
        std::array<Snapshot, 2> collecting{}, readyFrames{};
        std::array<ffvr::EyeView, 2> readyViews{};
        bool stereoReady = false, wasFallback = false;
        DWORD readyTick = 0;
        bool running = false, exit = false, recenter = true, wasF6 = false, pausePending = false,
             smokeExitRequested = false;
        DWORD pauseTick = 0;
        XrSessionState state = XR_SESSION_STATE_UNKNOWN;
        XrPosef panel{};
        panel.orientation.w = 1;
        panel.position.z = -2.1f;
        XrTime referenceChangeAt = 0;
        std::uint32_t width = 0, height = 0, recenterId = 0;
        bool hasImage = false;
        float turnYaw = 0;
        std::uint64_t captured = 0, uploaded = 0, submitted = 0, trackedFrames = 0, waitedFrames = 0,
                      handFrames = 0;
        std::uint64_t stereoPairs = 0, projectionFrames = 0, rejectedEyes = 0, expiredPairs = 0,
                      gripFrames[2]{}, aimFrames[2]{};
        std::uint64_t handDrawEyes = 0;
        std::size_t handVerticesMax = 0;
        DWORD maxEyeDelta = 0, maxPairAge = 0;
        int previousGameFocus = -1, previousHeadTracking = -1;
        ffvr::diagnostics::Mapping nativeDiagnostics;
        ffvr::diagnostics::State native{};
        ffvr::input::Mapper syntheticMapper;
        wchar_t backgroundTest[2]{}, motionTest[2]{};
        const bool syntheticTurnOnly =
            smokeSeconds && GetEnvironmentVariableW(L"FFVR_BACKGROUND_TEST", backgroundTest, 2) == 1 &&
            backgroundTest[0] == L'1' && GetEnvironmentVariableW(L"FFVR_MOCK_MOTION", motionTest, 2) == 1 &&
            motionTest[0] == L'1';
        if (syntheticTurnOnly)
            Log("Private-desktop motion test: sticks change tracking yaw only; system input stays "
                "disabled.\n");
        DWORD nextDiagnosticOpen = 0, lastStatus = 0;
        std::string previousReason;
        unsigned previousHandMask = ~0u;
        float previousStatusTurn = 0;
        std::uint64_t previousCaptured = 0, previousPairs = 0;
        const DWORD smokeStart = GetTickCount();
        if (smokeSeconds)
            Log("Timed runtime smoke: %lu seconds; controller input emission disabled.\n", smokeSeconds);
        InterlockedExchange(&mapping.shared->header.hostReady, 1);
        Log("Bridge ready: stereo=%s. Context policy=%s; Auto waits for an independently observed native "
            "player camera. F6/both thumbsticks select a manual override.\n",
            immersive ? "enabled" : "disabled",
            contextPolicy.mode == ffvr::ContextMode::Auto ? "auto"
            : gameplay                                    ? "gameplay"
                                                          : "menu");
        HANDLE game = OpenProcess(SYNCHRONIZE, FALSE, gamePid);
        if (!game)
            throw std::runtime_error("Game process is no longer available");
        while (!exit) {
            if (game && WaitForSingleObject(game, 0) == WAIT_OBJECT_0)
                break;
            if (smokeSeconds && GetTickCount() - smokeStart >= smokeSeconds * 1000) {
                if (!smokeExitRequested) {
                    smokeExitRequested = true;
                    if (running) {
                        const auto requested = xr.RequestExitSession(xr.session);
                        Log("Timed smoke xrRequestExitSession: %d\n", requested);
                        if (XR_FAILED(requested))
                            exit = true;
                    } else
                        exit = true;
                }
                if (GetTickCount() - smokeStart > smokeSeconds * 1000 + 3000) {
                    Log("Timed smoke exit event timeout\n");
                    exit = true;
                }
            }
            if (exit)
                break;
            mapping.Heartbeat();
            XrEventDataBuffer event{XR_TYPE_EVENT_DATA_BUFFER};
            while (xr.PollEvent(xr.instance, &event) == XR_SUCCESS) {
                if (event.type == XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED) {
                    state = reinterpret_cast<XrEventDataSessionStateChanged *>(&event)->state;
                    Log("OpenXR session state %d\n", state);
                    if (state == XR_SESSION_STATE_READY) {
                        XrSessionBeginInfo begin{XR_TYPE_SESSION_BEGIN_INFO};
                        begin.primaryViewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
                        Check(xr.BeginSession(xr.session, &begin), "xrBeginSession");
                        running = true;
                        recenter = true;
                    }
                    if (state == XR_SESSION_STATE_STOPPING) {
                        sink.Release();
                        Check(xr.EndSession(xr.session), "xrEndSession");
                        running = false;
                        if (smokeExitRequested)
                            exit = true;
                    }
                    if (state == XR_SESSION_STATE_EXITING || state == XR_SESSION_STATE_LOSS_PENDING)
                        exit = true;
                } else if (event.type == XR_TYPE_EVENT_DATA_INSTANCE_LOSS_PENDING)
                    exit = true;
                else if (event.type == XR_TYPE_EVENT_DATA_REFERENCE_SPACE_CHANGE_PENDING) {
                    const auto *change =
                        reinterpret_cast<const XrEventDataReferenceSpaceChangePending *>(&event);
                    if (change->referenceSpaceType == XR_REFERENCE_SPACE_TYPE_LOCAL) {
                        referenceChangeAt = change->changeTime;
                        requests.Cancel();
                        stereoReady = false;
                    }
                }
                event = {XR_TYPE_EVENT_DATA_BUFFER};
            }
            if (exit)
                break;
            if (!running) {
                sink.Release();
                Sleep(20);
                continue;
            }
            XrFrameWaitInfo wait{XR_TYPE_FRAME_WAIT_INFO};
            XrFrameState timing{XR_TYPE_FRAME_STATE};
            Check(xr.WaitFrame(xr.session, &wait, &timing), "xrWaitFrame");
            ++waitedFrames;
            if (referenceChangeAt && timing.predictedDisplayTime >= referenceChangeAt) {
                referenceChangeAt = 0;
                recenter = true;
            }
            XrFrameBeginInfo begin{XR_TYPE_FRAME_BEGIN_INFO};
            Check(xr.BeginFrame(xr.session, &begin), "xrBeginFrame");
            XrSpaceLocation head{XR_TYPE_SPACE_LOCATION};
            const bool located =
                XR_SUCCEEDED(xr.LocateSpace(xr.view, xr.local, timing.predictedDisplayTime, &head));
            const bool tracking = located && (head.locationFlags & XR_SPACE_LOCATION_ORIENTATION_VALID_BIT) &&
                                  (head.locationFlags & XR_SPACE_LOCATION_POSITION_VALID_BIT);
            DWORD contextTick = GetTickCount();
            if (static_cast<LONG>(contextTick - nextDiagnosticOpen) >= 0) {
                nativeDiagnostics.Open(gamePid);
                nextDiagnosticOpen = contextTick + 1000;
            }
            const bool nativeFresh = nativeDiagnostics.ReadCurrent(native);
            contextTick = GetTickCount();
            const bool candidate = nativeFresh && ffvr::diagnostics::CameraReady(native, contextTick);
            const bool automaticGameplay = contextPolicy.Update(candidate, contextTick);
            if (automaticGameplay != gameplay) {
                gameplay = automaticGameplay;
                sink.Release();
                mapper.Reset();
                requests.Cancel();
                stereoReady = false;
                Log("Input context=%s (policy=%s nativeCameraReady=%d)\n", gameplay ? "gameplay" : "menu",
                    contextPolicy.mode == ffvr::ContextMode::Auto ? "auto" : "manual", int(candidate));
            }
            std::array<ffvr::EyeView, 2> liveViews{};
            const bool viewsValid = xr.Views(timing.predictedDisplayTime, liveViews);
            if (tracking)
                ++trackedFrames;
            const bool f6 = !smokeSeconds && ffvr::input::Win32Sink::Focused(gamePid) &&
                            (GetAsyncKeyState(VK_F6) & 0x8000) != 0;
            if (f6 && !wasF6) {
                contextPolicy.Toggle(gameplay);
                gameplay = !gameplay;
                pausePending = false;
                sink.Release();
                mapper.Reset();
                Log("Input context=%s (manual F6 selection)\n", gameplay ? "gameplay" : "menu");
            }
            wasF6 = f6;
            auto sample =
                actions.Read(state == XR_SESSION_STATE_FOCUSED, tracking, timing.predictedDisplayTime);
            if (tracking && nativeFresh && (native.flags & ffvr::diagnostics::MovementBasis) &&
                std::isfinite(native.movementYaw)) {
                sample.movementYaw = native.movementYaw;
                sample.movementYawValid = true;
            }
            for (unsigned i = 0; i < 2; ++i) {
                if ((actions.trackedHands[i].gripFlags & 3) == 3)
                    ++gripFrames[i];
                if ((actions.trackedHands[i].aimFlags & 3) == 3)
                    ++aimFrames[i];
            }
            if (actions.trackingMask)
                ++handFrames;
            const bool gameFocused = ffvr::input::Win32Sink::Focused(gamePid);
            const bool cameraFocused = state == XR_SESSION_STATE_FOCUSED && gameFocused;
            if (previousGameFocus != int(gameFocused) || previousHeadTracking != int(tracking)) {
                Log("Tracking gate: gameForeground=%d hmdPoseValid=%d xrSessionState=%d; camera requires "
                    "foreground game and focused XR session.\n",
                    int(gameFocused), int(tracking), int(state));
                previousGameFocus = int(gameFocused);
                previousHeadTracking = int(tracking);
            }
            const DWORD inputTick = GetTickCount();
            float syntheticTurn = 0;
            if (syntheticTurnOnly) {
                auto testSample = sample;
                testSample.focused = testSample.focused && profile.enabled;
                syntheticTurn =
                    syntheticMapper
                        .Update(testSample, settings,
                                gameplay ? ffvr::input::Context::Gameplay : ffvr::input::Context::Menu,
                                inputTick)
                        .turnRadians;
            }
            // Keep the real keyboard/mouse mapper's foreground and smoke
            // guards intact. The test mapper contributes tracking yaw only.
            sample.focused = sample.focused && gameFocused && profile.enabled && !smokeSeconds;
            auto desired = mapper.Update(
                sample, settings, gameplay ? ffvr::input::Context::Gameplay : ffvr::input::Context::Menu,
                inputTick);
            if (desired.toggleContext) {
                contextPolicy.Toggle(gameplay);
                gameplay = !gameplay;
                pausePending = false;
                sink.Release();
                mapper.Reset();
                desired = {};
                Log("Input context=%s (both-thumbstick chord)\n", gameplay ? "gameplay" : "menu");
            }
            if (gameplay && desired.keys[VK_ESCAPE] && !pausePending) {
                pausePending = true;
                pauseTick = inputTick;
            }
            if (pausePending) {
                desired = {};
                if (inputTick - pauseTick < 80 && sample.focused)
                    desired.keys[VK_ESCAPE] = true;
                else {
                    pausePending = false;
                    gameplay = false;
                    contextPolicy.Pause();
                    mapper.Reset();
                    Log("Pause requested; input context=menu. Auto waits for native camera loss before "
                        "resuming.\n");
                }
            }
            if (desired.recenter)
                recenter = true;
            if (recenter && tracking) {
                panel = PanelPose(head.pose);
                recenter = false;
                ++recenterId;
                requests.Cancel();
                stereoReady = false;
                collecting = {};
            }
            turnYaw += desired.turnRadians + syntheticTurn;
            sink.Apply(desired, gamePid);
            // Native camera integration owns turnRadians; no uncalibrated mouse
            // movement is injected here. Menu pointer is an explicit option.
            const bool fresh = mapping.Read(frame);
            if (fresh)
                ++captured;
            const bool stereoActive = immersive && gameplay && tracking && viewsValid && !referenceChangeAt &&
                                      state == XR_SESSION_STATE_FOCUSED && (gameFocused || smokeSeconds);
            if (!stereoActive) {
                requests.Cancel();
                stereoReady = false;
            }
            if (stereoActive && fresh) {
                const auto result = requests.Accept(frame.metadata, GetTickCount());
                if (result != ffvr::StereoRequests::Result::Rejected)
                    collecting[frame.metadata.eyeIndex] = frame;
                else if (frame.metadata.eyeIndex != ffvr::kEyeMono)
                    ++rejectedEyes;
                if (result == ffvr::StereoRequests::Result::PairCompleted) {
                    readyFrames = std::move(collecting);
                    readyViews = requests.views;
                    readyTick = requests.startTick;
                    stereoReady = true;
                    ++stereoPairs;
                    maxEyeDelta = std::max<DWORD>(maxEyeDelta, requests.lastEyeDeltaMs);
                    maxPairAge = std::max<DWORD>(maxPairAge, requests.lastPairAgeMs);
                    for (unsigned i = 0; i < 2; ++i) {
                        auto &eye = readyFrames[i];
                        ffvr::overlay::Draw(eye.pixels, eye.width, eye.height, eye.metadata,
                                            desired.inventoryActive, desired.inventoryX, desired.inventoryY);
                        xr.UploadEye(i, eye);
                    }
                    uploaded += 2;
                }
            }
            if (stereoActive && (!requests.active || requests.Expired(inputTick))) {
                if (requests.Expired(inputTick))
                    ++expiredPairs;
                requests.Begin(liveViews, timing.predictedDisplayTime, waitedFrames, inputTick, turnYaw);
            }
            ffvr::TrackingPose packet{};
            packet.tick = inputTick;
            packet.recenterId = recenterId;
            packet.turnYaw = turnYaw;
            packet.hostPid = GetCurrentProcessId();
            packet.flags = located ? PoseFlags(head.locationFlags) : 0;
            if (cameraFocused || smokeSeconds)
                packet.flags |= ffvr::kSessionFocused;
            if (gameplay)
                packet.flags |= ffvr::kGameplay;
            if (desired.inventoryActive)
                packet.flags |= ffvr::kInventoryActive;
            const auto headWire = Wire(head.pose);
            std::copy_n(headWire.orientation, 4, packet.orientation);
            std::copy_n(headWire.position, 3, packet.position);
            std::copy(actions.trackedHands.begin(), actions.trackedHands.end(), packet.hands);
            packet.predictedDisplayTime = timing.predictedDisplayTime;
            packet.sampleId = waitedFrames;
            if (stereoActive && requests.active) {
                std::copy(requests.views.begin(), requests.views.end(), packet.eyes);
                packet.renderPredictedDisplayTime = requests.predictedTime;
                packet.renderSampleId = requests.sampleId;
                packet.pairId = requests.pairId;
                packet.requestId = requests.requestId;
                packet.requestedEye = requests.eye;
                packet.requestTick = requests.requestTick;
                packet.renderFlags = ffvr::kRenderStereo | ffvr::kRenderRequestValid;
                packet.renderWidth = requests.width;
                packet.renderHeight = requests.height;
                packet.renderTurnYaw = requests.turnYaw;
            }
            trackingWriter.Write(packet);
            const bool projectionReady =
                stereoActive && stereoReady && inputTick - readyTick <= requests.maxAgeMs;
            const bool fallback = gameplay && immersive && !projectionReady;
            const char *reason =
                !immersive    ? "stereo_disabled"
                : !gameplay   ? (contextPolicy.mode == ffvr::ContextMode::Auto ? "waiting_native_camera"
                                                                               : "manual_menu")
                : !tracking   ? "hmd_tracking_invalid"
                : !viewsValid ? "eye_views_invalid"
                : state != XR_SESSION_STATE_FOCUSED              ? "xr_not_focused"
                : (!gameFocused && !smokeSeconds)                ? "game_not_foreground"
                : projectionReady                                ? "stereo_active"
                : !nativeFresh                                   ? "native_diagnostics_missing"
                : !(native.flags & ffvr::diagnostics::Installed) ? "native_hooks_unavailable"
                : native.trackingGate != ffvr::diagnostics::Accepted
                    ? ffvr::diagnostics::GateName(native.trackingGate)
                : !native.applied    ? "camera_not_applied"
                : !native.projection ? "projection_not_applied"
                                     : "waiting_eye_pair";
            const wchar_t *banner = !gameplay
                                        ? (contextPolicy.mode == ffvr::ContextMode::Auto
                                               ? L"VR AUTO: waiting for the player camera / load a level"
                                               : L"VR MENU: press F6 or hold both sticks to enter VR")
                                    : !tracking                         ? L"VR: waiting for headset tracking"
                                    : state != XR_SESSION_STATE_FOCUSED ? L"VR: headset app is not focused"
                                    : (!gameFocused && !smokeSeconds)
                                        ? L"VR: focus the Freedom Fighters window"
                                        : L"VR: waiting for a camera stereo pair - diagnostics saved";
            if (previousReason != reason || inputTick - lastStatus >= 2000 ||
                previousHandMask != actions.trackingMask || std::fabs(turnYaw - previousStatusTurn) > .25f) {
                DWORD foregroundPid = 0;
                GetWindowThreadProcessId(GetForegroundWindow(), &foregroundPid);
                const double interval = lastStatus ? double(inputTick - lastStatus) / 1000 : 0;
                Log("VR status: %s; context=%s nativeReady=%d gameForeground=%d xr=%d frames=%llu pairs=%llu "
                    "nativeGate=%s camera=%llu projection=%llu\n",
                    reason, gameplay ? "gameplay" : "menu", int(candidate), int(gameFocused), int(state),
                    static_cast<unsigned long long>(captured), static_cast<unsigned long long>(stereoPairs),
                    ffvr::diagnostics::GateName(native.trackingGate),
                    static_cast<unsigned long long>(native.applied),
                    static_cast<unsigned long long>(native.projection));
                if (statusFile) {
                    const auto number = [](float value) {
                        return std::isfinite(value) ? double(value) : 0.0;
                    };
                    std::fprintf(statusFile,
                                 "{\"tick\":%lu,\"hostPid\":%lu,\"gamePid\":%lu,\"reason\":\"%s\",\"auto\":%"
                                 "s,\"gameplay\":%s,\"foregroundPid\":%lu,\"gameForeground\":%s,\"xrState\":%"
                                 "d,\"hmdFlags\":%llu,\"viewsValid\":%s,\"inputEnabled\":%s,\"inputError\":%"
                                 "lu,\"buttons\":%u,\"sticks\":[%.4f,%.4f,%.4f,%.4f],\"gripFlags\":[%u,%u],"
                                 "\"aimFlags\":[%u,%u],",
                                 inputTick, GetCurrentProcessId(), gamePid, reason,
                                 contextPolicy.mode == ffvr::ContextMode::Auto ? "true" : "false",
                                 gameplay ? "true" : "false", foregroundPid, gameFocused ? "true" : "false",
                                 int(state), static_cast<unsigned long long>(head.locationFlags),
                                 viewsValid ? "true" : "false", profile.enabled ? "true" : "false",
                                 sink.LastError(), sample.buttons, number(sample.leftX), number(sample.leftY),
                                 number(sample.rightX), number(sample.rightY),
                                 actions.trackedHands[0].gripFlags, actions.trackedHands[1].gripFlags,
                                 actions.trackedHands[0].aimFlags, actions.trackedHands[1].aimFlags);
                    std::fprintf(statusFile,
                                 "\"headPosition\":[%.4f,%.4f,%.4f],\"headOrientation\":[%.4f,%.4f,%.4f,%.4f]"
                                 ",\"gripPositions\":[",
                                 number(head.pose.position.x), number(head.pose.position.y),
                                 number(head.pose.position.z), number(head.pose.orientation.x),
                                 number(head.pose.orientation.y), number(head.pose.orientation.z),
                                 number(head.pose.orientation.w));
                    for (unsigned hand = 0; hand < 2; ++hand) {
                        const auto &pose = actions.trackedHands[hand].grip;
                        std::fprintf(statusFile, "%s[%.4f,%.4f,%.4f]", hand ? "," : "",
                                     number(pose.position[0]), number(pose.position[1]),
                                     number(pose.position[2]));
                    }
                    std::fprintf(statusFile,
                                 "],\"skinPalettes\":%llu,\"nativeRigCalls\":%llu,\"nativeRigApplied\":[%llu,"
                                 "%llu],\"nativeRigRejected\":%llu,\"headAnchors\":%llu,\"headHidden\":%llu,"
                                 "\"bones\":%u,\"headBone\":%u,\"movementYaw\":%.5f,\"nativeLookYaw\":%.5f,"
                                 "\"rootPosition\":[%.3f,%.3f,%.3f],\"eyeAnchor\":[%.3f,%.3f,%.3f],",
                                 static_cast<unsigned long long>(native.skinPalettes),
                                 static_cast<unsigned long long>(native.rigCalls),
                                 static_cast<unsigned long long>(native.rigApplied[0]),
                                 static_cast<unsigned long long>(native.rigApplied[1]),
                                 static_cast<unsigned long long>(native.rigRejected),
                                 static_cast<unsigned long long>(native.headAnchors),
                                 static_cast<unsigned long long>(native.headHidden), native.bones,
                                 native.headBone, number(native.movementYaw), number(native.nativeLookYaw),
                                 number(native.rootPosition[0]), number(native.rootPosition[1]),
                                 number(native.rootPosition[2]), number(native.eyeAnchor[0]),
                                 number(native.eyeAnchor[1]), number(native.eyeAnchor[2]));
                    std::fprintf(statusFile,
                                 "\"triggers\":[%.4f,%.4f],\"squeeze\":[%.4f,%.4f],\"fireRequested\":%s,"
                                 "\"aimRequested\":%s,",
                                 number(sample.leftTrigger), number(sample.rightTrigger),
                                 number(sample.leftGrip), number(sample.rightGrip),
                                 desired.leftMouse ? "true" : "false", desired.rightMouse ? "true" : "false");
                    std::fprintf(
                        statusFile,
                        "\"weaponCalibrated\":%s,\"inventoryActive\":%s,\"inventoryStick\":[%.4f,%.4f],"
                        "\"renderSource\":[%u,%u],\"muzzleReticle\":%s,",
                        (native.flags & ffvr::diagnostics::WeaponCalibrated) ? "true" : "false",
                        desired.inventoryActive ? "true" : "false", number(desired.inventoryX),
                        number(desired.inventoryY), frame.metadata.reserved[4], frame.metadata.reserved[5],
                        (frame.metadata.captureFlags & ffvr::kCaptureMuzzleReticle) ? "true" : "false");
                    std::fprintf(statusFile,
                                 "\"weaponTargetCalls\":%llu,\"weaponTargets\":%llu,\"weaponPoseCalls\":%llu,"
                                 "\"weaponPoses\":%llu,\"weaponRejected\":%llu,",
                                 static_cast<unsigned long long>(native.weaponTargetCalls),
                                 static_cast<unsigned long long>(native.weaponTargets),
                                 static_cast<unsigned long long>(native.weaponPoseCalls),
                                 static_cast<unsigned long long>(native.weaponPoses),
                                 static_cast<unsigned long long>(native.weaponRejected));
                    std::fprintf(statusFile,
                                 "\"handMode\":\"%s\",\"nativeSkinDraws\":%u,\"nativeSkinFailed\":%s,"
                                 "\"testNoInput\":%s,",
                                 handsEnabled ? "DiagnosticProxies" : "Native", native.skinDraws,
                                 (native.flags & ffvr::diagnostics::SkinPassFailed) ? "true" : "false",
                                 smokeSeconds ? "true" : "false");
                    std::fprintf(statusFile,
                                 "\"turnYaw\":%.4f,\"requestPairId\":%llu,\"requestSampleId\":%llu,"
                                 "\"capturePairId\":%llu,\"captureSampleId\":%llu,\"eyeDeltaMaxMs\":%lu,"
                                 "\"pairAgeMaxMs\":%lu,\"nativeSource\":%u,\"nativeRoute\":%u,"
                                 "\"nativeActor\":%u,\"nativeEyePosition\":[%.3f,%.3f,%.3f],",
                                 number(turnYaw), static_cast<unsigned long long>(requests.pairId),
                                 static_cast<unsigned long long>(requests.sampleId),
                                 static_cast<unsigned long long>(frame.metadata.pairId),
                                 static_cast<unsigned long long>(frame.metadata.sampleId), maxEyeDelta,
                                 maxPairAge, native.source, native.route, native.actor,
                                 number(native.eyePosition[0]), number(native.eyePosition[1]),
                                 number(native.eyePosition[2]));
                    std::fprintf(
                        statusFile,
                        "\"captured\":%llu,\"pairs\":%llu,\"projectionFrames\":%llu,\"handEyeViews\":%llu,"
                        "\"rejectedEyes\":%llu,\"expiredPairs\":%llu,\"captureHz\":%.2f,\"pairHz\":%.2f,"
                        "\"requestId\":%llu,\"requestedEye\":%u,\"requestAgeMs\":%u,\"captureFrame\":%llu,"
                        "\"captureEye\":%u,\"captureFlags\":%u,\"captureAgeMs\":%u,\"nativeFresh\":%s,"
                        "\"cameraReady\":%s,\"nativeGate\":\"%s\",\"trackingAgeMs\":%u,\"nativeObserved\":%"
                        "llu,\"nativeApplied\":%llu,\"nativeProjection\":%llu,\"nativeAim\":%llu,"
                        "\"nativeAimCalls\":%llu}\n",
                        static_cast<unsigned long long>(captured),
                        static_cast<unsigned long long>(stereoPairs),
                        static_cast<unsigned long long>(projectionFrames),
                        static_cast<unsigned long long>(handDrawEyes),
                        static_cast<unsigned long long>(rejectedEyes),
                        static_cast<unsigned long long>(expiredPairs),
                        interval ? (captured - previousCaptured) / interval : 0,
                        interval ? (stereoPairs - previousPairs) / interval : 0,
                        static_cast<unsigned long long>(requests.requestId), requests.eye,
                        unsigned(requests.active ? inputTick - requests.requestTick : 0),
                        static_cast<unsigned long long>(frame.id), frame.metadata.eyeIndex,
                        frame.metadata.captureFlags,
                        unsigned(frame.id ? inputTick - frame.metadata.frameTick : 0),
                        nativeFresh ? "true" : "false", candidate ? "true" : "false",
                        ffvr::diagnostics::GateName(native.trackingGate), native.trackingAgeMs,
                        static_cast<unsigned long long>(native.observed),
                        static_cast<unsigned long long>(native.applied),
                        static_cast<unsigned long long>(native.projection),
                        static_cast<unsigned long long>(native.aim),
                        static_cast<unsigned long long>(native.aimCalls));
                    std::fflush(statusFile);
                }
                previousReason = reason;
                lastStatus = inputTick;
                previousCaptured = captured;
                previousPairs = stereoPairs;
                previousHandMask = actions.trackingMask;
                previousStatusTurn = turnYaw;
            }
            if (fallback != wasFallback) {
                Log(fallback ? "Stereo unavailable: waiting for a native eye pair; showing available mono "
                               "frames on a flat panel without hands.\n"
                             : "Stereo fallback ended; see current context and pair statistics.\n");
                wasFallback = fallback;
            }
            if ((!gameplay || !immersive || (fallback && frame.metadata.eyeIndex == ffvr::kEyeMono)) &&
                fresh && timing.shouldRender) {
                if (statusOverlay)
                    ffvr::StatusOverlay(frame.pixels, frame.width, frame.height, banner);
                std::uint32_t index = 0;
                XrSwapchainImageAcquireInfo acquire{XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
                Check(xr.AcquireSwapchainImage(xr.swapchain, &acquire, &index), "xrAcquireSwapchainImage");
                XrSwapchainImageWaitInfo imageWait{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};
                imageWait.timeout = XR_INFINITE_DURATION;
                Check(xr.WaitSwapchainImage(xr.swapchain, &imageWait), "xrWaitSwapchainImage");
                if (xr.format == DXGI_FORMAT_R8G8B8A8_UNORM || xr.format == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB)
                    for (std::size_t i = 0; i < frame.pixels.size(); i += 4)
                        std::swap(frame.pixels[i], frame.pixels[i + 2]);
                D3D11_BOX box{0, 0, 0, frame.width, frame.height, 1};
                xr.context->UpdateSubresource(xr.images[index].texture, 0, &box, frame.pixels.data(),
                                              frame.stride, 0);
                xr.context->Flush();
                XrSwapchainImageReleaseInfo release{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
                Check(xr.ReleaseSwapchainImage(xr.swapchain, &release), "xrReleaseSwapchainImage");
                width = frame.width;
                height = frame.height;
                hasImage = true;
                ++uploaded;
            }
            XrCompositionLayerQuad quad{XR_TYPE_COMPOSITION_LAYER_QUAD};
            quad.space = xr.local;
            quad.eyeVisibility = XR_EYE_VISIBILITY_BOTH;
            quad.subImage.swapchain = xr.swapchain;
            quad.subImage.imageRect.extent = {static_cast<std::int32_t>(width),
                                              static_cast<std::int32_t>(height)};
            quad.pose = panel;
            quad.size = {2.4f, width ? 2.4f * height / width : 1.35f};
            std::array<XrCompositionLayerProjectionView, 2> projectionViews{
                {{XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW}, {XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW}}};
            XrCompositionLayerProjection projection{XR_TYPE_COMPOSITION_LAYER_PROJECTION};
            projection.space = xr.local;
            projection.viewCount = 2;
            projection.views = projectionViews.data();
            if (timing.shouldRender && projectionReady) {
                const auto models = HandModels(actions.trackedHands, inputTick);
                for (unsigned i = 0; i < 2; ++i) {
                    auto &view = projectionViews[i];
                    const auto &source = readyViews[i];
                    const auto &image = readyFrames[i];
                    const auto index = xr.AcquireEye(i, image.width, image.height);
                    D3D11_VIEWPORT viewport{
                        0, 0, static_cast<float>(image.width), static_cast<float>(image.height), 0, 1};
                    if (handsEnabled &&
                        !handsRenderer.Render(xr.context, xr.eyes[i].target, viewport, HandEye(source),
                                              models, inputTick, state == XR_SESSION_STATE_FOCUSED))
                        throw std::runtime_error("Tracked controller draw failed");
                    if (handsEnabled && handsRenderer.LastVertexCount()) {
                        ++handDrawEyes;
                        handVerticesMax = std::max(handVerticesMax, handsRenderer.LastVertexCount());
                    }
                    xr.ReleaseEye(i, index, image.width, image.height);
                    view.pose = Pose(source.pose);
                    view.fov = {source.fov[0], source.fov[1], source.fov[2], source.fov[3]};
                    view.subImage.swapchain = xr.eyes[i].chain;
                    view.subImage.imageRect.extent = {static_cast<std::int32_t>(image.width),
                                                      static_cast<std::int32_t>(image.height)};
                }
            }
            const XrCompositionLayerBaseHeader *layer = nullptr;
            if (projectionReady)
                layer = reinterpret_cast<const XrCompositionLayerBaseHeader *>(&projection);
            else if ((!gameplay || !immersive || fallback) && hasImage)
                layer = reinterpret_cast<const XrCompositionLayerBaseHeader *>(&quad);
            XrFrameEndInfo end{XR_TYPE_FRAME_END_INFO};
            end.displayTime = timing.predictedDisplayTime;
            end.environmentBlendMode = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
            if (timing.shouldRender && layer) {
                end.layerCount = 1;
                end.layers = &layer;
            }
            Check(xr.EndFrame(xr.session, &end), "xrEndFrame");
            if (end.layerCount)
                ++submitted;
            if (end.layerCount && projectionReady)
                ++projectionFrames;
        }
        sink.Release();
        if (game)
            CloseHandle(game);
        Log("Session stats: waited=%llu captured=%llu uploaded=%llu submitted=%llu hmdTrackingValid=%llu "
            "controllerTracked=%llu\n",
            static_cast<unsigned long long>(waitedFrames), static_cast<unsigned long long>(captured),
            static_cast<unsigned long long>(uploaded), static_cast<unsigned long long>(submitted),
            static_cast<unsigned long long>(trackedFrames), static_cast<unsigned long long>(handFrames));
        Log("Stereo stats: pairs=%llu projectionFrames=%llu rejectedEyes=%llu expiredPairs=%llu "
            "eyeDeltaMaxMs=%lu pairAgeMaxMs=%lu gripValidL=%llu gripValidR=%llu aimValidL=%llu "
            "aimValidR=%llu\n",
            static_cast<unsigned long long>(stereoPairs), static_cast<unsigned long long>(projectionFrames),
            static_cast<unsigned long long>(rejectedEyes), static_cast<unsigned long long>(expiredPairs),
            maxEyeDelta, maxPairAge, static_cast<unsigned long long>(gripFrames[0]),
            static_cast<unsigned long long>(gripFrames[1]), static_cast<unsigned long long>(aimFrames[0]),
            static_cast<unsigned long long>(aimFrames[1]));
        Log("Hands stats: mode=%s nativeRig=[%llu,%llu] nativeColourDraws=%u skinFailed=%d "
            "proxyEyeViews=%llu proxyMaxVertices=%zu; physical gameplay calibration pending.\n",
            handsEnabled ? "DiagnosticProxies" : "Native",
            static_cast<unsigned long long>(native.rigApplied[0]),
            static_cast<unsigned long long>(native.rigApplied[1]), native.skinDraws,
            int((native.flags & ffvr::diagnostics::SkinPassFailed) != 0),
            static_cast<unsigned long long>(handDrawEyes), handVerticesMax);
        Log("Host stopped.\n");
        if (smokeSeconds && (!uploaded || !submitted)) {
            Log("Timed smoke did not submit a captured panel.\n");
            return 3;
        }
    } catch (const std::exception &error) {
        Log("Host error: %s\n", error.what());
        return 1;
    }
    if (logFile) {
        std::fclose(logFile);
        logFile = nullptr;
    }
    return 0;
}
