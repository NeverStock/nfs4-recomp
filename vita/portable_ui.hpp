#pragma once
#include "direct_commands.hpp"
#include "portable_atlas.hpp"
#include "../shared/graphics/display_options.hpp"

namespace nfs4vita::direct::ui {
enum class Atlas { Font, Menu, Hud, Dial, Labels, Extras, Radar, Prompt, Controller, Map };

struct Grid {
    int x,y,w,h,columns,count;
};
// tools/portable-ui bakes a two-texel gutter into every cell. The same
// subrectangle works for a full tile, reversed UVs and partial HUD windows.
#include "portable_layout.hpp"

inline int font_index(int code,int space_width){
    int face=space_width==6?0:space_width==9?1:(space_width==3||space_width==5)?2:-1;
    if(face<0||code<33||code>126)return -1;
    int index=96*face+code-32;
    return (glyphs[index/8] & (1u<<(index%8)))?index:-1;
}

inline bool tile(Draw& d,Atlas type,int index,float u0=0,float v0=0,float u1=1,float v1=1){
    const auto& grid=grids[unsigned(type)];
    if(unsigned(index)>=unsigned(grid.count)||d.count!=4)return false;
    const int x=grid.x+(index%grid.columns)*grid.w+2;
    const int y=grid.y+(index/grid.columns)*grid.h+2;
    for(unsigned i=0;i<4;++i){
        d.v[i].u=x+(i&1?u1:u0)*(grid.w-4);
        d.v[i].v=y+(i&2?v1:v0)*(grid.h-4);
    }
    d.state.ui_atlas=type==Atlas::Map?2:1;
#ifdef __SWITCH__
    if(type==Atlas::Font)d.state.ui_atlas=font_atlas;
#endif
    return true;
}
}
