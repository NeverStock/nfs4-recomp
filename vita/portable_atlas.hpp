#pragma once

namespace nfs4vita::direct::ui {
#ifdef __SWITCH__
inline constexpr unsigned font_atlas=3;
inline constexpr int font_cell=76, font_columns=16, font_rows=18;
inline constexpr int font_width=font_columns*font_cell, font_height=font_rows*font_cell;
bool font_pixels(unsigned char* mask);
#endif
inline constexpr int sheet_size=1024, map_size=196;
inline constexpr int atlas_size(unsigned id){
    return id==1?sheet_size:id==2?map_size:0;
}
// The reader owns revision and resets it when recreating its GPU texture.
// An upload always consumes a full, square, straight-alpha RGBA8 image.
using Upload=void (*)(const unsigned char*,int);
bool atlas_pixels(unsigned id,unsigned& revision,Upload upload);
bool map_pixels(const unsigned char* pixels,int width);
}
