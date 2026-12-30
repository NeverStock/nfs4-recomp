// This software contains source code provided by NVIDIA Corporation.
// NVIDIA Streamline 2.14.16, manually integrated with the offscreen D3D12 bridge.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "vendor_upscale.hpp"
#include <cmath>
#include <cstdio>
#include <cstdint>
#include <string>
#include <sl.h>
#include <sl_dlss.h>

namespace race {
namespace {

const sl::ViewportHandle viewport{0};
struct Streamline {
    HMODULE module{};
    ID3D12Device* device{};
    PFun_slInit* init{};
    PFun_slShutdown* shutdown{};
    PFun_slSetD3DDevice* bind{};
    PFun_slIsFeatureSupported* supported{};
    PFun_slGetFeatureFunction* get{};
    PFun_slGetNewFrameToken* token{};
    PFun_slSetConstants* constants{};
    PFun_slEvaluateFeature* evaluate{};
    PFun_slFreeResources* freeResources{};
    PFun_slDLSSSetOptions* options{};
    PFun_slDLSSGetOptimalSettings* optimal{};
    // sl.common's manual DXGI frame-boundary callbacks from commonEntry.cpp.
    HRESULT (*present)(IDXGISwapChain*, UINT, UINT, bool&){};
    HRESULT (*afterPresent)(UINT){};
    bool initialized{}, configured{}, pending{};

    template<class Fn>
    bool load(Fn*& function, const char* name) {
        function = reinterpret_cast<Fn*>(GetProcAddress(module, name));
        return function != nullptr;
    }
    template<class Fn>
    bool plugin(sl::Feature feature, Fn*& function, const char* name) {
        void* address = nullptr;
        if (get(feature, name, address) != sl::Result::eOk || !address) return false;
        function = reinterpret_cast<Fn*>(address);
        return true;
    }

