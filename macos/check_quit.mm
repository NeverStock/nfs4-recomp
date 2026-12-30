#import <AppKit/AppKit.h>
#include <cstdio>
#include <cassert>
extern "C" {
int metal_init(void *,int);
int metal_window_mode(void *,unsigned,int,int,int,int);
int metal_window_fullscreen(void *);
void metal_shutdown();
}

// A hidden NSWindow with a simulated AppKit-owned Space. Record illegal writes
// without applying them, so testing the old binary won't interrupt the desktop.
@interface TestWindow : NSWindow
@property BOOL spaceActive;
@property BOOL track;
@property int styleWrites;
@property int frameWrites;
@property int clears;
@property int shadowWrites;
@end
@implementation TestWindow
- (NSWindowStyleMask)styleMask {
    return [super styleMask] | (_spaceActive ? NSWindowStyleMaskFullScreen : 0);
}
- (void)setStyleMask:(NSWindowStyleMask)style {
    if (_track) {
        _styleWrites++;
        if (_spaceActive && !(style & NSWindowStyleMaskFullScreen)) ++_clears;
        return;
    }
    [super setStyleMask:style];
}
- (void)setFrame:(NSRect)f display:(BOOL)flag {
    if (_track) { _frameWrites++; return; }
    [super setFrame:f display:flag];
}
- (void)setHasShadow:(BOOL)flag {
    if (_track) { _shadowWrites++; return; }
    [super setHasShadow:flag];
}
@end
int main() {
 @autoreleasepool {
    [NSApplication sharedApplication];
    [NSApp setActivationPolicy:NSApplicationActivationPolicyProhibited];
    auto display=[NSScreen.mainScreen.deviceDescription[@"NSScreenNumber"] unsignedIntValue];
    auto mask=NSWindowStyleMaskTitled|NSWindowStyleMaskClosable|NSWindowStyleMaskResizable;
    const char *labels[]={"windowed","game-full","native-full","game+native","return-to-window"};
    int failures=0;
    for (int i=0;i<5;i++) @autoreleasepool {
        auto presentation=NSApp.presentationOptions;
        NSRect visible=NSScreen.mainScreen.visibleFrame;
        NSRect rect=NSMakeRect(floor(NSMidX(visible))-240,floor(NSMidY(visible))-160,480,320);
        TestWindow *w=[[TestWindow alloc] initWithContentRect:rect styleMask:mask backing:NSBackingStoreBuffered defer:NO];
        w.releasedWhenClosed=NO;
        void *h=(__bridge void*)w;
        assert(metal_init(h,1)==1);
        auto original=w.styleMask;
        auto shadow=w.hasShadow;
        auto frame=w.frame;
        if (i==1||i==3||i==4) {
            assert(metal_window_mode(h,display,1,480,320,0));
            assert(w.styleMask==NSWindowStyleMaskBorderless && !w.hasShadow);
            assert(metal_window_fullscreen(h));
        }
        if (i==4) {
            assert(metal_window_mode(h,display,0,480,320,0));
            assert(w.styleMask==original && w.hasShadow==shadow && !metal_window_fullscreen(h));
            assert(NSEqualRects(w.frame,frame) && NSApp.presentationOptions==presentation);
        }
        if (i==3) [w setFrame:NSMakeRect(0,0,500,380) display:NO];
        w.spaceActive=(i==2||i==3);
        w.track=YES;
        assert(metal_window_fullscreen(h)==(i>=1 && i<=3));
        int polls=w.frameWrites;
        metal_shutdown();
        metal_shutdown();
        w.track=NO;
        w.spaceActive=NO;
        bool ok=NSApp.presentationOptions==presentation && !w.styleWrites && !w.frameWrites && !w.shadowWrites;
        printf("%s %s pollResize=%d shutdown(style=%d frame=%d shadow=%d) invalidClear=%d presentationRestored=%d\n",ok?"PASS":"FAIL",labels[i],polls,w.styleWrites,w.frameWrites-polls,w.shadowWrites,w.clears,NSApp.presentationOptions==presentation);
        if (!ok) ++failures;
        [w close];
    }
    return failures ? 1 : 0;
 }
}
