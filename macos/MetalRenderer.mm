#import <AppKit/AppKit.h>
#import <Metal/Metal.h>
#import <QuartzCore/CAMetalLayer.h>
#include <algorithm>
#include <memory>
#include <mutex>
#include <cstdio>
#include <cstdlib>
#include <dlfcn.h>
#include <unordered_map>
#include <simd/simd.h>

#define EXPORT extern "C" __attribute__((visibility("default")))

#include "MetalDisplay.inc"
#include "MetalPass.hpp"
#include "MetalSpatial.hpp"
#include "MetalTemporal.hpp"

namespace {
using Texture = id<MTLTexture>;
using Buffer = id<MTLBuffer>;
using Render = id<MTLRenderCommandEncoder>;
using Compute = id<MTLComputePipelineState>;
using Pipeline = id<MTLRenderPipelineState>;
constexpr auto outputFormat = MTLPixelFormatRGBA16Float;
constexpr auto colorFormat = MTLPixelFormatRGBA8Unorm;
constexpr auto zFormat = MTLPixelFormatDepth32Float_Stencil8;
enum Test { None, Write, Read, Mark, Equal, Different, Ground, Reset, Tests };
enum Shader { Fill, ClearZ, Display, Primitive, MarkOwner, Mesh, UI, Hud, Shaders };
struct Resource {
    Texture tex, depth;
    std::unique_ptr<FxScene> scene;
    Buffer buffer;
    void overwrite() {
        if (scene && (!scene->recording || scene->captured)) scene->invalidate();
    }
};

// At unlocked rates above refresh, waiting for a drawable can consume
// several simulation poses. Keep just the newest fully composited surface.
// Both the render and the exact RGBA16Float copy use the same ordered queue.
// The worker owns no renderer pointers and can finish after a resize or quit.
struct LatestFrame {
    std::mutex lock;
    Texture pending=nil;
    bool acquiring=false;
    double submitted=0;
};

static void submitOutput(const std::shared_ptr<LatestFrame> &slot, CAMetalLayer *layer,
                         id<MTLCommandQueue> queue, id<MTLCommandBuffer> render,
                         Texture image, bool trace) {
    // Serialize the two commits, never the wait for a drawable. The same
    // texture can be overwritten only before or after a complete copy.
    auto state=slot;
    std::lock_guard guard(state->lock);
    [render commit];
    if (trace) {
        state->submitted=CACurrentMediaTime();
        std::fprintf(stderr,"[Metal render] %.6f\n",state->submitted);
    }
    state->pending=image;
    if (state->acquiring) return;
    state->acquiring=true;
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INTERACTIVE,0), ^{
        @autoreleasepool {
            auto drawable=[layer nextDrawable];
            std::lock_guard locked(state->lock);
            auto source=state->pending;
            state->pending=nil;
            state->acquiring=false;
            if (!source || !drawable || source.width!=drawable.texture.width ||
                source.height!=drawable.texture.height) return;
            auto copy=[queue commandBuffer];
            auto blit=[copy blitCommandEncoder];
            [blit copyFromTexture:source toTexture:drawable.texture];
            [blit endEncoding];
            double submitted=state->submitted;
            if (submitted) [drawable addPresentedHandler:^(id<MTLDrawable> d) {
                std::fprintf(stderr,"[Metal timing] %.6f %.6f\n",submitted,d.presentedTime);
            }];
            [copy addCompletedHandler:^(id<MTLCommandBuffer> cb) {
                if (cb.error) NSLog(@"[Metal] output copy failed: %@",cb.error);
            }];
            [copy presentDrawable:drawable];
            [copy commit];
        }
    });
}

struct Renderer {
    std::shared_ptr<LatestFrame> latest;
    Texture output;
    bool outputPending=false;
    void retireOutput() {
        if (!latest) return;
        {
            std::lock_guard guard(latest->lock);
            latest->pending=nil;
        }
        latest.reset();
        output=nil;
        layer.framebufferOnly=YES;
    }
    id<MTLDevice> device;
    id<MTLCommandQueue> queue;
    id<MTLCommandBuffer> commands;
    id<MTLCommandBuffer> probeCommands;
    Buffer probeWords;
    CAMetalLayer *layer;
    id<CAMetalDrawable> drawable;
    Render encoder;
    // State belongs to one render pass. Uploads can split even a single view.
    Shader activeShader=Shaders;
    Test activeTest=Tests;
    int activeRef=0;
    MTLCullMode activeCull=MTLCullModeNone;
    MTLWinding activeWinding=MTLWindingClockwise;
    bool windingSet=false;
    Texture active, activeHud, fallback, scratch, displayHud, sceneAa;
    simd_float4 hudRegion{};
    MetalSpatial spatial;
    unsigned spatialKey;
    MetalTemporal temporal;
    unsigned displaySource,displayKey,hudKey,temporalKey;
    int displayMode;
    int tracedSceneAA=0;
    simd_uint2 displayOrigin;
    Compute readWords, writeWords, resolve;
    Pipeline pipelines[Shaders][2];
    id<MTLDepthStencilState> tests[Tests];
    std::unordered_map<unsigned, Resource> resources;
    unsigned next = 1;
    int scale;
    bool hasDepth, reverse, tracePresents;
    unsigned sceneKey;
    MTLScissorRect view;
    Buffer lights, uiIndices, uiVertices;
    size_t indexOffset, vertexOffset;
    Buffer arena;
    size_t used;

