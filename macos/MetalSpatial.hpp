#pragma once
#import <MetalFX/MetalFX.h>

// The input is the display-encoded world before HUD composition. Keep the original
// texture intact for VRAM readback, and let the UI pass handle Display P3.
struct MetalSpatial {
    id<MTLFXSpatialScaler> scaler;
    id<MTLTexture> output;
    NSUInteger inputW=0, inputH=0, outputW=0, outputH=0;
    bool supported=false;
    bool reported=false;

    bool encode(id<MTLCommandBuffer> commands, id<MTLTexture> input, NSUInteger w, NSUInteger h) {
        if (!supported || !commands || !input || w<input.width || h<input.height ||
            (w==input.width && h==input.height)) return false;

        if (inputW!=input.width || inputH!=input.height || outputW!=w || outputH!=h) {
            // Cache a failed size too, so we don't recreate the scaler every frame.
            inputW=input.width;
            inputH=input.height;
            outputW=w;
            outputH=h;
            scaler=nil;
            output=nil;
            reported=false;
            auto d=[MTLFXSpatialScalerDescriptor new];
            d.colorTextureFormat=d.outputTextureFormat=input.pixelFormat;
            d.inputWidth=inputW;
            d.inputHeight=inputH;
            d.outputWidth=w;
            d.outputHeight=h;
            d.colorProcessingMode=MTLFXSpatialScalerColorProcessingModePerceptual;
            auto candidate=[d newSpatialScalerWithDevice:commands.device];
            if (candidate && (input.usage & candidate.colorTextureUsage)==candidate.colorTextureUsage) {
                auto t=[MTLTextureDescriptor texture2DDescriptorWithPixelFormat:d.outputTextureFormat
                                                                          width:w height:h mipmapped:NO];
                t.storageMode=MTLStorageModePrivate;
                t.usage=MTLTextureUsage(candidate.outputTextureUsage | MTLTextureUsageShaderRead);
                output=[commands.device newTextureWithDescriptor:t];
                if (output) scaler=candidate;
            }
            if (!scaler) NSLog(@"[MetalFX] Spatial unavailable at %lux%lu -> %lux%lu, using linear sampling",
                              inputW,inputH,outputW,outputH);
        }
        if (!scaler) return false;
        scaler.colorTexture=input;
        scaler.inputContentWidth=inputW;
        scaler.inputContentHeight=inputH;
        scaler.outputTexture=output;
        [scaler encodeToCommandBuffer:commands];
        // The command buffer now retains this frame. Don't pin the old race
        // texture in the cached scaler after a switch to menus or video.
        scaler.colorTexture=nil;
        return true;
    }
};
