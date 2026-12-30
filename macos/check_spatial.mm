// Verify the actual scaler, including its output alpha, with Metal validation.
// Reads back only a synthetic texture. The game never waits for upscale work.
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#include "MetalSpatial.hpp"
#include <cstdio>
#include <cstdlib>

int main() {
    @autoreleasepool {
        auto device=MTLCreateSystemDefaultDevice();
        if (!device) return 1;
        if (![MTLFXSpatialScalerDescriptor supportsDevice:device]) {
            puts("SKIP: MetalFX Spatial unavailable on this GPU.");
            return 0;
        }
        auto queue=[device newCommandQueue];
        auto d=[MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm
                                                                  width:512 height:320 mipmapped:NO];
        d.storageMode=MTLStorageModePrivate;
        d.usage=MTLTextureUsageShaderRead | MTLTextureUsageRenderTarget | MTLTextureUsageShaderWrite;
        auto source=[device newTextureWithDescriptor:d];
        MetalSpatial fx{};
        auto cb=[queue commandBuffer];
        if (fx.encode(cb,source,1024,640)) return 1;
        fx.supported=true;
        if (fx.encode(cb,source,512,320) || fx.encode(cb,source,256,640) || fx.encode(cb,source,800,310)) return 1;
        auto pass=[MTLRenderPassDescriptor renderPassDescriptor];
        auto color=pass.colorAttachments[0];
        color.texture=source;
        color.loadAction=MTLLoadActionClear;
        color.storeAction=MTLStoreActionStore;
        auto check=[&](NSUInteger width, NSUInteger height, int red) {
            color.clearColor=MTLClearColorMake(red/255.,.5,.75,1);
            [[cb renderCommandEncoderWithDescriptor:pass] endEncoding];
            if (!fx.encode(cb,source,width,height) || fx.output.width!=width || fx.output.height!=height)
                return false;
            auto result=[device newBufferWithLength:256 options:MTLResourceStorageModeShared];
            auto blit=[cb blitCommandEncoder];
            [blit copyFromTexture:fx.output sourceSlice:0 sourceLevel:0
                      sourceOrigin:MTLOriginMake(width/2,height/2,0) sourceSize:MTLSizeMake(1,1,1)
                          toBuffer:result destinationOffset:0 destinationBytesPerRow:256 destinationBytesPerImage:256];
            [blit endEncoding];
            [cb commit];
            [cb waitUntilCompleted];
            if (cb.error) { NSLog(@"%@",cb.error); return false; }
            auto p=(unsigned char*)result.contents;
            if (abs(p[0]-red)>2 || abs(p[1]-128)>2 || abs(p[2]-191)>2 || p[3]!=255) {
                fprintf(stderr,"Unexpected MetalFX sample %d %d %d %d\n",p[0],p[1],p[2],p[3]);
                return false;
            }
            cb=[queue commandBuffer];
            return true;
        };
        if (!check(1024,640,63)) return 1;
        auto first=fx.output;
        if (!check(1024,640,191) || first!=fx.output || !check(912,540,100) || first==fx.output) return 1;
        puts("PASS: MetalFX Spatial color, alpha, reuse, resize and bypass.");
    }
}
