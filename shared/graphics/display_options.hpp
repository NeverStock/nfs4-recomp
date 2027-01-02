#pragma once
#include "race_options.hpp"

namespace nfs4::graphics {
// The front end owns these preferences. Render jobs receive a snapshot of the selected filter.
struct DisplayOptions {
    bool modern_ui=true,smooth_ui=true,hd_ui=true;
    bool stretch_menu=false,wide_hud=true;
    bool smooth_movies=true,stretch_movies=false,linear_3d=true;
    unsigned aa=0;
#ifdef __SWITCH__
    // Keep legacy configurations at native resolution until the user opts in.
    unsigned upscaler=0,upscale_quality=1;
#endif

    bool use_full_width(bool wide,bool movie) const {
        return wide||(movie?stretch_movies:stretch_menu);
    }
};
inline DisplayOptions display;

// Handheld Game Options > Driving shares the launcher's preferences file.
// Leave the original control presets and per-player camera data intact.
struct DrivingOptions {
    bool modern=false,chase=false;
    int vibration[4]={-1,-1,-1,-1}; // Effects P1/P2, Impact P1/P2. -1 keeps the game setting.
};
inline DrivingOptions driving;
void save_driving();

// Query with (-1,0), or adjust the indexed row with -1/+1. Return the
// number of LABEL|VALUE rows actually written into the caller's buffer.
unsigned graphics_options(int index,int delta,char (*rows)[32],unsigned capacity);
}