    void overwrite(unsigned key) {
        auto it=resources.find(key);
        if (it!=resources.end()) it->second.overwrite();
    }
    Texture texture(unsigned key) {
        auto it = resources.find(key);
        return it == resources.end() ? fallback : it->second.tex;
    }
    id<MTLCommandBuffer> batch() {
        if (!commands) commands = [queue commandBuffer];
        return commands;
    }
    void end() {
        [encoder endEncoding];
        encoder = nil;
        active = activeHud = nil;
    }
    void commit(bool wait = false) {
        end();
        if (!commands) return;
        [commands addCompletedHandler:^(id<MTLCommandBuffer> cb) {
            if (cb.error) NSLog(@"[Metal] command buffer failed: %@",cb.error);
        }];
        // A visibility readback can submit the UI before metal_present.
        // Publish it exactly once, with the command buffer that wrote it.
        if (outputPending) {
            outputPending=false;
            submitOutput(latest,layer,queue,commands,output,tracePresents);
        } else [commands commit];
        if (wait) [commands waitUntilCompleted];
        commands = nil;
        arena = nil;
        used = 0;
    }
    Buffer stream(const void *data, size_t bytes, size_t &offset) {
        if (!arena || used+bytes > arena.length) {
            arena = [device newBufferWithLength:std::max<size_t>(1<<20,bytes)
                                         options:MTLResourceStorageModeShared];
            used = 0;
        }
        offset = used;
        if (data) memcpy((char*)arena.contents+offset,data,bytes);
        used += (bytes+255)&~size_t(255);
        return arena;
    }
    Texture make(int w,int h,int layers=1,bool depth=false) {
        auto d=[MTLTextureDescriptor texture2DDescriptorWithPixelFormat:depth ? zFormat : colorFormat
                                                                 width:w height:h mipmapped:NO];
        d.storageMode=MTLStorageModePrivate;
        d.usage=depth ? MTLTextureUsage(MTLTextureUsageRenderTarget|MTLTextureUsageShaderRead|
                                            MTLTextureUsagePixelFormatView) :
            MTLTextureUsage(MTLTextureUsageRenderTarget|MTLTextureUsageShaderRead|MTLTextureUsageShaderWrite);
        if (layers>1) { d.textureType=MTLTextureType2DArray; d.arrayLength=layers; }
        return [device newTextureWithDescriptor:d];
    }
    void target(Texture color, Texture depth=nil, bool clear=false, MTLClearColor value={},
                Texture hud=nil, bool clearHud=false) {
        if (encoder && active==color && activeHud==hud && hasDepth==(depth!=nil) && !clear && !clearHud) return;
        end();
        auto pass=[MTLRenderPassDescriptor renderPassDescriptor];
        auto a=pass.colorAttachments[0];
        a.texture=color;
        a.loadAction=clear ? MTLLoadActionClear : MTLLoadActionLoad;
        a.storeAction=MTLStoreActionStore;
        a.clearColor=value;
        if (hud) {
            auto second=pass.colorAttachments[1];
            second.texture=hud;
            second.loadAction=clearHud ? MTLLoadActionClear : MTLLoadActionLoad;
            second.clearColor=MTLClearColorMake(0,0,0,0);
            second.storeAction=MTLStoreActionStore;
        }
        activeHud=hud;
        hasDepth=depth!=nil;
        if (depth) {
            pass.depthAttachment.texture=depth;
            pass.stencilAttachment.texture=depth;
            pass.depthAttachment.loadAction=pass.stencilAttachment.loadAction=MTLLoadActionLoad;
            pass.depthAttachment.storeAction=pass.stencilAttachment.storeAction=MTLStoreActionStore;
        }
        encoder=[batch() renderCommandEncoderWithDescriptor:pass];
        activeShader=Shaders;
        activeTest=Tests;
        windingSet=false;
        active=color;
    }
    void select(Shader shader,Test test=None,int ref=0,MTLCullMode cull=MTLCullModeNone) {
        const bool first=activeShader==Shaders;
        if (activeShader!=shader) [encoder setRenderPipelineState:pipelines[shader][hasDepth]];
        if (activeTest!=test) [encoder setDepthStencilState:tests[test]];
        if (first || activeRef!=ref) [encoder setStencilReferenceValue:ref];
        if (first || activeCull!=cull) [encoder setCullMode:cull];
        activeShader=shader;
        activeTest=test;
        activeRef=ref;
        activeCull=cull;
    }
    void meshWinding() {
        const auto winding=reverse ? MTLWindingCounterClockwise : MTLWindingClockwise;
        if (!windingSet || activeWinding!=winding) [encoder setFrontFacingWinding:winding];
        activeWinding=winding;
        windingSet=true;
    }
    void sceneTarget(unsigned key, bool depth) {
        auto &r=resources.at(key);
        if (depth && !r.depth) r.depth=make((int)r.tex.width,(int)r.tex.height,1,true);
        target(r.tex,r.depth);
    }
    void resetDepth(MTLScissorRect rect) {
        [encoder setScissorRect:rect];
        select(ClearZ,Reset);
        simd_float4 zero={};
        [encoder setFragmentBytes:&zero length:sizeof(zero) atIndex:0];
        [encoder drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
    }
    MTLScissorRect rect(int x,int y,int w,int h) const {
        return {NSUInteger(x*scale),NSUInteger(y*scale),NSUInteger(w*scale),NSUInteger(h*scale)};
    }
    void dispatch(id<MTLComputeCommandEncoder> compute,Compute pipeline,int w,int h) {
        [compute setComputePipelineState:pipeline];
        [compute dispatchThreads:MTLSizeMake(w,h,1) threadsPerThreadgroup:MTLSizeMake(8,8,1)];
        [compute endEncoding];
    }
    Texture temporary(Texture t) {
        if (!scratch || scratch.width<t.width || scratch.height<t.height)
            scratch=make((int)t.width,(int)t.height);
        return scratch;
    }
    bool initialize(NSWindow *window,int factor);
};

Renderer *gpu;
struct Region { int x,y,w,h,scale,mode,keepMask=0,pad=0; };
// Layout shared with the sequential C# structs and the Metal vertex functions.
struct PrimVertex {
    float xy[2], color[3], clut, page, uv[2], w, bounds[4], inverseZ, clip, layer;
};
struct PrimParams {
    float bias[2], scale[2], inset[4], replacement[4];
    int window[4], factor, depth, blend, filter, setMask, checkMask, rgb;
    float previous;
};
static_assert(sizeof(PrimVertex)==68 && sizeof(PrimParams)==96);
struct MeshParams {
    float basis[16],fit[2],shift[2],nearZ,scale;
    int lit,blend;
    float cutoff;
};

static_assert(sizeof(MeshParams)==100);

bool Renderer::initialize(NSWindow *window,int factor) {
    device=MTLCreateSystemDefaultDevice();
    if (!device || !window || ![device supportsFamily:MTLGPUFamilyApple1]) {
        NSLog(@"[Metal] An Apple GPU and a Cocoa window are required");
        return false;
    }
    scale=factor;
    spatial.supported=[MTLFXSpatialScalerDescriptor supportsDevice:device];
    queue=[device newCommandQueueWithMaxCommandBufferCount:3];
    Dl_info info{};
    if (!dladdr((const void*)&gpu,&info)) return false;
    auto path=[[@(info.dli_fname) stringByDeletingLastPathComponent] stringByAppendingPathComponent:@"../Resources/Nfs4.metal"];
    NSError *error=nil;
    auto text=[NSString stringWithContentsOfFile:path encoding:NSUTF8StringEncoding error:&error];
    auto library=text ? [device newLibraryWithSource:text options:nil error:&error] : nil;
    if (!library) { NSLog(@"[Metal] %@",error); return false; }
    auto kernel=[&](NSString *name) {
        return [device newComputePipelineStateWithFunction:[library newFunctionWithName:name] error:&error];
    };
    temporal.prepare=kernel(@"prepareTemporal");
    if (!temporal.prepare) NSLog(@"[MetalFX] Temporal inputs unavailable: %@",error);
    temporal.init(device);
    readWords=kernel(@"readWords");
    writeWords=kernel(@"writeWords");
    resolve=kernel(@"resolvePage");
    if (!readWords || !writeWords || !resolve) { NSLog(@"[Metal] %@",error); return false; }
    NSString *vs[]={@"screenVS",@"screenVS",@"screenVS",@"primVS",@"primVS",@"meshVS",@"uiVS",@"primVS"};
    NSString *fs[]={@"fillFS",@"fillFS",@"displayFS",@"primFS",@"primFS",@"meshFS",@"uiFS",@"hudFS"};
    for (int shader=0;shader<Shaders;++shader) for (int z=0;z<2;++z) {
        if (z && (shader==UI || shader==Display)) continue;
        if (!z && (shader==ClearZ || shader==Mesh || shader==MarkOwner)) continue;
        auto d=[MTLRenderPipelineDescriptor new];
        d.label=fs[shader];
        d.vertexFunction=[library newFunctionWithName:vs[shader]];
        d.fragmentFunction=[library newFunctionWithName:fs[shader]];
        auto a=d.colorAttachments[0];
        a.pixelFormat=shader==UI ? outputFormat : colorFormat;
        if (z) d.depthAttachmentPixelFormat=d.stencilAttachmentPixelFormat=zFormat;
        if (shader==ClearZ || shader==MarkOwner) a.writeMask=MTLColorWriteMaskNone;
        if (shader==Hud) {
            // Keep the normal color/mask attachment for readbacks. The
            // second attachment stores a signed source term and coverage.
            auto hud=d.colorAttachments[1];
            hud.pixelFormat=MTLPixelFormatRGBA16Float;
            hud.blendingEnabled=YES;
            hud.sourceRGBBlendFactor=hud.sourceAlphaBlendFactor=MTLBlendFactorOne;
            hud.destinationRGBBlendFactor=hud.destinationAlphaBlendFactor=MTLBlendFactorOneMinusSourceAlpha;
        }
        if (shader==UI) {
            a.blendingEnabled=YES;
            a.sourceRGBBlendFactor=MTLBlendFactorSourceAlpha;
            a.sourceAlphaBlendFactor=MTLBlendFactorOne;
            a.destinationRGBBlendFactor=a.destinationAlphaBlendFactor=MTLBlendFactorOneMinusSourceAlpha;
        }
        pipelines[shader][z]=[device newRenderPipelineStateWithDescriptor:d error:&error];
        if (!pipelines[shader][z]) { NSLog(@"[Metal] %@",error); return false; }
    }
    for (int i=0;i<Tests;++i) {
        auto d=[MTLDepthStencilDescriptor new];
        d.depthCompareFunction=i==None || i==Reset ? MTLCompareFunctionAlways : MTLCompareFunctionLessEqual;
        d.depthWriteEnabled=i==Write || i==Reset || i==Mark;
        if (i!=None && i!=Read) {
            auto stencil=[MTLStencilDescriptor new];
            stencil.stencilCompareFunction=i==Different ? MTLCompareFunctionNotEqual :
                (i==Equal || i==Ground) ? MTLCompareFunctionEqual : MTLCompareFunctionAlways;
            if (d.depthWriteEnabled) stencil.depthStencilPassOperation=MTLStencilOperationReplace;
            d.frontFaceStencil=d.backFaceStencil=stencil;
        }
        tests[i]=[device newDepthStencilStateWithDescriptor:d];
    }
    fallback=make(1,1);
    layer=[CAMetalLayer layer];
    layer.device=device;
    // The game stores display-encoded RGB. Only the final pass converts it
    // to linear P3. Keep the original VRAM, material and mask data intact.
    layer.pixelFormat=outputFormat;
    auto space=CGColorSpaceCreateWithName(kCGColorSpaceLinearDisplayP3);
    if (!space) return false;
    layer.colorspace=space;
    CGColorSpaceRelease(space);
    layer.wantsExtendedDynamicRangeContent=NO;
    desktop.window=window;
    // Keep Core Animation composition on ProMotion. Advertising an opaque
    // layer produced bursts of 16.7 ms drawable waits at 120 Hz. The UI
    // still clears alpha to 1 and preserves it with source-over blending.
    layer.opaque=NO;
    const char *timing=std::getenv("NFS4_METAL_TIMING");
    tracePresents=timing && timing[0]=='1';
    layer.contentsScale=window.backingScaleFactor;
    window.contentView.wantsLayer=YES;
    window.contentView.layer=layer;
    NSLog(@"[Metal] %@, render scale %dx",device.name,scale);
    return true;
}

void blit(Texture src,Texture dst,int x,int y,int dx,int dy,int w,int h) {
    gpu->end();
    auto b=[gpu->batch() blitCommandEncoder];
    int scale=gpu->scale;
    auto from=MTLOriginMake(x*scale,y*scale,0), to=MTLOriginMake(dx*scale,dy*scale,0);
    auto size=MTLSizeMake(w*scale,h*scale,1);
    if (src==dst) {
        auto tmp=gpu->temporary(src);
        [b copyFromTexture:src sourceSlice:0 sourceLevel:0 sourceOrigin:from sourceSize:size
                 toTexture:tmp destinationSlice:0 destinationLevel:0 destinationOrigin:MTLOriginMake(0,0,0)];
        src=tmp;
        from=MTLOriginMake(0,0,0);
    }
    [b copyFromTexture:src sourceSlice:0 sourceLevel:0 sourceOrigin:from sourceSize:size
             toTexture:dst destinationSlice:0 destinationLevel:0 destinationOrigin:to];
    [b endEncoding];
}
} // namespace

