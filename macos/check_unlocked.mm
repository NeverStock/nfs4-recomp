// Run against a built app. From the project root, use
// bin="$(echo build/osx-arm64/*.app/Contents/MacOS)"
// xcrun clang++ -std=c++17 -fobjc-arc -framework AppKit -framework QuartzCore -framework Metal -L"$bin" -lnfs4-metal -Wl,-rpath,"$PWD/$bin" macos/check_unlocked.mm -o build/check-unlocked
// build/check-unlocked
#import <AppKit/AppKit.h>
#import <QuartzCore/CAMetalLayer.h>
#include <cstdio>

extern "C" {
int metal_init(void *,int);
void metal_vsync(int);
unsigned metal_texture(int,int,int);
void metal_fill(unsigned,int,int,int,int,unsigned short);
void metal_display(unsigned,unsigned,int,int,int,int,int);
int metal_begin_ui(int,int,float,float,float,int);
int metal_probe_submit(unsigned,int,int);
int metal_probe_collect(void *,int);
void metal_present();
void metal_shutdown();
}

int main() {
    @autoreleasepool {
        [NSApplication sharedApplication];
        [NSApp setActivationPolicy:NSApplicationActivationPolicyProhibited];
        for (int cycle=0;cycle<3;++cycle) @autoreleasepool {
            auto w=[[NSWindow alloc] initWithContentRect:NSMakeRect(0,0,320,240)
                styleMask:NSWindowStyleMaskTitled backing:NSBackingStoreBuffered defer:NO];
            w.releasedWhenClosed=NO;
            if (!metal_init((__bridge void*)w,1)) return 1;
            unsigned src=metal_texture(320,240,1),dst=metal_texture(320,240,1);
            for (int i=0;i<50;++i) @autoreleasepool {
                // Leave the last frame asynchronous to exercise teardown.
                bool unlocked=i%10<8 || i==49;
                metal_vsync(!unlocked);
                metal_fill(src,0,0,320,240,0x1234);
                metal_display(src,dst,0,0,320,240,0);
                if (!metal_begin_ui((i/4)%2?640:512,480,.5f,.25f,.75f,unlocked)) return 1;
                auto layer=(CAMetalLayer*)w.contentView.layer;
                if (bool(layer.framebufferOnly)==unlocked) return 1;
                if (i%5==0) {
                    unsigned short sample[25]{};
                    if (!metal_probe_submit(src,2,2) || metal_probe_collect(sample,1)<=0) return 1;
                    for (auto s:sample) if ((s&0x7fff)!=0x1234) return 1;
                }
                metal_present();
                [[NSRunLoop mainRunLoop] runUntilDate:[NSDate dateWithTimeIntervalSinceNow:.001]];
            }
            metal_shutdown();
            metal_shutdown();
            [w close];
        }
        [[NSRunLoop mainRunLoop] runUntilDate:[NSDate dateWithTimeIntervalSinceNow:.25]];
        puts("PASS 150 Metal frames with resize, VSync transitions, 30 exact visibility probes and shutdown during asynchronous acquisition");
    }
}
