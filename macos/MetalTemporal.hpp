#pragma once
#import <MetalFX/MetalFX.h>
#include <simd/simd.h>
#include <array>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <memory>

// The C# camera is row-major with row vectors. These same bytes describe
// the corresponding column-vector transform in Metal.
struct FxCamera {
    simd_float4x4 axes;
    simd_float4 projection;
    int x,y,z,generation;
    unsigned view;
    int reverse;
};
static_assert(offsetof(FxCamera,reverse)==100);

struct FxBounds {
    unsigned key=0;
    simd_float2 lo={},hi={};
    void add(unsigned vehicle,simd_float2 p) {
        if (!key) { key=vehicle; lo=hi=p; }
        else { lo=simd_min(lo,p); hi=simd_max(hi,p); }
    }
};

// This data belongs to the source render target, which can be different
// from the one being shown. Replays and visibility probes can skip a swap.
struct FxScene {
    FxCamera camera{};
    // MetalFX needs the translation applied to the image, in input pixels.
    // Moving the sampling point right/down moves the viewport left/up.
    simd_float2 viewportOffset{};
    MTLViewport viewport(NSUInteger width,NSUInteger height,bool hud=false) const {
        auto offset=hud ? simd_make_float2(0,0) : viewportOffset;
        return {offset.x,offset.y,double(width),double(height),0,1};
    }
    std::array<FxBounds,256> cars{};
    id<MTLTexture> stencil,world,hud;
    bool captured=false,recording=false;
    // A paused view restores a backing image and draws dialog boxes without
    // a new race camera. Do not accumulate them on the previous HUD.
    void invalidate() {
        captured=recording=false;
        serial=0;
        viewportOffset={};
    }
    unsigned long long serial=0;
};

struct FxUniforms {
    simd_float4x4 toPrevious;
    simd_float4 projection,prior;
    simd_float2 viewportOffset;
    int mode,reset;
    simd_uint2 origin;
    int hud,pad;
};
static_assert(sizeof(FxUniforms)==128);

struct MetalTemporal {
    using Tex=id<MTLTexture>;
    id<MTLFXTemporalScaler> scaler;
    id generator;
    Tex linear,depth,motion,current,prior,midpoint;
    id<MTLComputePipelineState> prepare;
    NSUInteger iw=0,ih=0,ow=0,oh=0;
    bool supported=false,canGenerate=false,requested=false,valid=false;
    bool generated=false,trace=false;
    unsigned long long serial=0,shown=0;
    unsigned frames=0,pairs=0,cuts=0;
    double last=0;
    FxCamera previous{};
    std::array<FxBounds,256> priorCars{};

