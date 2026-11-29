// Isolated test-only OpenXR loader. Never copy this over vendor/openxr_loader.dll.
// Provides synthetic tracking and real offscreen D3D11 textures without a headset.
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
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>
#include "../src/ffvr_camera_math.hpp"

namespace {
struct Action {
    std::string name;
    XrActionType type;
};
struct Space {
    bool view = false, hand = false, aim = false;
    unsigned side = 0;
};
struct Swapchain {
    std::array<ID3D11Texture2D *, 3> textures{};
    UINT width = 0, height = 0;
    DXGI_FORMAT format{};
    unsigned next = 0, index = 0, released = 0;
    bool acquired = false, waited = false, hasReleased = false;
};
struct Statistics {
    unsigned failures = 0, acquires = 0, waits = 0, releases = 0, projectionFrames = 0,
             validProjectionFrames = 0;
    unsigned quadFrames = 0, quadAfterProjection = 0, gripQueries = 0, aimQueries = 0, waitFrames = 0,
             beginFrames = 0, endFrames = 0;
    unsigned sessionBegin = 0, sessionEnd = 0, bluePixels[2]{}, orangePixels[2]{};
    bool pixelReadback = false, projectionReadback = false;
    const char *lastFailure = "";
} stats;
int instanceTag = 0, sessionTag = 0, actionSetTag = 0;
ID3D11Device *device = nullptr;
std::vector<Action *> actions;
std::vector<Space *> spaces;
std::vector<Swapchain *> chains;
std::unordered_map<std::string, XrPath> pathIds;
std::unordered_map<XrPath, std::string> pathNames;
bool running = false, stopRequested = false, frameWaited = false, frameBegun = false;
unsigned eventStage = 0;
XrTime predicted = 0;
XrTime motionStart = 0;
unsigned motionPhases = 0, rightLostQueries = 0;
XrInstance Instance() { return reinterpret_cast<XrInstance>(&instanceTag); }
XrSession Session() { return reinterpret_cast<XrSession>(&sessionTag); }
XrActionSet ActionSet() { return reinterpret_cast<XrActionSet>(&actionSetTag); }
XrResult Fail(const char *text) {
    ++stats.failures;
    stats.lastFailure = text;
    return XR_ERROR_VALIDATION_FAILURE;
}
bool Live(Swapchain *chain) { return std::find(chains.begin(), chains.end(), chain) != chains.end(); }
XrTime Now() { return static_cast<XrTime>(GetTickCount64()) * 1000000 + 11000000; }
XrPosef Identity() {
    XrPosef pose{};
    pose.orientation.w = 1;
    return pose;
}
bool Motion() {
    wchar_t value[2]{};
    return GetEnvironmentVariableW(L"FFVR_MOCK_MOTION", value, 2) == 1 && value[0] == L'1';
}
float MotionTime(XrTime time) { return motionStart ? float(double(time - motionStart) / 1e9) : 0; }
unsigned MotionPhase(XrTime time) {
    if (!Motion())
        return 0;
    const float t = std::fmod(std::max(0.f, MotionTime(time)), 10.f);
    return t < 3 ? 0 : t < 5 ? 1 : t < 7 ? 2 : t < 8 ? 3 : 4;
}
ffvr::camera::Quat Angles(float yaw, float pitch, float roll) {
    using namespace ffvr::camera;
    return Multiply(Multiply({0, std::sin(yaw / 2), 0, std::cos(yaw / 2)},
                             {std::sin(pitch / 2), 0, 0, std::cos(pitch / 2)}),
                    {0, 0, std::sin(roll / 2), std::cos(roll / 2)});
}
XrPosef Head(XrTime time) {
    auto pose = Identity();
    pose.position.y = 1.6f;
    const auto phase = MotionPhase(time);
    motionPhases |= 1u << phase;
    auto q = Angles(0, 0, 0);
    if (phase == 1) {
        pose.position = {.08f, 1.55f, -.04f};
        q = Angles(.4f, .15f, 0);
    }
    if (phase == 2 || phase == 3) {
        pose.position = {-.06f, 1.66f, .03f};
        q = Angles(-.35f, -.1f, .12f);
    }
    pose.orientation = {q.x, q.y, q.z, q.w};
    return pose;
}
bool PoseValid(const XrPosef &pose) {
    const auto &q = pose.orientation;
    const auto &p = pose.position;
    const float n = q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w;
    return std::isfinite(n) && std::fabs(n - 1) < .01f && std::isfinite(p.x) && std::isfinite(p.y) &&
           std::isfinite(p.z);
}
bool FovValid(const XrFovf &fov) {
    return std::isfinite(fov.angleLeft) && std::isfinite(fov.angleRight) && std::isfinite(fov.angleUp) &&
           std::isfinite(fov.angleDown) && fov.angleLeft < fov.angleRight && fov.angleDown < fov.angleUp &&
           std::fabs(fov.angleLeft) < 1.55f && std::fabs(fov.angleRight) < 1.55f;
}
void ReadPixels(Swapchain &chain, unsigned eye, const XrRect2Di &rect) {
    if (!device || !chain.hasReleased)
        return;
    auto *source = chain.textures[chain.released];
    D3D11_TEXTURE2D_DESC desc{};
    source->GetDesc(&desc);
    desc.Usage = D3D11_USAGE_STAGING;
    desc.BindFlags = 0;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    desc.MiscFlags = 0;
    ID3D11Texture2D *staging = nullptr;
    if (FAILED(device->CreateTexture2D(&desc, nullptr, &staging))) {
        Fail("pixel_staging");
        return;
    }
    ID3D11DeviceContext *context = nullptr;
    device->GetImmediateContext(&context);
    context->CopyResource(staging, source);
    D3D11_MAPPED_SUBRESOURCE map{};
    if (SUCCEEDED(context->Map(staging, 0, D3D11_MAP_READ, 0, &map))) {
        wchar_t capture[32768]{};
        if (stats.projectionFrames && GetEnvironmentVariableW(L"FFVR_MOCK_CAPTURE_DIR", capture, 32768) > 0) {
            const auto path =
                std::wstring(capture) + (eye ? L"\\host-eye-right.bmp" : L"\\host-eye-left.bmp");
            FILE *file = _wfopen(path.c_str(), L"wb");
            if (file) {
                BITMAPFILEHEADER header{};
                header.bfType = 0x4d42;
                header.bfOffBits = sizeof(header) + sizeof(BITMAPINFOHEADER);
                header.bfSize = header.bfOffBits + rect.extent.width * rect.extent.height * 4;
                BITMAPINFOHEADER info{};
                info.biSize = sizeof(info);
                info.biWidth = rect.extent.width;
                info.biHeight = -rect.extent.height;
                info.biPlanes = 1;
                info.biBitCount = 32;
                std::fwrite(&header, sizeof(header), 1, file);
                std::fwrite(&info, sizeof(info), 1, file);
                for (int y = rect.offset.y; y < rect.offset.y + rect.extent.height; ++y) {
                    const auto *row =
                        static_cast<const unsigned char *>(map.pData) + y * map.RowPitch + rect.offset.x * 4;
                    std::vector<unsigned char> copy(row, row + rect.extent.width * 4);
                    for (std::size_t x = 0; x < copy.size(); x += 4) {
                        if (chain.format != DXGI_FORMAT_B8G8R8A8_UNORM)
                            std::swap(copy[x], copy[x + 2]);
                        copy[x + 3] = 255;
                    }
                    std::fwrite(copy.data(), copy.size(), 1, file);
                }
                std::fclose(file);
            }
        }
        for (int y = rect.offset.y; y < rect.offset.y + rect.extent.height; ++y) {
            const auto *row = static_cast<const unsigned char *>(map.pData) + y * map.RowPitch;
            for (int x = rect.offset.x; x < rect.offset.x + rect.extent.width; ++x) {
                const auto *pixel = row + x * 4;
                const unsigned blue = chain.format == DXGI_FORMAT_B8G8R8A8_UNORM ? pixel[0] : pixel[2];
                const unsigned red = chain.format == DXGI_FORMAT_B8G8R8A8_UNORM ? pixel[2] : pixel[0];
                if (blue > 100 && red < 80)
                    ++stats.bluePixels[eye];
                if (red > 150 && blue < 100)
                    ++stats.orangePixels[eye];
            }
        }
        context->Unmap(staging, 0);
    } else
        Fail("pixel_readback_map");
    context->Release();
    staging->Release();
}
void Report() {
    wchar_t path[32768]{};
    const DWORD length = GetEnvironmentVariableW(L"FFVR_MOCK_REPORT", path, 32768);
    if (!length || length >= 32768)
        return;
    FILE *file = _wfopen(path, L"wb");
    if (!file)
        return;
    const bool finish = !stats.failures && (stats.projectionFrames || stats.quadFrames) &&
                        stats.validProjectionFrames == stats.projectionFrames &&
                        stats.acquires == stats.waits && stats.waits == stats.releases &&
                        stats.waitFrames == stats.beginFrames && stats.beginFrames == stats.endFrames &&
                        stats.sessionBegin == 1 && stats.sessionEnd == 1;
    std::fprintf(
        file,
        "{\"mock\":true,\"failures\":%u,\"lastFailure\":\"%s\",\"acquires\":%u,\"waits\":%u,\"releases\":%u,"
        "\"projectionFrames\":%u,\"validProjectionFrames\":%u,\"quadFrames\":%u,\"gripQueries\":%u,"
        "\"aimQueries\":%u,"
        "\"waitFrames\":%u,\"beginFrames\":%u,\"endFrames\":%u,\"sessionBegin\":%u,\"sessionEnd\":%u,"
        "\"bluePixels\":[%u,%u],\"orangePixels\":[%u,%u],\"sceneFinish\":%s,\"motion\":%s,\"motionPhases\":%"
        "u,\"rightLostQueries\":%u,\"quadAfterProjection\":%u}\n",
        stats.failures, stats.lastFailure, stats.acquires, stats.waits, stats.releases,
        stats.projectionFrames, stats.validProjectionFrames, stats.quadFrames, stats.gripQueries,
        stats.aimQueries, stats.waitFrames, stats.beginFrames, stats.endFrames, stats.sessionBegin,
        stats.sessionEnd, stats.bluePixels[0], stats.bluePixels[1], stats.orangePixels[0],
        stats.orangePixels[1], finish ? "true" : "false", Motion() ? "true" : "false", motionPhases,
        rightLostQueries, stats.quadAfterProjection);
    std::fclose(file);
}
} // namespace

