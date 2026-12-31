// Run the bundled shader on the same Metal device and at the same half-float
// precision as the final CAMetalLayer. No display mode switch or screenshots.
#import <Metal/Metal.h>
#include <cmath>
#include <cstdio>

int main(int argc, char **argv) {
    @autoreleasepool {
        if (argc!=2) return 2;
        NSError *error=nil;
        NSString *source=[NSString stringWithContentsOfFile:@(argv[1]) encoding:NSUTF8StringEncoding error:&error];
        if (!source) { NSLog(@"%@",error); return 1; }
        auto device=MTLCreateSystemDefaultDevice();
        NSString *test=@R"metal(
kernel void checkRGB(device half4 *out [[buffer(0)]], uint i [[thread_position_in_grid]]) {
    // One antialiased stroke over two different jitter samples. The
    // readback must see the original scene, the HUD must see the stable one.
    if (i>=514) {
        float a=float((i-514)%257)/256.f;
        float raw=i<771 ? .125f : .875f;
        float4 hud;
        float4 readback=compose(float3(a),1-a,float3(raw),1,hud);
        out[i]=half4(half3(compositeHud(float3(.375f),hud)),half(readback.r));
        return;
    }
    uint level=i%257;
    float3 tone=level<256 ? float3(level/255.f) : float3(1,0,0);
    out[i]=half4(half3(outputRGB(tone,float(i/257))),1.h);
}
)metal";
        auto library=[device newLibraryWithSource:[source stringByAppendingString:test] options:nil error:&error];
        if (!library) { NSLog(@"%@",error); return 1; }
        auto pipeline=[device newComputePipelineStateWithFunction:[library newFunctionWithName:@"checkRGB"] error:&error];
        if (!pipeline) { NSLog(@"%@",error); return 1; }
        auto buffer=[device newBufferWithLength:1028*8 options:MTLResourceStorageModeShared];
        auto queue=[device newCommandQueue];
        auto commands=[queue commandBuffer];
        auto encoder=[commands computeCommandEncoder];
        [encoder setComputePipelineState:pipeline];
        [encoder setBuffer:buffer offset:0 atIndex:0];
        [encoder dispatchThreads:MTLSizeMake(1028,1,1) threadsPerThreadgroup:MTLSizeMake(32,1,1)];
        [encoder endEncoding];
        [commands commit];
        [commands waitUntilCompleted];
        if (commands.error || !buffer.contents) { NSLog(@"%@",commands.error); return 1; }
        auto values=(const __fp16*)buffer.contents;
        for (int base=0;base<514;base+=257) {
            float prev=-1;
            for (int n=0;n<256;n++) {
                auto a=values+(n+base)*4;
                float c=a[0];
                double code=n/255.;
                double expected=code>.04045 ? pow((code+.055)/1.055,2.4) : code/12.92;
                if (!(c>prev && c>=0 && c<=1 && fabs(c-a[1])<.001 && fabs(c-a[2])<.001) ||
                    (base==0 && fabs(c-expected)>.0006)) {
                    fprintf(stderr,"Unexpected gray at sample %d in profile %d\n",n,base/257);
                    return 1;
                }
                prev=c;
            }
            if (values[base*4]!=0 || values[(base+255)*4]!=1) return 1;
        }
        for (int n=0;n<=256;n++) {
            float a=n/256.f;
            auto low=values+(514+n)*4, high=values+(771+n)*4;
            if (low[0]!=high[0] || fabs(low[0]-(.375f+.625f*a))>.0006 ||
                fabs(low[3]-(.125f+.875f*a))>.0006 || fabs(high[3]-(.875f+.125f*a))>.0006) {
                fprintf(stderr,"HUD coverage mismatch at %d/256\n",n);
                return 1;
            }
        }
        puts("PASS: independent HUD coverage and framebuffer readback at all 257 sample weights.");
        auto red=values+256*4, vivid=values+513*4;
        if (!(fabs(red[0]-.82246)<.001 && fabs(red[1]-.03319)<.001 && fabs(red[2]-.01708)<.001 &&
              vivid[0]>red[0] && vivid[1]<red[1] && vivid[2]<red[2])) return 1;
        puts("PASS: 256 distinct neutral levels, full black and white, sRGB and vivid P3 primaries.");
    }
}