    void init(id<MTLDevice> device) {
        supported=prepare && [MTLFXTemporalScalerDescriptor supportsDevice:device];
#if __MAC_OS_X_VERSION_MAX_ALLOWED >= 260000
        if (@available(macOS 26.0,*))
            canGenerate=supported && [MTLFXFrameInterpolatorDescriptor supportsDevice:device];
#endif
        auto env=std::getenv("NFS4_METALFX_TRACE");
        trace=env && env[0]=='1';
    }
    static float radical(unsigned i,unsigned base) {
        float value=0,step=1.f/base;
        while (i) { value+=step*(i%base); i/=base; step/=base; }
        return value-.5f;
    }
    void begin(FxScene &scene,const void *camera,Tex z) {
        // Managed FxCamera has no 16-byte trailing alignment padding.
        memcpy(&scene.camera,camera,104);
        scene.serial=++serial;
        scene.cars={};
        scene.captured=false;
        unsigned sample=1+frames%32;
        scene.viewportOffset=valid ? -simd_make_float2(radical(sample,2),radical(sample,3)) : simd_make_float2(0,0);
        if (!scene.stencil) scene.stencil=[z newTextureViewWithPixelFormat:MTLPixelFormatX32_Stencil8];
    }
    void releaseImages() {
        generator=nil;
        scaler=nil;
        linear=depth=motion=current=prior=midpoint=nil;
        valid=generated=false;
    }
    void idle() {
        if (valid && trace)
            NSLog(@"[MetalFX] history closed, %u temporal, %u generated, %u resets",frames,pairs,cuts);
        if (valid) {
            // Reuse compiled effects in the next race. Never reuse history.
            valid=generated=false;
            frames=pairs=cuts=0;
        }
    }
    bool configure(id<MTLDevice> device,NSUInteger w,NSUInteger h,NSUInteger width,NSUInteger height,bool want) {
        if (!supported || !w || !h || width<w || height<h) return false;
        want=want && canGenerate;
        if (iw==w && ih==h && ow==width && oh==height && requested==want)
            return scaler!=nil;
        releaseImages();
        iw=w; ih=h; ow=width; oh=height; requested=want;
        float maxScale=[MTLFXTemporalScalerDescriptor supportedInputContentMaxScaleForDevice:device];
        float minScale=[MTLFXTemporalScalerDescriptor supportedInputContentMinScaleForDevice:device];
        if (width>maxScale*w || height>maxScale*h || width<minScale*w || height<minScale*h) {
            NSLog(@"[MetalFX] Temporal scale outside device range, using Spatial");
            return false;
        }
        auto d=[MTLFXTemporalScalerDescriptor new];
        d.inputWidth=iw; d.inputHeight=ih;
        d.outputWidth=ow; d.outputHeight=oh;
        d.colorTextureFormat=d.outputTextureFormat=MTLPixelFormatRGBA16Float;
        d.depthTextureFormat=MTLPixelFormatR32Float;
        d.motionTextureFormat=MTLPixelFormatRG16Float;
        d.autoExposureEnabled=NO;
        scaler=[d newTemporalScalerWithDevice:device];
        if (!scaler) { NSLog(@"[MetalFX] Temporal unavailable, using Spatial"); return false; }
        auto make=[&](MTLPixelFormat format,NSUInteger x,NSUInteger y,NSUInteger usage) {
            auto t=[MTLTextureDescriptor texture2DDescriptorWithPixelFormat:format width:x height:y mipmapped:NO];
            t.storageMode=MTLStorageModePrivate;
            t.usage=MTLTextureUsage(usage|MTLTextureUsageShaderRead);
            return [device newTextureWithDescriptor:t];
        };
        NSUInteger zUsage=scaler.depthTextureUsage|MTLTextureUsageShaderWrite;
        NSUInteger mvUsage=scaler.motionTextureUsage|MTLTextureUsageShaderWrite;
        NSUInteger outUsage=scaler.outputTextureUsage;
#if __MAC_OS_X_VERSION_MAX_ALLOWED >= 260000
        if (@available(macOS 26.0,*)) {
            if (want) {
                auto f=[MTLFXFrameInterpolatorDescriptor new];
                f.scaler=scaler;
                f.inputWidth=iw; f.inputHeight=ih;
                f.outputWidth=ow; f.outputHeight=oh;
                f.colorTextureFormat=f.outputTextureFormat=d.outputTextureFormat;
                f.depthTextureFormat=d.depthTextureFormat;
                f.motionTextureFormat=d.motionTextureFormat;
                auto g=[f newFrameInterpolatorWithDevice:device];
                if (g) {
                    zUsage|=g.depthTextureUsage; mvUsage|=g.motionTextureUsage; outUsage|=g.colorTextureUsage;
                    prior=make(d.outputTextureFormat,ow,oh,outUsage);
                    midpoint=make(d.outputTextureFormat,ow,oh,g.outputTextureUsage);
                    if (prior && midpoint) generator=g;
                }
                if (!generator) { prior=midpoint=nil; NSLog(@"[MetalFX] Frame generation unavailable, using Temporal"); }
            }
        }
#endif
        linear=make(d.colorTextureFormat,iw,ih,scaler.colorTextureUsage|MTLTextureUsageShaderWrite);
        depth=make(d.depthTextureFormat,iw,ih,zUsage);
        motion=make(d.motionTextureFormat,iw,ih,mvUsage);
        current=make(d.outputTextureFormat,ow,oh,outUsage);
        if (!linear || !depth || !motion || !current) {
            releaseImages();
            NSLog(@"[MetalFX] Texture allocation failed, using Spatial");
            return false;
        }
        NSLog(@"[MetalFX] Temporal %lux%lu -> %lux%lu, frame generation %@",iw,ih,ow,oh,generator?@"on":@"off");
        return true;
    }

    bool reprojection(const FxCamera &c,simd_float4x4 &transform) const {
        if (!valid || previous.generation!=c.generation || previous.view!=c.view ||
            previous.reverse!=c.reverse || simd_any(simd_abs(previous.projection-c.projection)>.01f)) return false;
        auto delta=simd_make_float3(float(int64_t(c.x)-previous.x),float(int64_t(c.y)-previous.y),
                                    float(int64_t(c.z)-previous.z))/1024.f;
        if (simd_length_squared(delta)>512.f*512 || fabsf(simd_determinant(c.axes))<1e-6f) return false;
        auto move=matrix_identity_float4x4;
        move.columns[3]=simd_make_float4(delta,1);
        transform=simd_mul(previous.axes,simd_mul(move,simd_inverse(c.axes)));
        float trace=transform.columns[0].x+transform.columns[1].y+transform.columns[2].z;
        return trace>2.88f && simd_length_squared(transform.columns[3].xyz)<512.f*512;
    }