// The game restores its window and display settings from interface.ini.
// Do not ask AppKit to restore stale windows (including after a test run).
EXPORT void metal_prepare_app() {
    @autoreleasepool {
        auto defaults=[NSUserDefaults standardUserDefaults];
        NSMutableDictionary *args=[[defaults volatileDomainForName:NSArgumentDomain] mutableCopy];
        args[@"ApplePersistenceIgnoreState"]=@YES;
        [defaults setVolatileDomain:args forName:NSArgumentDomain];
    }
}
EXPORT int metal_init(void *window,int scale) {
    @autoreleasepool {
        gpu=new Renderer{};
        if (gpu->initialize((__bridge NSWindow*)window,scale)) return 1;
        delete gpu;
        gpu=nullptr;
        return 0;
    }
}
EXPORT void metal_vsync(int on) { gpu->layer.displaySyncEnabled=on!=0; }
EXPORT int metal_fx_capabilities() {
    if (!gpu) return 0;
    return gpu->temporal.canGenerate ? 3 : gpu->temporal.supported ? 2 : gpu->spatial.supported ? 1 : 0;
}
EXPORT void metal_shutdown() {
    if (!gpu) return;
    gpu->commit(true);
    gpu->retireOutput();
    [gpu->probeCommands waitUntilCompleted];
    // GLFW is closing this window. Restore the app's menu and Dock policy
    // without modifying a window that AppKit may have put in full screen.
    endBorderless();
    desktop.window=nil;
    delete gpu;
    gpu=nullptr;
}
EXPORT unsigned metal_texture(int w,int h,int layers) {
    @autoreleasepool {
        unsigned key=gpu->next++;
        gpu->resources[key].tex=gpu->make(w,h,layers);
        return key;
    }
}
EXPORT unsigned metal_buffer(const void *data,int bytes) {
    unsigned key=gpu->next++;
    gpu->resources[key].buffer=[gpu->device newBufferWithBytes:data length:bytes options:MTLResourceStorageModeShared];
    return key;
}
EXPORT void metal_delete(unsigned key) { if (key) gpu->resources.erase(key); }