    // GL presents the image. Advance Streamline's frame bookkeeping and
    // deferred resource collection once the previous list has been submitted.
    void finishFrame() {
        if (!pending) return;
        bool skip = false;
        present(nullptr, 0, 0, skip);
        afterPresent(0);
        pending = false;
    }
} api;

bool check(sl::Result result, const char* call) {
    if (result == sl::Result::eOk) return true;
    std::fprintf(stderr, "[DLSS] %s failed (Streamline %d)\n", call, int(result));
    return false;
}

bool start(ID3D12Device* device) {
    api.module = LoadLibraryExW(L"sl.interposer.dll", nullptr,
        LOAD_LIBRARY_SEARCH_APPLICATION_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!api.module ||
        !api.load(api.init, "slInit") ||
        !api.load(api.shutdown, "slShutdown") ||
        !api.load(api.bind, "slSetD3DDevice") ||
        !api.load(api.supported, "slIsFeatureSupported") ||
        !api.load(api.get, "slGetFeatureFunction") ||
        !api.load(api.token, "slGetNewFrameToken") ||
        !api.load(api.constants, "slSetConstants") ||
        !api.load(api.evaluate, "slEvaluateFeature") ||
        !api.load(api.freeResources, "slFreeResources")) {
        std::fprintf(stderr, "[DLSS] Streamline unavailable (Windows error %lu)\n", GetLastError());
        return false;
    }

    sl::Preferences preferences{};
    preferences.flags = sl::PreferenceFlags::eUseManualHooking |
                        sl::PreferenceFlags::eDisableCLStateTracking |
                        sl::PreferenceFlags::eUseFrameBasedResourceTagging;
    preferences.engine = sl::EngineType::eCustom;
    preferences.engineVersion = "1.0";
    preferences.projectId = "a6e9f222-7b4c-49e5-afdb-ed6b5459d663";
    preferences.renderAPI = sl::RenderAPI::eD3D12;
    preferences.featuresToLoad = &sl::kFeatureDLSS;
    preferences.numFeaturesToLoad = 1;
    if (!check(api.init(preferences, sl::kSDKVersion), "slInit")) return false;
    api.initialized = true;

    LUID luid = device->GetAdapterLuid();
    sl::AdapterInfo adapter{};
    adapter.deviceLUID = reinterpret_cast<uint8_t*>(&luid);
    adapter.deviceLUIDSizeInBytes = sizeof(luid);
    if (!check(api.supported(sl::kFeatureDLSS, adapter), "slIsFeatureSupported") ||
        !check(api.bind(device), "slSetD3DDevice")) return false;
    if (!api.plugin(sl::kFeatureDLSS, api.options, "slDLSSSetOptions") ||
        !api.plugin(sl::kFeatureDLSS, api.optimal, "slDLSSGetOptimalSettings") ||
        !api.plugin(sl::kFeatureCommon, api.present, "slHookPresent") ||
        !api.plugin(sl::kFeatureCommon, api.afterPresent, "slHookAfterPresent")) {
        std::fprintf(stderr, "[DLSS] Required Streamline plug-in entry point missing\n");
        return false;
    }
    api.device = device;
    return true;
}

bool configure(const UpscaleFrame& f) {
    sl::DLSSOptions options{};
    options.outputWidth = f.output.width;
    options.outputHeight = f.output.height;
    options.colorBuffersHDR = sl::Boolean::eTrue;
    options.useAutoExposure = sl::Boolean::eTrue;

    // Match arbitrary render scales to the nearest driver-supported preset.
    double best = HUGE_VAL;
    auto selected = sl::DLSSMode::eOff;
    for (auto mode : {sl::DLSSMode::eDLAA, sl::DLSSMode::eMaxQuality, sl::DLSSMode::eBalanced,
                      sl::DLSSMode::eMaxPerformance, sl::DLSSMode::eUltraPerformance}) {
        options.mode = mode;
        sl::DLSSOptimalSettings sizes{};
        if (api.optimal(options, sizes) != sl::Result::eOk || !sizes.optimalRenderWidth ||
            !sizes.optimalRenderHeight || f.input.width < sizes.renderWidthMin ||
            f.input.width > sizes.renderWidthMax || f.input.height < sizes.renderHeightMin ||
            f.input.height > sizes.renderHeightMax) continue;
        double distance = std::abs(double(f.input.width) - sizes.optimalRenderWidth) +
                          std::abs(double(f.input.height) - sizes.optimalRenderHeight);
        if (distance < best) {
            best = distance;
            selected = mode;
        }
    }
    if (selected == sl::DLSSMode::eOff) {
        std::fprintf(stderr, "[DLSS] Unsupported render size %ux%u -> %ux%u\n",
            f.input.width, f.input.height, f.output.width, f.output.height);
        return false;
    }
    options.mode = selected;
    return check(api.options(viewport, options), "slDLSSSetOptions");
}

sl::Constants camera(const UpscaleFrame& f) {
    sl::Constants c{};
    c.cameraAspectRatio = float(f.output.width) / f.output.height;
    c.cameraFOV = f.verticalFov;
    c.cameraNear = 1.f;
    c.cameraFar = 1.e8f;
    c.cameraPos = {0,0,0};
    c.cameraRight = {1,0,0};
    c.cameraUp = {0,1,0};
    c.cameraFwd = {0,0,1};
    c.cameraPinholeOffset = {0,0};
    // Row-vector D3D projection and inverse for depth = 1 - 1/z.
    const float y = std::tan(.5f * c.cameraFOV), x = y * c.cameraAspectRatio;
    c.cameraViewToClip = {{{1/x,0,0,0}, {0,1/y,0,0}, {0,0,1,1}, {0,0,-1,0}}};
    c.clipToCameraView = {{{x,0,0,0}, {0,y,0,0}, {0,0,0,-1}, {0,0,1,1}}};
    // Both object and camera motion are already in the per-pixel vectors.
    c.clipToPrevClip = c.prevClipToClip = c.clipToLensClip =
        {{{1,0,0,0}, {0,1,0,0}, {0,0,1,0}, {0,0,0,1}}};
    c.depthInverted = sl::Boolean::eFalse;
    c.cameraMotionIncluded = sl::Boolean::eTrue;
    c.motionVectors3D = sl::Boolean::eFalse;
    c.mvecScale = {1.f / f.input.width, 1.f / f.input.height};
    // Streamline consumes the projection displacement in input pixels,
    // i.e. the opposite of the sample offset carried by UpscaleFrame.
    c.jitterOffset = {-f.jitterX, -f.jitterY};
    c.reset = f.reset ? sl::Boolean::eTrue : sl::Boolean::eFalse;
    return c;
}
} // namespace

unsigned nvidia_modes(ID3D12Device* device) {
    if (device && (api.device == device || (!api.module && start(device)))) return 1u << 6;
    nvidia_release();
    return 0;
}

bool nvidia_dispatch(const UpscaleFrame& f) {
    if (!api.device || api.device != f.device || f.mode != 6) return false;
    api.finishFrame();
    if (!api.configured) {
        if (!configure(f)) return false;
        api.configured = true;
    }
    sl::FrameToken* frame = nullptr;
    if (!check(api.token(frame, nullptr), "slGetNewFrameToken") || !frame ||
        !check(api.constants(camera(f), *frame, viewport), "slSetConstants")) return false;

    constexpr auto tex = sl::ResourceType::eTex2d;
    constexpr auto read = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
    constexpr auto lifetime = sl::ResourceLifecycle::eValidUntilEvaluate;
    sl::Resource color{tex, f.color, read}, depth{tex, f.depth, read}, motion{tex, f.motion, read};
    sl::Resource output{tex, f.result, D3D12_RESOURCE_STATE_UNORDERED_ACCESS};
    sl::Extent src{0,0,f.input.width,f.input.height}, dst{0,0,f.output.width,f.output.height};
    sl::ResourceTag in{&color, sl::kBufferTypeScalingInputColor, lifetime, &src};
    sl::ResourceTag z{&depth, sl::kBufferTypeDepth, lifetime, &src};
    sl::ResourceTag mv{&motion, sl::kBufferTypeMotionVectors, lifetime, &src};
    sl::ResourceTag out{&output, sl::kBufferTypeScalingOutputColor, lifetime, &dst};
    const sl::BaseStructure* tags[] = {&viewport, &in, &z, &mv, &out};
    api.pending = true;
    return check(api.evaluate(sl::kFeatureDLSS, *frame, tags, 5, f.list), "slEvaluateFeature");
}

void nvidia_reset() {
    api.finishFrame();
    if (api.configured) api.freeResources(sl::kFeatureDLSS, viewport);
    api.configured = false;
}

void nvidia_release() {
    nvidia_reset();
    if (api.initialized) api.shutdown();
    if (api.module) FreeLibrary(api.module);
    api = {};
}
} // namespace race