    // 0 fallback, 1 real only, 2 prime frame generation, 3 midpoint + real.
    int encode(id<MTLCommandBuffer> commands,FxScene &scene,Tex color,Tex z,
               simd_uint2 origin,int mode,int rate) {
        generated=false;
        auto &camera=scene.camera;
        if (!scaler || !scene.stencil || !z || !scene.serial ||
            origin.x+iw>color.width || origin.y+ih>color.height) return 0;
        double now=CACurrentMediaTime();
        double elapsed=now-last;
        FxUniforms u{};
        bool reset=elapsed>.1 || shown>=scene.serial || !reprojection(camera,u.toPrevious);
        u.projection=camera.projection;
        u.prior=reset ? camera.projection : previous.projection;
        u.viewportOffset=scene.viewportOffset;
        u.mode=mode;
        u.origin=origin;
        u.reset=reset;
        u.hud=scene.captured;
        std::array<simd_float4,256> cars{};
        unsigned matched=0;
        // The depth stencil stores transient IDs. Match stable vehicle keys
        // across frames before deriving per-object translation and expansion.
        if (!reset) for (size_t i=1;i<cars.size();++i) {
            const auto &b=scene.cars[i];
            if (!b.key) continue;
            for (const auto &a:priorCars) if (a.key==b.key) {
                auto extent=simd_max(b.hi-b.lo,simd_make_float2(1,1));
                auto ratio=simd_clamp((a.hi-a.lo)/extent,simd_make_float2(.8f,.8f),simd_make_float2(1.25f,1.25f));
                auto offset=.5f*((a.lo+a.hi)-(b.lo+b.hi)*ratio);
                cars[i]=simd_make_float4(ratio.x,ratio.y,offset.x,offset.y);
                ++matched;
                break;
            }
        }
        auto compute=[commands computeCommandEncoder];
        compute.label=@"MetalFX world color, depth, camera and car motion";
        [compute setComputePipelineState:prepare];
        [compute setBytes:&u length:sizeof(u) atIndex:0];
        [compute setBytes:cars.data() length:sizeof(cars) atIndex:1];
        [compute setTexture:scene.captured ? scene.world : color atIndex:0];
        [compute setTexture:z atIndex:2];
        [compute setTexture:scene.stencil atIndex:3];
        [compute setTexture:linear atIndex:4];
        [compute setTexture:depth atIndex:5];
        [compute setTexture:motion atIndex:6];
        [compute dispatchThreads:MTLSizeMake(iw,ih,1) threadsPerThreadgroup:MTLSizeMake(16,8,1)];
        [compute endEncoding];

        if (generator && valid) { Tex tmp=prior; prior=current; current=tmp; }
        scaler.inputContentWidth=iw; scaler.inputContentHeight=ih;
        scaler.colorTexture=linear; scaler.motionTexture=motion; scaler.depthTexture=depth;
        scaler.outputTexture=current;
        scaler.motionVectorScaleX=scaler.motionVectorScaleY=1;
        scaler.jitterOffsetX=u.viewportOffset.x; scaler.jitterOffsetY=u.viewportOffset.y;
        scaler.depthReversed=NO;
        scaler.preExposure=1;
        scaler.reset=reset;
        [scaler encodeToCommandBuffer:commands];
#if __MAC_OS_X_VERSION_MAX_ALLOWED >= 260000
        if (@available(macOS 26.0,*)) {
            if (generator) {
                id<MTLFXFrameInterpolator> g=generator;
                g.colorTexture=current; g.prevColorTexture=prior; g.outputTexture=midpoint;
                g.depthTexture=depth; g.motionTexture=motion;
                g.motionVectorScaleX=g.motionVectorScaleY=1;
                g.jitterOffsetX=u.viewportOffset.x; g.jitterOffsetY=u.viewportOffset.y;
                g.depthReversed=NO;
                g.nearPlane=1; g.farPlane=32768;
                g.fieldOfView=2*atanf(1.f/fabsf(camera.projection.y))*180.f/M_PI;
                g.aspectRatio=float(ow)/oh;
                g.deltaTime=2.f/rate;
                g.shouldResetHistory=reset;
                [g encodeToCommandBuffer:commands];
                generated=!reset;
            }
        }
#endif
        last=now;
        previous=camera;
        shown=scene.serial;
        priorCars=scene.cars;
        valid=true;
        ++frames;
        if (generated) ++pairs;
        if (reset) ++cuts;
        if (trace && (reset || frames%120==0 || frames==2))
            NSLog(@"[MetalFX] real=%u generated=%u resets=%u hud=%d cars=%u jitter=%.3f,%.3f",
                  frames,pairs,cuts,u.hud,matched,u.viewportOffset.x,u.viewportOffset.y);
        return !generator ? 1 : generated ? 3 : 2;
    }
};