EXPORT void metal_upload(unsigned key,int x,int y,int w,int h,const uint8_t *pixels,int channels) {
    @autoreleasepool {
        auto tex=gpu->texture(key);
        if (w<=0 || h<=0 || x<0 || y<0 || x+w>tex.width || y+h>tex.height) return;
        gpu->overwrite(key);
        gpu->end();
        size_t offset;
        auto data=gpu->stream(channels==4 ? pixels : nullptr,size_t(w)*h*4,offset);
        if (channels==3) {
            auto out=(uint8_t*)data.contents+offset;
            for (int i=0;i<w*h;i++) {
                memcpy(out,pixels,3);
                out[3]=255;
                out+=4; pixels+=3;
            }
        }
        auto b=[gpu->batch() blitCommandEncoder];
        [b copyFromBuffer:data sourceOffset:offset sourceBytesPerRow:w*4 sourceBytesPerImage:w*h*4
               sourceSize:MTLSizeMake(w,h,1) toTexture:tex destinationSlice:0 destinationLevel:0
        destinationOrigin:MTLOriginMake(x,y,0)];
        [b endEncoding];
    }
}
EXPORT void metal_fill(unsigned key,int x,int y,int w,int h,unsigned short word) {
    @autoreleasepool {
        auto t=gpu->texture(key);
        int s=gpu->scale;
        w=std::min(w,int(t.width)/s-x); h=std::min(h,int(t.height)/s-y);
        if (w<=0 || h<=0 || x<0 || y<0) return;
        gpu->overwrite(key);
        simd_float4 c={(word&31)/31.f,((word>>5)&31)/31.f,((word>>10)&31)/31.f,float(word>>15)};
        if (!x && !y && w*s==t.width && h*s==t.height) {
            gpu->target(t,nil,true,MTLClearColorMake(c.x,c.y,c.z,c.w));
            return;
        }
        gpu->target(t);
        gpu->select(Fill);
        [gpu->encoder setScissorRect:gpu->rect(x,y,w,h)];
        [gpu->encoder setFragmentBytes:&c length:sizeof(c) atIndex:0];
        [gpu->encoder drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
    }
}
EXPORT void metal_copy(unsigned src,unsigned dst,int x,int y,int dx,int dy,int w,int h) {
    @autoreleasepool {
        auto a=gpu->texture(src),b=gpu->texture(dst);
        int s=gpu->scale;
        w=std::min({w,int(a.width)/s-x,int(b.width)/s-dx});
        h=std::min({h,int(a.height)/s-y,int(b.height)/s-dy});
        if (w>0 && h>0 && std::min({x,y,dx,dy})>=0) {
            gpu->overwrite(dst);
            blit(a,b,x,y,dx,dy,w,h);
        }
    }
}
// Use the normal readWords kernel, including the exact RGB5 conversion and
// coordinate wrap. Keep the result alive after the streaming arena retires.
EXPORT int metal_probe_submit(unsigned key,int x,int y) {
    @autoreleasepool {
        if (!gpu || gpu->probeCommands) return 0;
        if (!gpu->probeWords)
            gpu->probeWords=[gpu->device newBufferWithLength:25*sizeof(uint16_t)
                                                     options:MTLResourceStorageModeShared];
        if (!gpu->probeWords) return 0;
        gpu->end();
        auto c=[gpu->batch() computeCommandEncoder];
        if (!c) return 0;
        Region r{x,y,5,5,gpu->scale,0};
        [c setTexture:gpu->texture(key) atIndex:0];
        [c setBuffer:gpu->probeWords offset:0 atIndex:0];
        [c setBytes:&r length:sizeof(r) atIndex:1];
        gpu->dispatch(c,gpu->readWords,5,5);
        gpu->probeCommands=gpu->commands;
        gpu->commit(false);
        return 1;
    }
}
EXPORT int metal_probe_collect(void *pixels,int wait) {
    @autoreleasepool {
        if (!gpu || !gpu->probeCommands || !pixels) return -1;
        auto cb=gpu->probeCommands;
        if (wait) [cb waitUntilCompleted];
        auto status=cb.status;
        if (status!=MTLCommandBufferStatusCompleted && status!=MTLCommandBufferStatusError) return 0;
        gpu->probeCommands=nil;
        if (status==MTLCommandBufferStatusError) return -1;
        memcpy(pixels,gpu->probeWords.contents,25*sizeof(uint16_t));
        return 1;
    }
}
EXPORT void metal_vram(unsigned key,int x,int y,int w,int h,void *pixels,int read) {
    @autoreleasepool {
        gpu->end();
        size_t offset, bytes=size_t(w)*h*2;
        auto data=gpu->stream(read ? nullptr : pixels,bytes,offset);
        Region r{x,y,w,h,gpu->scale,0};
        auto c=[gpu->batch() computeCommandEncoder];
        [c setTexture:gpu->texture(key) atIndex:0];
        [c setBuffer:data offset:offset atIndex:0];
        [c setBytes:&r length:sizeof(r) atIndex:1];
        int factor=read ? 1 : gpu->scale;
        gpu->dispatch(c,read ? gpu->readWords : gpu->writeWords,w*factor,h*factor);
        if (read) {
            gpu->commit(true);
            memcpy(pixels,(char*)data.contents+offset,bytes);
        }
    }
}
EXPORT void metal_resolve(unsigned vram,unsigned pages,int layer,int x,int y,int cx,int cy,int kind,unsigned palette) {
    @autoreleasepool {
        gpu->end();
        int u[]={x,y,cx,cy,kind,layer,gpu->scale,palette!=0};
        auto c=[gpu->batch() computeCommandEncoder];
        [c setTexture:gpu->texture(vram) atIndex:0];
        [c setTexture:gpu->texture(palette) atIndex:1];
        [c setTexture:gpu->texture(pages) atIndex:2];
        [c setBytes:u length:sizeof(u) atIndex:0];
        gpu->dispatch(c,gpu->resolve,256,256);
    }
}

EXPORT void metal_prims(unsigned target,unsigned vram,unsigned pages,unsigned image,unsigned replacement,
        unsigned palette,unsigned previous,const PrimVertex *vertices,int count,const PrimParams *uniforms,const int *edges,
        int edgeCount,int x,int y,int w,int h,int depth,int owner,int decal,int wheel,int reset,
        const CarPass *passes,int passCount,unsigned vehicle,int hud) {
    @autoreleasepool {
        auto v=gpu->texture(vram);
        if (target==vram) {
            // Only unresolved textured draws sample VRAM while writing it.
            // Take a stable snapshot before such a draw, never alias the attachment.
            bool feedback=false;
            for (int i=0;i<count;i+=3) {
                const auto &p=vertices[i];
                if (p.layer<0 && !(int(p.page)&0xe000)) { feedback=true; break; }
            }
            if (feedback) {
                auto tmp=gpu->temporary(v);
                blit(v,tmp,0,0,0,0,1024,512);
                v=tmp;
            } else v=gpu->fallback;
        }
        auto &resource=gpu->resources.at(target);
        auto scene=resource.scene.get();
        bool isolate=scene && hud && !depth && !owner && !reset;
        if (scene && (!scene->recording || !isolate)) resource.overwrite();
        // A new dialog over a restored page can still bypass Spatial,
        // even though there is no new camera for temporal reconstruction.
        if (isolate) scene->recording=true;
        bool first=isolate && !scene->captured;
        if (first) {
            auto color=resource.tex;
            if (!scene->world) scene->world=gpu->make((int)color.width,(int)color.height);
            if (!scene->hud) {
                auto d=[MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA16Float
                                     width:color.width height:color.height mipmapped:NO];
                d.storageMode=MTLStorageModePrivate;
                d.usage=MTLTextureUsageRenderTarget|MTLTextureUsageShaderRead;
                scene->hud=[gpu->device newTextureWithDescriptor:d];
            }
            if (scene->world && scene->hud) {
                blit(color,scene->world,0,0,0,0,(int)color.width/gpu->scale,(int)color.height/gpu->scale);
                scene->captured=true;
            }
        }
        if (scene && vehicle && owner>0 && owner<256 && !hud) {
            auto &box=scene->cars[owner];
            for (int i=0;i<count;++i) {
                auto p=simd_make_float2(vertices[i].xy[0]+uniforms->bias[0],vertices[i].xy[1]+uniforms->bias[1]);
                box.add(vehicle,p*float(gpu->scale));
            }
        }
        isolate=isolate && scene->captured;
        if (isolate) gpu->target(resource.tex,resource.depth,false,{},scene->hud,first);
        else gpu->sceneTarget(target,depth);
        auto e=gpu->encoder;
        if (reset) gpu->resetDepth({0,0,gpu->active.width,gpu->active.height});
        if (scene) [e setViewport:scene->viewport(resource.tex.width,resource.tex.height,hud)];
        [e setScissorRect:gpu->rect(x,y,w,h)];
        size_t offset;
        auto data=gpu->stream(vertices,count*sizeof(PrimVertex),offset);
        [e setVertexBuffer:data offset:offset atIndex:0];
        [e setVertexBytes:edges length:std::max(1,edgeCount)*16 atIndex:2];
        [e setFragmentTexture:v atIndex:0];
        [e setFragmentTexture:gpu->texture(pages) atIndex:1];
        [e setFragmentTexture:gpu->texture(image) atIndex:2];
        [e setFragmentTexture:gpu->texture(replacement) atIndex:3];
        [e setFragmentTexture:gpu->texture(palette) atIndex:4];
        [e setFragmentTexture:gpu->texture(previous) atIndex:5];
        encodePrimRanges(*uniforms,count,wheel,passes,passCount,
            [&](const PrimParams& state,int first,int length,int isWheel) {
                [e setVertexBytes:&state length:sizeof(state) atIndex:1];
                [e setFragmentBytes:&state length:sizeof(state) atIndex:0];
                bool transparent=state.blend>=0;
                auto draw=[&](Shader shader,Test test,float slack) {
                    gpu->select(shader,test,owner);
                    [e setVertexBytes:&slack length:4 atIndex:3];
                    [e drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:first vertexCount:length];
                };
                if (isolate) draw(Hud,None,0);
                else if (!owner) draw(Primitive,!depth ? None : decal ? Ground : transparent ? Read : Write,0);
                else {
                    if (transparent) draw(Primitive,Different,0);
                    else draw(MarkOwner,Mark,0);
                    draw(Primitive,Equal,isWheel ? 0 : 2);
                }
            });
    }
}
EXPORT void metal_scene(unsigned target,int x,int y,int w,int h,const void *lights,int count,int reverse,int fx,const void *camera) {
    @autoreleasepool {
        gpu->sceneTarget(target,true);
        auto &resource=gpu->resources.at(target);
        if (fx && (gpu->spatial.supported || (camera && gpu->temporal.supported))) {
            if (!resource.scene) resource.scene=std::make_unique<FxScene>();
            resource.scene->recording=true;
            if (camera && gpu->temporal.supported) gpu->temporal.begin(*resource.scene,camera,resource.depth);
            else {
                resource.scene->viewportOffset={};
                resource.scene->serial=0;
                resource.scene->captured=false;
            }
        } else resource.scene.reset();
        [gpu->encoder setViewport:MTLViewport{0,0,double(resource.tex.width),double(resource.tex.height),0,1}];
        gpu->sceneKey=target;
        gpu->view=gpu->rect(x,y,w,h);
        gpu->resetDepth(gpu->view);
        gpu->reverse=reverse;
        gpu->lights=count ? [gpu->device newBufferWithBytes:lights length:count*4 options:MTLResourceStorageModeShared] : nil;
    }
}
EXPORT void metal_mesh(unsigned atlas,unsigned vertices,unsigned indices,unsigned offset,unsigned first,
                       unsigned count,int light,int flags,const MeshParams *params) {
    // An atlas upload can interrupt a render pass. Resume the same target
    // with Load actions so previously submitted geometry remains visible.
    gpu->sceneTarget(gpu->sceneKey,true);
    auto &s=*gpu;
    auto e=s.encoder;
    if (auto &scene=s.resources.at(s.sceneKey).scene)
        [e setViewport:scene->viewport(s.active.width,s.active.height)];
    s.select(Mesh,(flags&2) ? Write : Read,0,(flags&1) ? MTLCullModeNone : MTLCullModeBack);
    [e setScissorRect:s.view];
    s.meshWinding();
    auto v=s.resources.at(vertices).buffer;
    auto i=s.resources.at(indices).buffer;
    [e setVertexBuffer:v offset:offset*36 atIndex:0];
    [e setVertexBuffer:s.lights ?: v offset:s.lights ? light*4 : 0 atIndex:1];
    alignas(16) unsigned char data[128]={};
    memcpy(data,params,sizeof(*params));
    [e setVertexBytes:data length:sizeof(data) atIndex:2];
    [e setFragmentBytes:data length:sizeof(data) atIndex:0];
    [e setFragmentTexture:s.texture(atlas) atIndex:0];
    [e drawIndexedPrimitives:MTLPrimitiveTypeTriangle indexCount:count indexType:MTLIndexTypeUInt16
                 indexBuffer:i indexBufferOffset:first*2];
}
// Resolve at the camera resolution before either native or MetalFX HUD
// capture. Only the color attachment changes. The resource key stays stable.
EXPORT void metal_scene_aa(unsigned target,int mode) {
    @autoreleasepool {
        auto &s=*gpu;
        auto &color=s.resources.at(target).tex;
        int w=(int)color.width,h=(int)color.height;
        if (!s.sceneAa || s.sceneAa.width!=color.width || s.sceneAa.height!=color.height)
            s.sceneAa=s.make(w,h);
        if (!s.sceneAa) return;
        s.target(s.sceneAa,nil,true);
        s.select(Display);
        Region r{0,0,w,h,1,mode,1};
        [s.encoder setFragmentBytes:&r length:sizeof(r) atIndex:0];
        [s.encoder setFragmentTexture:color atIndex:0];
        [s.encoder drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
        s.end();
        std::swap(color,s.sceneAa);
        if (s.tracePresents && s.tracedSceneAA!=mode) {
            s.tracedSceneAA=mode;
            std::fprintf(stderr,"[Metal] FXAA %d before HD HUD at %dx%d\n",mode,w,h);
        }
    }
}
EXPORT void metal_display(unsigned src,unsigned dst,int x,int y,int w,int h,int mode) {
    @autoreleasepool {
        auto &s=*gpu;
        s.target(s.texture(dst),nil,true);
        s.select(Display);
        s.displaySource=src;
        s.displayKey=dst;
        s.displayMode=mode;
        s.displayOrigin=simd_make_uint2(x*s.scale,y*s.scale);
        Region r{x,y,w,h,s.scale,mode};
        [s.encoder setFragmentBytes:&r length:sizeof(r) atIndex:0];
        auto image=s.texture(src);
        s.displayHud=nil;
        s.hudKey=0;
        auto it=s.resources.find(src);
        if (it!=s.resources.end() && it->second.scene) it->second.scene->recording=false;
        if (mode!=1 && it!=s.resources.end() && it->second.scene && it->second.scene->captured) {
            s.hudKey=dst;
            auto &scene=*it->second.scene;
            image=scene.world;
            s.displayHud=scene.hud;
            float dx=float(s.scale)/image.width,dy=float(s.scale)/image.height;
            s.hudRegion=simd_make_float4(x*dx,y*dy,w*dx,h*dy);
        }
        [s.encoder setFragmentTexture:image atIndex:0];
        [s.encoder drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
        s.end();
    }
}
// Called after display resolve/FXAA and before opening the drawable pass.
// w and h are the actual image rectangle in backing pixels, excluding bars.
EXPORT void metal_spatial(unsigned key,int w,int h) {
    @autoreleasepool {
        auto &s=*gpu;
        s.spatialKey=0;
        if (!s.spatial.supported || w<=0 || h<=0 || !key) return;
        // Avoid recompiling a scaler at every intermediate drag size.
        if ((s.spatial.outputW!=w || s.spatial.outputH!=h) && desktop.window.inLiveResize) return;
        auto source=s.resources.find(key);
        if (source==s.resources.end()) return;
        s.end();
        if (s.spatial.encode(s.batch(),source->second.tex,w,h)) s.spatialKey=key;
    }
}
EXPORT void metal_prepare_temporal(int w,int h,int mode) {
    @autoreleasepool {
        auto &s=*gpu;
        if (mode<2) {
            s.temporal.releaseImages();
            s.temporal.iw=s.temporal.ih=s.temporal.ow=s.temporal.oh=0;
            return;
        }
        if (w>0 && h>0 && !desktop.window.inLiveResize)
            s.temporal.configure(s.device,320*s.scale,240*s.scale,w,h,mode==3);
    }
}
EXPORT int metal_temporal(unsigned key,int w,int h,int outputRate) {
    @autoreleasepool {
        auto &s=*gpu;
        auto &fx=s.temporal;
        if (w<=0 || h<=0 || key!=s.displayKey || !key || !fx.supported ||
            ((fx.ow!=w || fx.oh!=h) && desktop.window.inLiveResize)) return 0;
        auto found=s.resources.find(s.displaySource);
        if (found==s.resources.end() || !found->second.scene || !found->second.scene->serial) return 0;
        auto &r=found->second;
        auto src=s.texture(key);
        if (!fx.configure(s.device,src.width,src.height,w,h,outputRate>0)) return 0;
        s.end();
        int result=fx.encode(s.batch(),*r.scene,r.tex,r.depth,s.displayOrigin,s.displayMode,outputRate);
        if (result) {
            s.temporalKey=key;
            // Start the heavy reconstruction before obtaining a drawable or
            // waiting for the next presentation deadline.
            s.commit();
        }
        return result;
    }
}
EXPORT int metal_begin_ui(int w,int h,float r,float g,float b,int unlocked) {
    @autoreleasepool {
        auto &s=*gpu;
        s.end();
        if (w<=0 || h<=0) return 0;
        CGFloat backing=desktop.window.backingScaleFactor;
        if (backing>0 && s.layer.contentsScale!=backing) s.layer.contentsScale=backing;
        CGSize size=CGSizeMake(w,h);
        if (!CGSizeEqualToSize(s.layer.drawableSize,size)) s.layer.drawableSize=size;
        bool latest=unlocked && s.displayKey && !s.layer.displaySyncEnabled && !s.temporalKey;
        if (!latest || s.output.width!=w || s.output.height!=h) s.retireOutput();
        if (latest && !s.output) {
            auto d=[MTLTextureDescriptor texture2DDescriptorWithPixelFormat:outputFormat
                                                                    width:w height:h mipmapped:NO];
            d.storageMode=MTLStorageModePrivate;
            d.usage=MTLTextureUsageRenderTarget;
            s.output=[s.device newTextureWithDescriptor:d];
            if (s.output) {
                s.latest=std::make_shared<LatestFrame>();
                s.layer.framebufferOnly=NO;
            }
        }
        if (s.output) {
            // Execute the world and resolve during CPU pacing. The final UI
            // pass stays on the same queue and owns the output texture.
            s.commit();
            s.outputPending=true;
        }
        else {
            s.drawable=[s.layer nextDrawable];
            if (!s.drawable) return 0;
        }
        // The theme background is specified in sRGB, like the other UI colors.
        auto linear=[](double c) { return c<=.04045 ? c/12.92 : pow((c+.055)/1.055,2.4); };
        double red=linear(r),green=linear(g),blue=linear(b);
        s.target(s.output ?: s.drawable.texture,nil,true,MTLClearColorMake(
            .822462*red+.177538*green, .033194*red+.966806*green,
            .017083*red+.072397*green+.910520*blue,1));
        s.select(UI);
        simd_float2 scale={2.f/w,-2.f/h};
        [s.encoder setVertexBytes:&scale length:sizeof(scale) atIndex:1];
        return 1;
    }
}
EXPORT void metal_ui_buffers(const void *vertices,int count,const void *indices,int length) {
    gpu->uiVertices=gpu->stream(vertices,count*20,gpu->vertexOffset);
    gpu->uiIndices=gpu->stream(indices,length*2,gpu->indexOffset);
}
EXPORT void metal_ui_draw(unsigned key,int x,int y,int w,int h,unsigned vertex,unsigned index,unsigned count,float vivid) {
    auto &s=*gpu;
    auto e=s.encoder;
    [e setScissorRect:MTLScissorRect{NSUInteger(x),NSUInteger(y),NSUInteger(w),NSUInteger(h)}];
    [e setVertexBuffer:s.uiVertices offset:s.vertexOffset+vertex*20 atIndex:0];
    bool reconstructed=key && key==s.temporalKey;
    bool hud=key && key==s.hudKey && s.displayHud;
    simd_float4 options={vivid,reconstructed ? 1.f : 0.f,hud ? 1.f : 0.f,0};
    [e setFragmentBytes:&options length:sizeof(options) atIndex:0];
    [e setFragmentBytes:&s.hudRegion length:sizeof(s.hudRegion) atIndex:1];
    bool scaled=key && key==s.spatialKey;
    auto image=scaled ? s.spatial.output : s.texture(key);
    if (reconstructed) image=s.temporal.generated ? s.temporal.midpoint : s.temporal.current;
    [e setFragmentTexture:image atIndex:0];
    [e setFragmentTexture:hud ? s.displayHud : s.fallback atIndex:1];
    if (scaled && !s.spatial.reported) {
        s.spatial.reported=true;
        NSLog(@"[MetalFX] Spatial %lux%lu -> %lux%lu",s.spatial.inputW,s.spatial.inputH,
              s.spatial.outputW,s.spatial.outputH);
    }
    [e drawIndexedPrimitives:MTLPrimitiveTypeTriangle indexCount:count indexType:MTLIndexTypeUInt16
                 indexBuffer:s.uiIndices indexBufferOffset:s.indexOffset+index*2];
}
static void present(bool midpoint) {
    @autoreleasepool {
        auto &s=*gpu;
        s.end();
        if (s.tracePresents && s.drawable) {
            // Capture only the timestamp. A callback can outlive the renderer.
            double submitted=CACurrentMediaTime();
            bool trace=s.temporal.trace && s.temporalKey;
            [s.drawable addPresentedHandler:^(id<MTLDrawable> d) {
                std::fprintf(stderr,"[Metal timing] %.6f %.6f\n",submitted,d.presentedTime);
                if (trace) std::fprintf(stderr,"[MetalFX present] %s %.6f\n",midpoint?"generated":"real",d.presentedTime);
            }];
        }
        if (s.drawable) [s.batch() presentDrawable:s.drawable];
        s.commit();
        s.temporal.generated=false;
        if (!midpoint) {
            if (!s.temporalKey) s.temporal.idle();
            // A paused image may be presented again without a new display
            // resolve. Its overlay lives until the next resolve as well.
            s.temporalKey=s.spatialKey=s.displayKey=0;
        }
        s.drawable=nil;
        s.lights=s.uiVertices=s.uiIndices=nil;
    }
}
EXPORT void metal_present_generated() { present(true); }
EXPORT void metal_present() { present(false); }
