#pragma once

namespace nfs4vita::direct::ui {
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
