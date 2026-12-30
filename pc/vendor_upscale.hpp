#pragma once
#include <windows.h>
#include <d3d12.h>

namespace race {
// Modes match GraphicsOptions.RaceUpscaler. Color and output are linear
// RGBA16_FLOAT, depth is R32_FLOAT (1 - 1/z), motion is RG16_FLOAT in
// render pixels, previous minus current without projection jitter.
struct Size { unsigned width, height; };
struct UpscaleFrame {
    int mode;
    Size input, output;
    ID3D12Device* device;
    ID3D12GraphicsCommandList* list;
    ID3D12Resource *color, *depth, *motion, *result;
    // Position sampled relative to center (negative of raster displacement).
    float jitterX, jitterY, milliseconds, verticalFov;
    bool reset;
};
// Inputs enter and leave in NON_PIXEL_SHADER_RESOURCE. Output enters and
// leaves in UNORDERED_ACCESS. Between frames the bridge owns synchronization.
// Bits 3, 4, 5 correspond to FSR 2, 3, 4. Bit 6 is DLSS Super Resolution.
unsigned amd_modes(ID3D12Device* device);
bool amd_dispatch(const UpscaleFrame& f);
void amd_release();
unsigned nvidia_modes(ID3D12Device* device);
bool nvidia_dispatch(const UpscaleFrame& f);
void nvidia_reset();
void nvidia_release();
}
