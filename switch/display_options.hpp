#pragma once

namespace nfs4switch {
// The Switch front end and GLES submitter run on the same thread.
struct DisplayOptions {
    bool smooth_ui=true,stretch_menu=false,wide_hud=true;
    bool smooth_movies=true,stretch_movies=false,linear_3d=true;

    bool use_full_width(bool wide,bool movie) const {
        return wide||(movie?stretch_movies:stretch_menu);
    }
};
inline DisplayOptions display;

// Query with (-1,0), or adjust the indexed row with -1/+1. Return the
// number of LABEL|VALUE rows actually written into the caller's buffer.
unsigned graphics_options(int index,int delta,char (*rows)[32],unsigned capacity);
}
