// Check actual MetalFX images with known camera and vehicle displacement.
// The reads below are confined to the test, never the game's presentation path.
#import <Foundation/Foundation.h>
#import <QuartzCore/QuartzCore.h>
#import <Metal/Metal.h>
#include "MetalTemporal.hpp"
#include <vector>
#include <cstdio>

#define CHECK(x) do { if (!(x)) { fprintf(stderr,"FAIL line %d: %s\n",__LINE__,#x); return 1; } } while(0)
int main(int argc,char **argv) {
    @autoreleasepool {
        CHECK(argc==2);
        auto device=MTLCreateSystemDefaultDevice();
        CHECK(device);
        if (![MTLFXTemporalScalerDescriptor supportsDevice:device]) {
            puts("SKIP: MetalFX Temporal unavailable on this GPU.");
            return 0;
        }
        NSError *error=nil;
        auto text=[NSString stringWithContentsOfFile:@(argv[1]) encoding:NSUTF8StringEncoding error:&error];
        // A fixed corner with smooth edges lets us measure subpixel motion in
        // both directions after the same viewport transform used by the game.
        text=[text stringByAppendingString:@R"metal(
fragment float4 cornerFS(Screen in [[stage_in]],constant float2 &size [[buffer(0)]]) {
    float2 edge=smoothstep(float2(-2),float2(2),(in.uv-.5f)*size);
    return float4(float3(.1f+.8f*edge.x*edge.y),1);
}
)metal"];
        auto library=[device newLibraryWithSource:text options:nil error:&error];
        if (!library) { NSLog(@"%@",error); return 1; }
        MetalTemporal fx{};
        fx.prepare=[device newComputePipelineStateWithFunction:[library newFunctionWithName:@"prepareTemporal"] error:&error];
        fx.init(device);
        constexpr int W=512,H=320;
        auto queue=[device newCommandQueue];
        CHECK(!fx.configure(device,W,H,W-1,2*H,true));
        CHECK(fx.configure(device,W,H,2*W,2*H,true));
        CHECK(!fx.canGenerate || fx.generator);
        auto desc=[MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatDepth32Float_Stencil8
                                                                     width:W height:H mipmapped:NO];
        desc.storageMode=MTLStorageModePrivate;
        desc.usage=MTLTextureUsageRenderTarget|MTLTextureUsageShaderRead|MTLTextureUsagePixelFormatView;
        auto z=[device newTextureWithDescriptor:desc];
        desc.pixelFormat=MTLPixelFormatRGBA8Unorm;
        desc.storageMode=MTLStorageModeShared;
        desc.usage=MTLTextureUsageShaderRead|MTLTextureUsageRenderTarget;
        auto world=[device newTextureWithDescriptor:desc];
        auto color=[device newTextureWithDescriptor:desc];
        FxCamera camera{};
        camera.axes=matrix_identity_float4x4;
        camera.projection={1,1.6f,0,0};
        camera.generation=1;
        FxScene scene{};
        scene.world=world;
        std::vector<unsigned> pixels(W*H);
        auto sample=[device newBufferWithLength:2048 options:MTLResourceStorageModeShared];
        auto row=[device newBufferWithLength:3*W*16 options:MTLResourceStorageModeShared];
        for (int frame=0;frame<8;++frame) {
            auto commands=[queue commandBuffer];
            auto p=[MTLRenderPassDescriptor renderPassDescriptor];
            p.depthAttachment.texture=p.stencilAttachment.texture=z;
            p.depthAttachment.loadAction=p.stencilAttachment.loadAction=MTLLoadActionClear;
            p.depthAttachment.storeAction=p.stencilAttachment.storeAction=MTLStoreActionStore;
            p.depthAttachment.clearDepth=.875;
            p.stencilAttachment.clearStencil=frame==6 ? 1 : 0;
            [[commands renderCommandEncoderWithDescriptor:p] endEncoding];
            // Move the camera by 1/4 unit. With z=8 the expected motion is +8px.
            camera.x=frame*256;
            if (frame==7) camera.generation++;
            fx.begin(scene,&camera,z);
            scene.captured=true;
            scene.cars[1].add(800,{float(100+frame*3),40});
            scene.cars[1].add(800,{float(180+frame*3),80});
            for (int y=0;y<H;y++) for (int x=0;x<W;x++) {
                int v=(x+frame*8)%90;
                pixels[y*W+x]=v<36 ? 0xffe0e0e0 : 0xff181818;
            }
            auto region=MTLRegionMake2D(0,0,W,H);
            [world replaceRegion:region mipmapLevel:0 withBytes:pixels.data() bytesPerRow:4*W];
            pixels[32*W+32]=0xff0000ff;
            [color replaceRegion:region mipmapLevel:0 withBytes:pixels.data() bytesPerRow:4*W];
            // Ignore slow shader compilation or debugger pauses in this synthetic sequence.
            if (frame) fx.last=CACurrentMediaTime()-1./60;
            int mode=fx.encode(commands,scene,color,z,{0,0},0,120);
            CHECK(mode==(!fx.canGenerate ? 1 : (frame==0 || frame==7) ? 2 : 3));
            auto blit=[commands blitCommandEncoder];
            auto read=[&](id<MTLTexture> tex,int x,int y,int n,id<MTLBuffer> b,int at) {
                [blit copyFromTexture:tex sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(x,y,0)
                  sourceSize:MTLSizeMake(n,1,1) toBuffer:b destinationOffset:at
                  destinationBytesPerRow:n==1 ? 256 : n*8 destinationBytesPerImage:n==1 ? 256 : n*8];
            };
            read(fx.motion,32,32,1,sample,0);
            read(fx.overlay,32,32,1,sample,256);
            read(fx.overlay,31,32,1,sample,512);
            read(fx.depth,32,32,1,sample,768);
            read(fx.linear,32,32,1,sample,1024);
            if (mode==3 && frame==5) {
                read(fx.prior,0,H,2*W,row,0);
                read(fx.midpoint,0,H,2*W,row,16*W);
                read(fx.current,0,H,2*W,row,32*W);
            }
            [blit endEncoding];
            [commands commit];
            [commands waitUntilCompleted];
            if (commands.error) { NSLog(@"%@",commands.error); return 1; }
            auto bytes=(const unsigned char *)sample.contents;
            auto mv=(const __fp16*)bytes;
            float expected=frame==0 || frame==7 ? 0.f : frame==6 ? -3.f : 8.f;
            CHECK(fabsf(mv[0]-expected)<.01f && fabsf(mv[1])<.01f);
            CHECK(bytes[256]==255 && bytes[259]==255 && bytes[515]==0);
            CHECK(fabsf(*(const float*)(bytes+768)-.875f)<.0001f);
            const auto rgb=(const __fp16*)(bytes+1024);
            CHECK(rgb[0]==rgb[1] && rgb[1]==rgb[2]);
            if (mode==3 && frame==5) {
                const auto data=(const __fp16*)row.contents;
                float prevDiff=0,nextDiff=0,peak=0;
                for(int i=0;i<2*W;++i) {
                    float v=data[8*W+i*4];
                    CHECK(std::isfinite(v));
                    peak=fmaxf(peak,v);
                    prevDiff+=fabsf(v-data[4*i]);
                    nextDiff+=fabsf(v-data[16*W+4*i]);
                }
                CHECK(peak>.3f && prevDiff>1 && nextDiff>1);
                printf("PASS: generated image differs from both source frames (%.2f, %.2f).\n",prevDiff,nextDiff);
            }
        }
        CHECK(fx.cuts==2);
        CHECK(fx.configure(device,W,H,3*W/2,3*H/2,false));
        CHECK(!fx.valid && !fx.generator && !fx.generated);
        puts("PASS: Temporal motion, vehicle stencil, depth, HUD exclusion, camera cut and resize.");

        auto pipeline=[MTLRenderPipelineDescriptor new];
        pipeline.vertexFunction=[library newFunctionWithName:@"screenVS"];
        pipeline.fragmentFunction=[library newFunctionWithName:@"cornerFS"];
        pipeline.colorAttachments[0].pixelFormat=color.pixelFormat;
        auto state=[device newRenderPipelineStateWithDescriptor:pipeline error:&error];
        CHECK(state);
        CHECK(fx.configure(device,W,H,2*W,2*H,false));
        auto pass=[MTLRenderPassDescriptor renderPassDescriptor];
        pass.colorAttachments[0].texture=color;
        pass.colorAttachments[0].loadAction=MTLLoadActionClear;
        pass.colorAttachments[0].storeAction=MTLStoreActionStore;
        simd_float2 size={W,H},lo={32,32},hi={0,0},maxOffset={0,0};
        auto tile=[device newBufferWithLength:32*32*8 options:MTLResourceStorageModeShared];
        // Reuse the last frame's constant depth and clear stencil. Warm the
        // temporal history for one Halton cycle, then measure a full cycle.
        for (int frame=0;frame<64;++frame) @autoreleasepool {
            auto commands=[queue commandBuffer];
            fx.begin(scene,&camera,z);
            maxOffset=simd_max(maxOffset,simd_abs(scene.viewportOffset));
            auto hud=scene.viewport(W,H,true);
            CHECK(hud.originX==0 && hud.originY==0);
            auto e=[commands renderCommandEncoderWithDescriptor:pass];
            [e setRenderPipelineState:state];
            [e setViewport:scene.viewport(W,H)];
            [e setFragmentBytes:&size length:sizeof(size) atIndex:0];
            [e drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
            [e endEncoding];
            fx.last=CACurrentMediaTime()-1./120;
            CHECK(fx.encode(commands,scene,color,z,{0,0},3,0)==1);
            auto b=[commands blitCommandEncoder];
            [b copyFromTexture:fx.current sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(W-16,H-16,0)
                 sourceSize:MTLSizeMake(32,32,1) toBuffer:tile destinationOffset:0
                 destinationBytesPerRow:256 destinationBytesPerImage:32*256];
            [b endEncoding];
            [commands commit];
            [commands waitUntilCompleted];
            CHECK(!commands.error);
            if (frame<32) continue;
            // Integrate a row and column across the edges to estimate their
            // positions without rounding to whole output pixels.
            auto data=(const __fp16*)tile.contents;
            for (int axis=0;axis<2;axis++) {
                auto red=[&](int i){ return float(data[4*(axis ? i*32+28 : 28*32+i)]); };
                float range=red(31)-red(0),area=0;
                CHECK(range>.5f);
                for (int i=0;i<32;++i) area+=red(i)-red(0);
                float position=32-area/range;
                CHECK(std::isfinite(position));
                lo[axis]=fminf(lo[axis],position);
                hi[axis]=fmaxf(hi[axis],position);
            }
        }
        CHECK(simd_all(maxOffset>.4f));
        printf("Temporal static edge peak-to-peak: %.3f x %.3f output pixels.\n",hi.x-lo.x,hi.y-lo.y);
        CHECK(simd_all(hi-lo<.5f));
    }
}
