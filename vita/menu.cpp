#include "game.hpp"
#include "frontend_profile.hpp"
#include "platform.hpp"

namespace nfs4vita {
namespace {
u32 movie=0;
int bank=-1;
}
u32 MainMenuWall_NextAngle(u32 angle){
#if defined(__vita__) && defined(NFS4_DIRECT_DRAWS)
    if(front_profile::mode)++front_profile::wall;
#endif
    static u32 last_turn=0;
    const u32 now=vblank_count(),fields=now-last_turn;
    last_turn=now;
    // Each pair of display fields advances by three units. On a late
    // frame consume the odd step as well. Ignore loads and suspend gaps.
    const u32 steps=fields<=4?fields:1;
    return angle+3*(steps/2)+(steps%2?(angle%3==0?1u:2u):0u);
}
void MainMenuWall_BeginMovie(u32 handle){
    movie=handle;bank=-1;
}
void MainMenuWall_FrameDecoded(u32 handle,u32 y){if(handle&&handle==movie)bank=int(y);}
void MainMenuWall_SetMovieRegion(Memory& m,u32 uv,int col,int row,int cols,int rows){
    if(cols<=0 || rows<=0)return;
    int x=80*col/cols,y=80*row/rows;
    m.WriteU8(uv,x);m.WriteU8(uv+1,y);m.WriteU8(uv+2,80*(col+1)/cols-x);m.WriteU8(uv+3,80*(row+1)/rows-y);
}
void MainMenuWall_DrawTile(Cpu& c,Memory& m){
    const u32 tile=c.A0;
    const auto flags=m.ReadU16(tile+8);
    if(!(flags&0x20))return front_DrawTV__FR9tTVConfig(c,m);
    const auto v=m.ReadU8(tile+29);
    // Keep the fade running without sampling a previous movie's bank.
    if(bank<0)m.WriteU16(tile+8,flags|0x10);
    else m.WriteU8(tile+29,v+bank);
    front_DrawTV__FR9tTVConfig(c,m);
    m.WriteU16(tile+8,flags);
    m.WriteU8(tile+29,v);
}
}