extern "C" XrResult XRAPI_CALL xrCreateInstance(const XrInstanceCreateInfo *, XrInstance *output) {
    *output = Instance();
    return XR_SUCCESS;
}
extern "C" XrResult XRAPI_CALL xrDestroyInstance(XrInstance) {
    Report();
    return XR_SUCCESS;
}
extern "C" XrResult XRAPI_CALL xrGetInstanceProperties(XrInstance, XrInstanceProperties *output) {
    output->runtimeVersion = XR_MAKE_VERSION(1, 0, 0);
    std::strcpy(output->runtimeName, "FFVR deterministic offline mock");
    return XR_SUCCESS;
}
extern "C" XrResult XRAPI_CALL xrGetSystem(XrInstance, const XrSystemGetInfo *, XrSystemId *output) {
    *output = 1;
    return XR_SUCCESS;
}
extern "C" XrResult XRAPI_CALL xrGetSystemProperties(XrInstance, XrSystemId, XrSystemProperties *output) {
    output->systemId = 1;
    std::strcpy(output->systemName, "Synthetic HMD - no real headset accessed");
    output->trackingProperties = {XR_TRUE, XR_TRUE};
    output->graphicsProperties.maxSwapchainImageWidth = 1920;
    output->graphicsProperties.maxSwapchainImageHeight = 1080;
    output->graphicsProperties.maxLayerCount = 16;
    return XR_SUCCESS;
}
extern "C" XrResult XRAPI_CALL xrGetD3D11GraphicsRequirementsKHR(XrInstance, XrSystemId,
                                                                 XrGraphicsRequirementsD3D11KHR *output) {
    IDXGIFactory1 *factory = nullptr;
    IDXGIAdapter1 *adapter = nullptr;
    HRESULT result = CreateDXGIFactory1(__uuidof(IDXGIFactory1), reinterpret_cast<void **>(&factory));
    if (SUCCEEDED(result))
        result = factory->EnumAdapters1(0, &adapter);
    if (SUCCEEDED(result)) {
        DXGI_ADAPTER_DESC1 desc{};
        result = adapter->GetDesc1(&desc);
        output->adapterLuid = desc.AdapterLuid;
    }
    if (adapter)
        adapter->Release();
    if (factory)
        factory->Release();
    output->minFeatureLevel = D3D_FEATURE_LEVEL_10_0;
    return SUCCEEDED(result) ? XR_SUCCESS : Fail("graphics_adapter");
}
extern "C" XrResult XRAPI_CALL xrCreateSession(XrInstance, const XrSessionCreateInfo *input,
                                               XrSession *output) {
    const auto *binding = static_cast<const XrGraphicsBindingD3D11KHR *>(input->next);
    if (!binding || binding->type != XR_TYPE_GRAPHICS_BINDING_D3D11_KHR || !binding->device)
        return Fail("session_graphics_binding");
    device = binding->device;
    device->AddRef();
    *output = Session();
    eventStage = 0;
    return XR_SUCCESS;
}
extern "C" XrResult XRAPI_CALL xrDestroySession(XrSession) {
    if (device) {
        device->Release();
        device = nullptr;
    }
    return XR_SUCCESS;
}
extern "C" XrResult XRAPI_CALL xrCreateReferenceSpace(XrSession, const XrReferenceSpaceCreateInfo *input,
                                                      XrSpace *output) {
    auto *space = new Space;
    space->view = input->referenceSpaceType == XR_REFERENCE_SPACE_TYPE_VIEW;
    spaces.push_back(space);
    *output = reinterpret_cast<XrSpace>(space);
    return XR_SUCCESS;
}
extern "C" XrResult XRAPI_CALL xrCreateActionSpace(XrSession, const XrActionSpaceCreateInfo *input,
                                                   XrSpace *output) {
    auto *space = new Space;
    space->hand = true;
    space->aim = reinterpret_cast<Action *>(input->action)->name == "aim_pose";
    space->side = pathNames[input->subactionPath].find("right") != std::string::npos ? 1 : 0;
    spaces.push_back(space);
    *output = reinterpret_cast<XrSpace>(space);
    return XR_SUCCESS;
}
extern "C" XrResult XRAPI_CALL xrDestroySpace(XrSpace handle) {
    auto *space = reinterpret_cast<Space *>(handle);
    spaces.erase(std::remove(spaces.begin(), spaces.end(), space), spaces.end());
    delete space;
    return XR_SUCCESS;
}
extern "C" XrResult XRAPI_CALL xrLocateSpace(XrSpace handle, XrSpace, XrTime time, XrSpaceLocation *output) {
    auto *space = reinterpret_cast<Space *>(handle);
    output->pose = Identity();
    output->locationFlags = XR_SPACE_LOCATION_ORIENTATION_VALID_BIT | XR_SPACE_LOCATION_POSITION_VALID_BIT |
                            XR_SPACE_LOCATION_ORIENTATION_TRACKED_BIT |
                            XR_SPACE_LOCATION_POSITION_TRACKED_BIT;
    if (space->hand) {
        wchar_t native[2]{};
        const bool character =
            GetEnvironmentVariableW(L"FFVR_MOCK_NATIVE_CHARACTER", native, 2) == 1 && native[0] == L'1';
        output->pose.position = character ? XrVector3f{space->side ? .18f : -.18f, 1.45f, -.28f}
                                          : XrVector3f{space->side ? .2f : -.2f, 1.25f, -.4f};
        const auto phase = MotionPhase(time);
        auto q = Angles(0, 0, 0);
        if (phase == 1) {
            if (!space->side) {
                output->pose.position = {-.22f, 1.6f, -.35f};
                q = Angles(0, 0, .3f);
            } else
                q = Angles(-.2f, 0, 0);
        }
        if (phase == 2 || phase == 3) {
            if (space->side) {
                output->pose.position = {.22f, 1.6f, -.32f};
                q = Angles(.3f, 0, -.2f);
            }
        }
        output->pose.orientation = {q.x, q.y, q.z, q.w};
        if (Motion() && phase == 3 && space->side) {
            output->locationFlags = 0;
            ++rightLostQueries;
        }
        if (space->aim)
            ++stats.aimQueries;
        else
            ++stats.gripQueries;
    } else if (space->view)
        output->pose = Head(time);
    return XR_SUCCESS;
}
extern "C" XrResult XRAPI_CALL xrLocateViews(XrSession, const XrViewLocateInfo *input, XrViewState *state,
                                             uint32_t capacity, uint32_t *count, XrView *output) {
    *count = 2;
    if (capacity < 2)
        return XR_ERROR_SIZE_INSUFFICIENT;
    state->viewStateFlags = XR_VIEW_STATE_ORIENTATION_VALID_BIT | XR_VIEW_STATE_POSITION_VALID_BIT |
                            XR_VIEW_STATE_ORIENTATION_TRACKED_BIT | XR_VIEW_STATE_POSITION_TRACKED_BIT;
    const auto head = Head(input->displayTime);
    for (unsigned eye = 0; eye < 2; ++eye) {
        output[eye].pose = head;
        const auto q = head.orientation;
        const auto offset = ffvr::camera::Rotate({q.x, q.y, q.z, q.w}, {eye ? .032f : -.032f, 0, 0});
        output[eye].pose.position.x += offset.x;
        output[eye].pose.position.y += offset.y;
        output[eye].pose.position.z += offset.z;
        output[eye].fov = {eye ? -.74f : -.82f, eye ? .82f : .74f, .8f, -.8f};
    }
    return XR_SUCCESS;
}
extern "C" XrResult XRAPI_CALL xrEnumerateSwapchainFormats(XrSession, uint32_t capacity, uint32_t *count,
                                                           int64_t *formats) {
    *count = 2;
    if (!capacity)
        return XR_SUCCESS;
    if (capacity < 2)
        return XR_ERROR_SIZE_INSUFFICIENT;
    formats[0] = DXGI_FORMAT_B8G8R8A8_UNORM;
    formats[1] = DXGI_FORMAT_R8G8B8A8_UNORM;
    return XR_SUCCESS;
}
extern "C" XrResult XRAPI_CALL xrCreateSwapchain(XrSession, const XrSwapchainCreateInfo *input,
                                                 XrSwapchain *output) {
    if (!device || !input->width || !input->height || input->arraySize != 1 || input->sampleCount != 1)
        return Fail("swapchain_description");
    auto *chain = new Swapchain;
    chain->width = input->width;
    chain->height = input->height;
    chain->format = static_cast<DXGI_FORMAT>(input->format);
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = input->width;
    desc.Height = input->height;
    desc.MipLevels = desc.ArraySize = 1;
    desc.Format = chain->format;
    // Some runtimes expose a typeless resource for a typed XR swapchain.
    // A null RTV descriptor cannot infer a typed view for such a texture.
    wchar_t typeless[2]{};
    if (GetEnvironmentVariableW(L"FFVR_MOCK_TYPELESS", typeless, 2) == 1 && typeless[0] == L'1')
        desc.Format = chain->format == DXGI_FORMAT_B8G8R8A8_UNORM ? DXGI_FORMAT_B8G8R8A8_TYPELESS
                                                                  : DXGI_FORMAT_R8G8B8A8_TYPELESS;
    desc.SampleDesc.Count = 1;
    desc.Usage = D3D11_USAGE_DEFAULT;
    desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    for (auto &texture : chain->textures)
        if (FAILED(device->CreateTexture2D(&desc, nullptr, &texture))) {
            for (auto *item : chain->textures)
                if (item)
                    item->Release();
            delete chain;
            return Fail("swapchain_texture_create");
        }
    chains.push_back(chain);
    *output = reinterpret_cast<XrSwapchain>(chain);
    return XR_SUCCESS;
}
extern "C" XrResult XRAPI_CALL xrDestroySwapchain(XrSwapchain handle) {
    auto *chain = reinterpret_cast<Swapchain *>(handle);
    if (!Live(chain))
        return Fail("destroy_unknown_swapchain");
    if (chain->acquired)
        Fail("destroy_acquired_swapchain");
    for (auto *texture : chain->textures)
        texture->Release();
    chains.erase(std::remove(chains.begin(), chains.end(), chain), chains.end());
    delete chain;
    return XR_SUCCESS;
}
extern "C" XrResult XRAPI_CALL xrEnumerateSwapchainImages(XrSwapchain handle, uint32_t capacity,
                                                          uint32_t *count,
                                                          XrSwapchainImageBaseHeader *output) {
    auto *chain = reinterpret_cast<Swapchain *>(handle);
    if (!Live(chain))
        return Fail("enumerate_unknown_swapchain");
    *count = 3;
    if (!capacity)
        return XR_SUCCESS;
    if (capacity < 3)
        return XR_ERROR_SIZE_INSUFFICIENT;
    auto *images = reinterpret_cast<XrSwapchainImageD3D11KHR *>(output);
    for (unsigned i = 0; i < 3; ++i)
        images[i].texture = chain->textures[i];
    return XR_SUCCESS;
}
extern "C" XrResult XRAPI_CALL xrAcquireSwapchainImage(XrSwapchain handle,
                                                       const XrSwapchainImageAcquireInfo *, uint32_t *index) {
    auto *chain = reinterpret_cast<Swapchain *>(handle);
    if (!Live(chain) || chain->acquired)
        return Fail("acquire_call_order");
    chain->index = chain->next++ % 3;
    chain->acquired = true;
    chain->waited = false;
    *index = chain->index;
    ++stats.acquires;
    return XR_SUCCESS;
}
extern "C" XrResult XRAPI_CALL xrWaitSwapchainImage(XrSwapchain handle, const XrSwapchainImageWaitInfo *) {
    auto *chain = reinterpret_cast<Swapchain *>(handle);
    if (!Live(chain) || !chain->acquired || chain->waited)
        return Fail("wait_call_order");
    chain->waited = true;
    ++stats.waits;
    return XR_SUCCESS;
}
extern "C" XrResult XRAPI_CALL xrReleaseSwapchainImage(XrSwapchain handle,
                                                       const XrSwapchainImageReleaseInfo *) {
    auto *chain = reinterpret_cast<Swapchain *>(handle);
    if (!Live(chain) || !chain->acquired || !chain->waited)
        return Fail("release_call_order");
    chain->acquired = false;
    chain->waited = false;
    chain->released = chain->index;
    chain->hasReleased = true;
    ++stats.releases;
    return XR_SUCCESS;
}
extern "C" XrResult XRAPI_CALL xrPollEvent(XrInstance, XrEventDataBuffer *output) {
    XrSessionState state = XR_SESSION_STATE_UNKNOWN;
    if (eventStage == 0) {
        state = XR_SESSION_STATE_READY;
        eventStage = 1;
    } else if (eventStage == 1 && running) {
        state = XR_SESSION_STATE_FOCUSED;
        eventStage = 2;
    } else if (stopRequested && eventStage == 2) {
        state = XR_SESSION_STATE_STOPPING;
        eventStage = 3;
    } else if (eventStage == 3 && !running) {
        state = XR_SESSION_STATE_EXITING;
        eventStage = 4;
    } else
        return XR_EVENT_UNAVAILABLE;
    auto *event = reinterpret_cast<XrEventDataSessionStateChanged *>(output);
    *event = {XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED};
    event->session = Session();
    event->state = state;
    event->time = Now();
    return XR_SUCCESS;
}
extern "C" XrResult XRAPI_CALL xrBeginSession(XrSession, const XrSessionBeginInfo *) {
    if (running)
        return Fail("begin_session_call_order");
    running = true;
    motionStart = Now();
    ++stats.sessionBegin;
    return XR_SUCCESS;
}
extern "C" XrResult XRAPI_CALL xrEndSession(XrSession) {
    if (!running || frameBegun)
        return Fail("end_session_call_order");
    running = false;
    ++stats.sessionEnd;
    return XR_SUCCESS;
}
extern "C" XrResult XRAPI_CALL xrRequestExitSession(XrSession) {
    stopRequested = true;
    return XR_SUCCESS;
}
extern "C" XrResult XRAPI_CALL xrWaitFrame(XrSession, const XrFrameWaitInfo *, XrFrameState *output) {
    if (!running || frameWaited || frameBegun)
        return Fail("wait_frame_call_order");
    Sleep(10);
    predicted = Now();
    frameWaited = true;
    ++stats.waitFrames;
    output->predictedDisplayTime = predicted;
    output->predictedDisplayPeriod = 11000000;
    output->shouldRender = XR_TRUE;
    return XR_SUCCESS;
}
extern "C" XrResult XRAPI_CALL xrBeginFrame(XrSession, const XrFrameBeginInfo *) {
    if (!frameWaited || frameBegun)
        return Fail("begin_frame_call_order");
    frameWaited = false;
    frameBegun = true;
    ++stats.beginFrames;
    return XR_SUCCESS;
}
extern "C" XrResult XRAPI_CALL xrEndFrame(XrSession, const XrFrameEndInfo *input) {
    if (!frameBegun || input->displayTime != predicted)
        return Fail("end_frame_call_order");
    frameBegun = false;
    ++stats.endFrames;
    if (input->layerCount > 1)
        return Fail("unexpected_layer_count");
    if (!input->layerCount)
        return XR_SUCCESS;
    const auto *layer = input->layers[0];
    if (layer->type == XR_TYPE_COMPOSITION_LAYER_QUAD) {
        const auto *quad = reinterpret_cast<const XrCompositionLayerQuad *>(layer);
        auto *chain = reinterpret_cast<Swapchain *>(quad->subImage.swapchain);
        const auto &rect = quad->subImage.imageRect;
        if (!Live(chain) || chain->acquired || !chain->hasReleased || rect.offset.x < 0 ||
            rect.offset.y < 0 || rect.extent.width <= 0 || rect.extent.height <= 0 ||
            unsigned(rect.offset.x + rect.extent.width) > chain->width ||
            unsigned(rect.offset.y + rect.extent.height) > chain->height)
            return Fail("quad_image_or_rect");
        ++stats.quadFrames;
        if (stats.projectionFrames)
            ++stats.quadAfterProjection;
        if (!stats.pixelReadback) {
            ReadPixels(*chain, 0, rect);
            stats.pixelReadback = true;
        }
        return XR_SUCCESS;
    }
    if (layer->type != XR_TYPE_COMPOSITION_LAYER_PROJECTION)
        return Fail("unexpected_layer_type");
    ++stats.projectionFrames;
    const auto *projection = reinterpret_cast<const XrCompositionLayerProjection *>(layer);
    if (projection->viewCount != 2)
        return Fail("projection_view_count");
    for (unsigned eye = 0; eye < 2; ++eye) {
        const auto &view = projection->views[eye];
        auto *chain = reinterpret_cast<Swapchain *>(view.subImage.swapchain);
        if (!PoseValid(view.pose) || !FovValid(view.fov) || !Live(chain) || chain->acquired ||
            !chain->hasReleased)
            return Fail("projection_pose_or_image");
        const auto &rect = view.subImage.imageRect;
        if (rect.offset.x < 0 || rect.offset.y < 0 || rect.extent.width <= 0 || rect.extent.height <= 0 ||
            unsigned(rect.offset.x + rect.extent.width) > chain->width ||
            unsigned(rect.offset.y + rect.extent.height) > chain->height)
            return Fail("projection_rect");
    }
    const auto &left = projection->views[0];
    const auto &right = projection->views[1];
    const auto dx = right.pose.position.x - left.pose.position.x,
               dy = right.pose.position.y - left.pose.position.y,
               dz = right.pose.position.z - left.pose.position.z;
    if (std::fabs(std::sqrt(dx * dx + dy * dy + dz * dz) - .064f) > .001f ||
        left.subImage.swapchain == right.subImage.swapchain || std::fabs(left.fov.angleLeft + .82f) > .001f ||
        std::fabs(right.fov.angleRight - .82f) > .001f)
        return Fail("projection_eye_pair_or_fov");
    ++stats.validProjectionFrames;
    if (!stats.projectionReadback) {
        stats.bluePixels[0] = stats.bluePixels[1] = stats.orangePixels[0] = stats.orangePixels[1] = 0;
        for (unsigned eye = 0; eye < 2; ++eye)
            ReadPixels(*reinterpret_cast<Swapchain *>(projection->views[eye].subImage.swapchain), eye,
                       projection->views[eye].subImage.imageRect);
        stats.projectionReadback = true;
    }
    return XR_SUCCESS;
}
extern "C" XrResult XRAPI_CALL xrStringToPath(XrInstance, const char *text, XrPath *output) {
    const auto existing = pathIds.find(text);
    if (existing != pathIds.end()) {
        *output = existing->second;
        return XR_SUCCESS;
    }
    *output = pathIds.size() + 1;
    pathIds[text] = *output;
    pathNames[*output] = text;
    return XR_SUCCESS;
}
extern "C" XrResult XRAPI_CALL xrCreateActionSet(XrInstance, const XrActionSetCreateInfo *,
                                                 XrActionSet *output) {
    *output = ActionSet();
    return XR_SUCCESS;
}
extern "C" XrResult XRAPI_CALL xrDestroyActionSet(XrActionSet) {
    for (auto *action : actions)
        delete action;
    actions.clear();
    return XR_SUCCESS;
}
extern "C" XrResult XRAPI_CALL xrCreateAction(XrActionSet, const XrActionCreateInfo *input,
                                              XrAction *output) {
    auto *action = new Action{input->actionName, input->actionType};
    actions.push_back(action);
    *output = reinterpret_cast<XrAction>(action);
    return XR_SUCCESS;
}
extern "C" XrResult XRAPI_CALL
xrSuggestInteractionProfileBindings(XrInstance, const XrInteractionProfileSuggestedBinding *) {
    return XR_SUCCESS;
}
extern "C" XrResult XRAPI_CALL xrAttachSessionActionSets(XrSession, const XrSessionActionSetsAttachInfo *) {
    return XR_SUCCESS;
}
extern "C" XrResult XRAPI_CALL xrSyncActions(XrSession, const XrActionsSyncInfo *) {
    return running ? XR_SUCCESS : XR_SESSION_NOT_FOCUSED;
}
extern "C" XrResult XRAPI_CALL xrGetActionStateBoolean(XrSession, const XrActionStateGetInfo *,
                                                       XrActionStateBoolean *output) {
    output->isActive = XR_TRUE;
    output->currentState = XR_FALSE;
    output->changedSinceLastSync = XR_FALSE;
    output->lastChangeTime = predicted;
    return XR_SUCCESS;
}
extern "C" XrResult XRAPI_CALL xrGetActionStateFloat(XrSession, const XrActionStateGetInfo *input,
                                                     XrActionStateFloat *output) {
    const auto *action = reinterpret_cast<Action *>(input->action);
    output->isActive = XR_TRUE;
    output->currentState = Motion() ? 0 : action->name == "trigger" ? .7f : .3f;
    wchar_t combat[2]{};
    if (Motion() && action->name == "trigger" &&
        GetEnvironmentVariableW(L"FFVR_COMBAT_TEST", combat, 2) == 1 && combat[0] == L'1') {
        const auto seconds = double(predicted % 10000000000LL) / 1000000000.;
        output->currentState = seconds >= 3 && seconds < 6 ? .8f : 0;
    }
    output->changedSinceLastSync = XR_FALSE;
    output->lastChangeTime = predicted;
    return XR_SUCCESS;
}
extern "C" XrResult XRAPI_CALL xrGetActionStateVector2f(XrSession, const XrActionStateGetInfo *input,
                                                        XrActionStateVector2f *output) {
    output->isActive = XR_TRUE;
    output->currentState = {.25f, .75f};
    if (Motion()) {
        const float t = std::fmod(std::max(0.f, MotionTime(predicted)), 10.f);
        const bool right = pathNames[input->subactionPath].find("right") != std::string::npos;
        output->currentState = {0, 0};
        if (right && t >= 2 && t < 2.2f)
            output->currentState.x = .8f;
        else if (right && t >= 6 && t < 6.2f)
            output->currentState.x = -.8f;
        else if (!right && t >= 3.5f && t < 4)
            output->currentState.y = .8f;
    }
    output->changedSinceLastSync = XR_FALSE;
    output->lastChangeTime = predicted;
    return XR_SUCCESS;
}
extern "C" XrResult XRAPI_CALL xrGetActionStatePose(XrSession, const XrActionStateGetInfo *,
                                                    XrActionStatePose *output) {
    output->isActive = XR_TRUE;
    return XR_SUCCESS;
}

extern "C" __declspec(dllexport) XrResult XRAPI_CALL xrGetInstanceProcAddr(XrInstance, const char *name,
                                                                           PFN_xrVoidFunction *output) {
    if (!name || !output)
        return XR_ERROR_VALIDATION_FAILURE;
#define MOCK_FUNCTIONS(X)                                                                                    \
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
#define FIND(function)                                                                                       \
    if (std::strcmp(name, "xr" #function) == 0) {                                                            \
        *output = reinterpret_cast<PFN_xrVoidFunction>(&xr##function);                                       \
        return XR_SUCCESS;                                                                                   \
    }
    MOCK_FUNCTIONS(FIND)
#undef FIND
#undef MOCK_FUNCTIONS
    *output = nullptr;
    return XR_ERROR_FUNCTION_UNSUPPORTED;
}
