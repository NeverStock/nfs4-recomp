#pragma once
#include "direct_draw.hpp"
#include "../shared/graphics/ui_rules.hpp"
#include "precision.hpp"
#include <algorithm>
#include <cmath>
#include <array>

namespace nfs4vita::direct {
enum class Kind : u8 { Geometry, Page, Window, Clip, View, Mask };
struct Draw {
    Vertex v[4]{};
    Style state{};
    Kind kind=Kind::Geometry;
    u8 count=4;
    bool sprite=false,after=false,additive=false;
    int side=2;
    u32 identity=0;
};
using nfs4::graphics::UiRules;
inline int coord(int n){return UiRules::Coordinate(n);}
inline Vertex point(int x,int y,u32 color,int u=0,int v=0){
    Vertex p;
    p.x=coord(x);p.y=coord(y);p.u=u8(u);p.v=u8(v);
    SetColor(p,color);
    return p;
}
inline Vertex packed(u32 xy,u32 color,u16 uv=0){return point(xy,xy>>16,color,uv,uv>>8);}
inline Draw polygon(Vertex a,Vertex b,Vertex c,Vertex d,bool semi=false){
    Draw draw{{a,b,c,d}};
    draw.state.semi=semi;
    return draw;
}
inline Draw rectangle(int l,int t,int r,int b,u32 color,bool semi=false){
    return polygon(point(l,t,color),point(r,t,color),point(l,b,color),point(r,b,color),semi);
}
inline Draw triangle(Vertex a,Vertex b,Vertex c,bool semi=false){
    auto d=polygon(a,b,c,{},semi);d.count=3;return d;
}
inline Draw line(Vertex a,Vertex b,bool semi=false){
    auto d=polygon(a,b,{},{},semi);d.count=2;return d;
}
inline Draw page(u32 value){
    Draw d;d.kind=Kind::Page;d.state.page=value;return d;
}
inline void texture(Draw& d,u16 palette,u16 tpage){
    d.state.tex=true;d.state.clut=palette;d.state.page=tpage;
}
inline void texture(Draw& d,Memory& m,u32 shape){
    texture(d,m.ReadU16(shape+2),m.ReadU16(shape+6));
}
inline Vertex texpoint(Memory& m,u32 uv,int x,int y,u32 tint){
    return point(x,y,tint,m.ReadU8(uv),m.ReadU8(uv+1));
}
inline Draw textured(Memory& m,u32 shape,int x,int y,int r,int b,u32 tint,bool semi=true){
    auto d=polygon(texpoint(m,shape,x,y,tint),texpoint(m,shape+4,r,y,tint),
                   texpoint(m,shape+8,x,b,tint),texpoint(m,shape+12,r,b,tint),semi);
    texture(d,m,shape);return d;
}
Vertex projected(int reg,u32 color,u16 uv=0);
Vertex projected(Memory&,u32 address,u32 color,u16 uv=0);
// Capture the live projection and texture data before the strip worker
// reuses its slot. The active draw environment belongs to the sorted pass.
struct TyreQuad {
    TyreVertex point[4];
    u32 color[2];
    u16 uv[4],page,clut;
};
void queue_tyre(Memory&,u32 depth,const TyreQuad&);
// Vertices must have owner zero. Complete the draw before adding another.
Draw& effect_command(Memory&,u32 depth,bool after=true);
void queue(Memory&,const Draw&,u32 depth=0,bool after=false);
void enqueue(u32 address,const Draw&);
void add_sprite(Memory&,int,int,int,int,u32,u32,u32 identity=0);
extern int anchor;
extern bool horizon;
void begin_hud(Cpu&,Memory&,u32);
void finish_hud();
void merge_group(u32,u32);
// A menu triangle is indivisible at a given depth. Its two layers share
// positions, and the texture window changes bracket the reflection only.
struct PreviewFace {
    struct Point {float x,y,q;} points[3];
    struct Layer {u32 color;u16 palette,page;u8 uv[6];} paint,glint;
    struct Mode {u16 page;u8 um,vm,uo,vo;bool window;} setup,restore;
    bool semi,reflect;
};
#if defined(__vita__) && defined(NFS4_INDEPENDENT_SIM)
bool begin_materials();
void collect_materials(const PreviewFace&);
void finish_materials();
#endif
PreviewFace& preview_face(u32 base,u32 depth,bool reflect);
void car_face(Memory&,u32,u32,const Draw&);
}
