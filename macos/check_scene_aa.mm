// Run against libnfs4-metal from the built app, as in check_unlocked.mm.
// Exercise both FXAA modes on alternating pages with a mixed mask bit.
#import <AppKit/AppKit.h>
#include <cstdio>
#include <vector>

extern "C" {
int metal_init(void *,int);
unsigned metal_texture(int,int,int);
void metal_vram(unsigned,int,int,int,int,void *,int);
void metal_scene_aa(unsigned,int);
void metal_display(unsigned,unsigned,int,int,int,int,int);
void metal_shutdown();
}

int main() {
    @autoreleasepool {
        [NSApplication sharedApplication];
        [NSApp setActivationPolicy:NSApplicationActivationPolicyProhibited];
        auto win=[[NSWindow alloc] initWithContentRect:NSMakeRect(0,0,320,240)
            styleMask:NSWindowStyleMaskTitled backing:NSBackingStoreBuffered defer:NO];
        win.releasedWhenClosed=NO;
        if (!metal_init((__bridge void*)win,1)) return 1;
        constexpr int w=320,h=240;
        unsigned pages[]={metal_texture(w,h,1),metal_texture(w,h,1)},output=metal_texture(w,h,1);
        std::vector<unsigned short> base(w*h),filtered(w*h),shown(w*h),hud(64*12);
        for (int i=0;i<w*h;i++)
            base[i]=((i%w+2*(i/w))%59<30 ? 0x7fff : 0) | ((i%3==0) ? 0x8000 : 0);
        for (int i=0;i<64*12;i++) {
            int x=i%64,y=i/64;
            hud[i]=(x%17<3 && (y==3 || y==9)) || x==42-y/2 ? 0x7fff : 0;
        }
        for (int mode:{2,3,2,3}) {
            unsigned page=pages[mode%2];
            metal_vram(page,0,0,w,h,base.data(),0);
            metal_scene_aa(page,mode);
            metal_vram(page,0,0,w,h,filtered.data(),1);
            int changed=0;
            for (int i=0;i<w*h;i++) {
                if ((filtered[i]^base[i])&0x8000) return 2;
                changed+=filtered[i]!=base[i];
            }
            if (changed<1000) return 3;
            metal_vram(page,31,20,64,12,hud.data(),0);
            metal_display(page,output,0,0,w,h,0);
            metal_vram(output,0,0,w,h,shown.data(),1);
            for (int i=0;i<64*12;i++)
                if ((shown[(20+i/64)*w+31+i%64]&0x7fff)!=hud[i]) return 4;
            std::printf("PASS Metal FXAA %d, %d scene pixels changed, HUD and mask intact\n",mode,changed);
        }
        metal_shutdown();
        [win close];
    }
}
