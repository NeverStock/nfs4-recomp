#include "vendor_upscale.hpp"
#include <cfloat>
#include <cstdio>
#include <vector>

#ifndef _WINDOWS
#define _WINDOWS
#endif
#include <api/include/ffx_api_loader.h>
#include <api/include/dx12/ffx_api_dx12.h>
#include <upscalers/include/ffx_upscale.h>

namespace race {
namespace {
// Keep the loader resident, but release the effect's GPU resources whenever the
// bridge drains its queue for a size, device or upscaler change.
ffxFunctions api{};
ID3D12Device* queriedDevice = nullptr;
uint64_t versions[3]{};
unsigned supported = 0;

struct Effect {
    ffxContext context{};
    ffxOverrideVersion overrideVersion{};
    ffxCreateContextDescUpscaleVersion headerVersion{};
    ffxCreateBackendDX12Desc backend{};
    ffxCreateContextDescUpscale desc{};
} effect;

bool loadApi() {
    HMODULE loader = LoadLibraryExW(L"amd_fidelityfx_loader_dx12.dll", nullptr,
        LOAD_LIBRARY_SEARCH_APPLICATION_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!loader) {
        std::fprintf(stderr, "[FSR] Loader unavailable (Windows error %lu)\n", GetLastError());
        return false;
    }
    ffxLoadFunctions(&api, loader);
    if (api.Query && api.CreateContext && api.DestroyContext && api.Dispatch) return true;
    std::fprintf(stderr, "[FSR] Incompatible loader\n");
    FreeLibrary(loader);
    return false;
}

bool create(const UpscaleFrame& f, uint64_t id) {
    effect.overrideVersion = {{FFX_API_DESC_TYPE_OVERRIDE_VERSION, nullptr}, id};
    effect.headerVersion = {{FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE_VERSION,
                             &effect.overrideVersion.header}, FFX_UPSCALER_VERSION};
    effect.backend = {{FFX_API_CREATE_CONTEXT_DESC_TYPE_BACKEND_DX12,
                       &effect.headerVersion.header}, f.device};
    effect.desc = {{FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE, &effect.backend.header},
                   FFX_UPSCALE_ENABLE_DEPTH_INFINITE,
                   {f.input.width, f.input.height}, {f.output.width, f.output.height}, nullptr};
    auto rc = api.CreateContext(&effect.context, &effect.desc.header, nullptr);
    if (rc != FFX_API_RETURN_OK) {
        std::fprintf(stderr, "[FSR] FSR %d creation failed (%u)\n", f.mode - 1, rc);
        effect = {};
        return false;
    }
    ffxQueryGetProviderVersion actual{};
    actual.header.type = FFX_API_QUERY_DESC_TYPE_GET_PROVIDER_VERSION;
    rc = api.Query(&effect.context, &actual.header);
    if (rc != FFX_API_RETURN_OK || actual.versionId != id) {
        std::fprintf(stderr, "[FSR] Could not verify selected FSR %d provider (%u)\n", f.mode - 1, rc);
        amd_release();
        return false;
    }
    std::fprintf(stderr, "[FSR] Active %s, %ux%u -> %ux%u\n",
        actual.versionName ? actual.versionName : "provider", f.input.width, f.input.height,
        f.output.width, f.output.height);
    return true;
}
} // namespace

unsigned amd_modes(ID3D12Device* device) {
    if (!device) return 0;
    static const bool loaded = loadApi();
    if (!loaded) return 0;
    if (queriedDevice == device) return supported;
    if (effect.context) return 0; // Switching devices requires a drained queue.
    queriedDevice = device;
    supported = 0;
    for (auto& id : versions) id = 0;

    uint64_t count = 0;
    ffxQueryDescGetVersions query{{FFX_API_QUERY_DESC_TYPE_GET_VERSIONS, nullptr},
        FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE, device, &count, nullptr, nullptr};
    auto rc = api.Query(nullptr, &query.header);
    if (rc != FFX_API_RETURN_OK || !count) {
        std::fprintf(stderr, "[FSR] No upscaling providers (%u)\n", rc);
        return 0;
    }
    std::vector<uint64_t> ids(count);
    std::vector<const char*> names(count);
    query.versionIds = ids.data();
    query.versionNames = names.data();
    rc = api.Query(nullptr, &query.header);
    if (rc != FFX_API_RETURN_OK || count > ids.size()) {
        std::fprintf(stderr, "[FSR] Provider enumeration failed (%u)\n", rc);
        return 0;
    }
    // SDK 2.4 packs the effect version in the low 31 bits and reserves bit 31
    // for driver-provided implementations. Pass the full ID back unchanged.
    constexpr uint64_t mask = 0x7fffffffu;
    for (size_t i = 0; i < count; ++i) {
        const unsigned major = unsigned((ids[i] & mask) >> 22);
        if (major < 2 || major > 4) continue;
        auto& selected = versions[major - 2];
        if ((ids[i] & mask) > (selected & mask)) selected = ids[i];
        supported |= 1u << (major + 1);
        std::fprintf(stderr, "[FSR] Available %s\n", names[i] ? names[i] : "provider");
    }
    return supported;
}

bool amd_dispatch(const UpscaleFrame& f) {
    if (f.mode < 3 || f.mode > 5 || !(amd_modes(f.device) & (1u << f.mode))) return false;
    const uint64_t id = versions[f.mode - 3];
    const bool first = !effect.context;
    if (first) {
        if (!create(f, id)) return false;
    } else if (id != effect.overrideVersion.versionId ||
               effect.desc.maxRenderSize.width != f.input.width ||
               effect.desc.maxRenderSize.height != f.input.height ||
               effect.desc.maxUpscaleSize.width != f.output.width ||
               effect.desc.maxUpscaleSize.height != f.output.height) {
        return false; // Never free resources from an in-flight command list.
    }

    ffxDispatchDescUpscale pass{};
    pass.header.type = FFX_API_DISPATCH_DESC_TYPE_UPSCALE;
    pass.commandList = f.list;
    pass.color = ffxApiGetResourceDX12(f.color);
    pass.depth = ffxApiGetResourceDX12(f.depth);
    pass.motionVectors = ffxApiGetResourceDX12(f.motion);
    pass.output = ffxApiGetResourceDX12(f.result, FFX_API_RESOURCE_STATE_UNORDERED_ACCESS);
    // FSR expects the displacement of the raster, opposite the sample offset.
    pass.jitterOffset = {-f.jitterX, -f.jitterY};
    pass.motionVectorScale = {1.f, 1.f};
    pass.renderSize = effect.desc.maxRenderSize;
    pass.upscaleSize = effect.desc.maxUpscaleSize;
    pass.frameTimeDelta = f.milliseconds;
    pass.preExposure = 1.f;
    pass.reset = first || f.reset;
    pass.cameraNear = 1.f;
    pass.cameraFar = FLT_MAX;
    pass.cameraFovAngleVertical = f.verticalFov;
    // Mesh positions are world coordinates in 16.16 divided by 1024.
    pass.viewSpaceToMetersFactor = 1024.f / 65536.f;
    const auto rc = api.Dispatch(&effect.context, &pass.header);
    if (rc != FFX_API_RETURN_OK)
        std::fprintf(stderr, "[FSR] FSR %d dispatch failed (%u)\n", f.mode - 1, rc);
    return rc == FFX_API_RETURN_OK;
}

void amd_release() {
    if (effect.context) api.DestroyContext(&effect.context, nullptr);
    effect = {};
    queriedDevice = nullptr;
}
} // namespace race
