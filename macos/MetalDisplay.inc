// GLFW video modes on Cocoa are in points. A Retina framebuffer is already
// backed by pixels, so entering full screen must never set a CG display mode.
namespace {
struct WindowState {
    __weak NSWindow *window;
    NSRect frame;
    NSWindowStyleMask style;
    NSApplicationPresentationOptions presentation;
    bool shadow, borderless;
    CGDirectDisplayID display;
};
WindowState desktop{};

NSScreen *findScreen(CGDirectDisplayID display) {
    for (NSScreen *screen in NSScreen.screens)
        if ([screen.deviceDescription[@"NSScreenNumber"] unsignedIntValue]==display) return screen;
    return nil;
}

bool endBorderless() {
    if (!desktop.borderless) return false;
    desktop.borderless=false;
    NSApp.presentationOptions=desktop.presentation;
    return true;
}

void restoreWindow(NSWindow *window) {
    if (!endBorderless() || (window.styleMask & NSWindowStyleMaskFullScreen)) return;
    window.styleMask=desktop.style;
    window.hasShadow=desktop.shadow;
    [window setFrame:[window constrainFrameRect:desktop.frame toScreen:window.screen] display:YES];
}
}

EXPORT int metal_screen_size(unsigned display,int *width,int *height) {
    NSScreen *screen=findScreen(display);
    if (!screen) return 0;
    NSRect rect=[screen convertRectToBacking:screen.frame];
    *width=(int)round(rect.size.width);
    *height=(int)round(rect.size.height);
    return 1;
}

EXPORT int metal_window_mode(void *handle,unsigned display,int full,int width,int height,int resize) {
    @autoreleasepool {
        NSWindow *window=(__bridge NSWindow *)handle;
        NSScreen *screen=findScreen(display);
        if (!screen || !window) return 0;
        desktop.window=window;
        if (window.styleMask & NSWindowStyleMaskFullScreen) {
            // The green button entered a Space. Let AppKit restore it.
            if (!full) [window toggleFullScreen:nil];
            return 1;
        }
        if (full) {
            if (!desktop.borderless) {
                desktop.frame=window.frame;
                desktop.style=window.styleMask;
                desktop.shadow=window.hasShadow;
                desktop.presentation=NSApp.presentationOptions;
                desktop.borderless=true;
                NSApp.presentationOptions=NSApplicationPresentationAutoHideDock |
                                          NSApplicationPresentationAutoHideMenuBar;
                window.styleMask=NSWindowStyleMaskBorderless;
                window.hasShadow=NO;
            }
            desktop.display=display;
            [window setFrame:screen.frame display:YES];
        } else {
            bool wasBorderless=desktop.borderless;
            restoreWindow(window);
            if (!wasBorderless || resize) {
                NSRect visible=screen.visibleFrame;
                NSRect rect=[window frameRectForContentRect:NSMakeRect(0,0,width,height)];
                rect.size.width=MIN(rect.size.width,visible.size.width);
                rect.size.height=MIN(rect.size.height,visible.size.height);
                rect.origin=NSMakePoint(floor(NSMidX(visible)-NSWidth(rect)/2),
                                        floor(NSMidY(visible)-NSHeight(rect)/2));
                [window setFrame:rect display:YES];
            }
        }
        [window makeFirstResponder:window.contentView];
        return 1;
    }
}

EXPORT int metal_window_fullscreen(void *handle) {
    NSWindow *window=(__bridge NSWindow *)handle;
    // AppKit owns the frame in a native full-screen Space, even if the
    // game had already made this window borderless.
    if (window.styleMask & NSWindowStyleMaskFullScreen) return 1;
    if (desktop.borderless) {
        NSScreen *screen=window.screen;
        if (!screen || [screen.deviceDescription[@"NSScreenNumber"] unsignedIntValue]!=desktop.display) {
            screen=findScreen(desktop.display);
            if (!screen) { restoreWindow(window); return 0; }
        }
        if (!NSEqualRects(window.frame,screen.frame)) [window setFrame:screen.frame display:YES];
        return 1;
    }
    return 0;
}
