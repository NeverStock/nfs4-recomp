#pragma once
#include <psp2/ctrl.h>
#include <psp2/display.h>
#include <cstdlib>
#include "debugScreen.h"

namespace vita_update {
inline unsigned buttons() {
    SceCtrlData pad{};
    return sceCtrlPeekBufferPositive(0,&pad,1)>0?pad.buttons:0;
}
struct Screen {
    PsvDebugScreenFont* original=nullptr;
    PsvDebugScreenFont* large=nullptr;
    bool title(const char* label) {
        if(!original) {
            if(psvDebugScreenInit()<0)return false;
            original=psvDebugScreenGetFont();
            large=psvDebugScreenScaleFont2x(original);
            if(large)psvDebugScreenSetFont(large);
        }
        psvDebugScreenClear(0x091629);
        psvDebugScreenSetFgColor(0x6dd9fb);
        psvDebugScreenPuts("\n    NEED FOR SPEED  /  HIGH STAKES\n\n");
        psvDebugScreenSetFgColor(0xffd342);
        psvDebugScreenPrintf("    %s\n\n",label);
        psvDebugScreenSetFgColor(0xf9fcff);
        return true;
    }
    unsigned choose(unsigned mask)const {
        if(!original)return 0;
        unsigned last=buttons();
        for(;;) {
            sceDisplayWaitVblankStart();
            const unsigned now=buttons();
            if(unsigned hit=now&~last&mask)return hit;
            last=now;
        }
    }
    void message(const char* label,const char* detail) {
        if(title(label)) {
            psvDebugScreenPrintf("    %s\n\n    [O] Continue\n",detail);
            choose(SCE_CTRL_CIRCLE);
        }
    }
    void close() {
        if(!original)return;
        psvDebugScreenSetFont(original);
        if(large) {std::free(large->glyphs);std::free(large);}
        psvDebugScreenFinish();
        original=large=nullptr;
    }
    ~Screen() {close();}
};
}
