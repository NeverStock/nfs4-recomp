#include "game.hpp"
#ifdef NFS4_DIRECT_DRAWS
#include "direct_commands.hpp"
#include "hud.hpp"
#include "portable_prompts.hpp"
#include "portable_hud.hpp"
#include "../shared/graphics/ui_sampling.hpp"

namespace nfs4vita::direct {
static void align_tile(Vertex* p){
    // HUD and menu shapes combine inclusive texel centres with exclusive edges, even
    // within a single nine-slice. Preserve the centres for a one-to-one span.
    // Mirrored edges must move in the opposite direction.
    using nfs4::graphics::UiSampling;
    if(p[0].x==p[2].x&&p[1].x==p[3].x&&p[0].y==p[1].y&&p[2].y==p[3].y&&
       p[0].u==p[2].u&&p[1].u==p[3].u&&p[0].v==p[1].v&&p[2].v==p[3].v){
        const float du=UiSampling::TileBias(p[1].x-p[0].x,p[1].u-p[0].u);
        const float dv=UiSampling::TileBias(p[2].y-p[0].y,p[2].v-p[0].v);
        for(int i=0;i<4;++i){p[i].u+=du;p[i].v+=dv;}
    }
}
// Match MenuArt.Apply by descriptor, not by texture coordinates. Atlas slots
// are reused by cars and background pictures as the front end changes screens.
static int menu_tile(Memory& m,u32 shape){
    if(!shape)return -1;
    const u32 help=m.ReadU32(prompts::help_shapes),offset=shape-help;
    if(help&&offset<59*32&&offset%32==0){
        constexpr signed char cells[]={
            -1,10,11,13,12,14,15,16,0,1,0,1, -1,-1,-1,-1,-1,-1,-1,-1,
            -1,6,-1,-1,-1,-1,-1,-1,-1,-1, 17,18,19,17,-1,-1,-1,-1,7,20,
            21,23,24,25,26,27,4,5,20,21,22,28,29,-1,-1,-1,-1,2,3
        };
        static_assert(sizeof(cells)==59);
        return cells[offset/32];
    }
    const u32 screen=m.ReadU32(0x80051c54),n=shape-screen;
    if(!screen||n>271*32||n%32)return -1;
    const int w=m.ReadU16(shape+16),h=m.ReadU16(shape+18);
    switch(n/32){
    case 0:case 56:return w==6&&h==12?8:-1;
    case 39:case 40:return w==3&&h==5?9:-1;
    case 270:case 271:return w==7&&h==6?2+int(n/32)-270:-1;
    default:return -1;
    }
}
void MenuShape(Memory& m,Vertex* p,Material mat,u32 shape){
    for(int i=0;i<4;++i){p[i].x=coord(int(p[i].x));p[i].y=coord(int(p[i].y));}
    align_tile(p);
    auto draw=polygon(p[0],p[1],p[2],p[3],mat.SemiTrans);
    texture(draw,mat.Clut,mat.TPage);
    draw.state.raw=mat.RawTexture;
    if(!prompts::menu(m,draw,shape)&&hud::enabled()){
        const int cell=menu_tile(m,shape);
        if(cell>=0)ui::tile(draw,ui::Atlas::Menu,cell);
    }
    queue(m,draw);
}
// The card screen uses its own textured rectangle, including a palette
// reference that may point to another shape in the icon animation.
void MemoryCardIcon(Cpu& c,Memory& m){
    const u32 shape=c.A1,origin=m.ReadU32(shape+12);
    const int x=int16_t(c.A2),y=int16_t(c.A3);
    const int right=x+int16_t(m.ReadU16(c.SP+16)),bottom=y+int16_t(m.ReadU16(c.SP+20));
    const u32 tint=u8(128-m.ReadU16(c.SP+24))*0x010101u;
    const int u=(origin&63)*4,v=(origin>>16)&255;
    const int u1=u+m.ReadU16(shape+4),v1=v+m.ReadU16(shape+6);
    const u16 page=((m.ReadU8(shape)&3)<<7)|((origin>>6)&15)|((origin>>20)&16)|((origin>>14)&2048);
    c.A0=shape;
    nfs4_shapetoclutid(c,m);
    auto draw=polygon(point(x,y,tint,u,v),point(right,y,tint,u1,v),
                      point(x,bottom,tint,u,v1),point(right,bottom,tint,u1,v1),true);
    texture(draw,u16(c.V0),page);
    queue(m,draw);
}
void MenuQuad(Cpu& c,Memory& m,bool shaded,bool transparent){
    const u32 sp=c.SP;
    int l=shaded?c.A0:c.A1,t=shaded?c.A1:c.A2;
    int r=l+(shaded?c.A2:c.A3),b=t+(shaded?c.A3:m.ReadU32(sp+16));
    int copies=!transparent?1:shaded?int(m.ReadU32(sp+16)):int16_t(m.ReadU16(sp+20));
    auto draw=rectangle(l,t,r,b,shaded?m.ReadU32(sp+(transparent?20:16)):c.A0,transparent);
    if(shaded)for(int i=1;i<4;++i)SetColor(draw.v[i],m.ReadU32(sp+(transparent?20:16)+4*i));
    for(int i=0;i<copies;++i){if(transparent)Interrupts_Poll(c,m);queue(m,draw);}
}
static void blend(Memory& m,u32 mode){queue(m,page(0x110|((mode&3)<<5)));}
void MenuBlend(Cpu& c,Memory& m){blend(m,c.A0);}
void MenuSubtractiveBox(Cpu& c,Memory& m){
    auto d=rectangle(c.A0,c.A1,c.A0+c.A2,c.A1+c.A3,0,true);
    for(int i=0;i<4;++i)SetColor(d.v[i],m.ReadU32(c.SP+16+4*i));
    queue(m,d);blend(m,2);
}
void MenuDropShadow(Cpu& c,Memory& m){
    for(u32 a=0x80051fb8;a<0x80051ff8;a+=16){
        Interrupts_Poll(c,m);
        Draw d;d.state.semi=true;
        for(int i=0;i<4;++i)d.v[i]=packed(m.ReadU32(a+4*i),i<2?0x808080:0);
        queue(m,d);
    }
    blend(m,2);
}
void TvBar(Cpu& c,Memory& m,int h){
    int x=int16_t(m.ReadU16(c.S0+20)),y=int16_t(c.T1);
    queue(m,rectangle(x,y,x+int16_t(m.ReadU16(c.S0+24)),y+h,0xa0a0a,true));
}
void MenuClip(Cpu& c,Memory& m){
    Draw d;d.kind=Kind::Clip;
    auto& s=d.state;
    s.l=int16_t(m.ReadU16(c.A1));s.t=int16_t(m.ReadU16(c.A1+2));
    s.r=s.l+int16_t(m.ReadU16(c.A1+4))-1;s.b=s.t+int16_t(m.ReadU16(c.A1+6))-1;
    queue(m,d);
}
void MenuSliderTile(Memory& m,SliderTile tile,u32 tint){queue(m,rectangle(tile.l,tile.t,tile.r,tile.b,tint));}
void MenuRectEdges(Cpu& c,Memory& m){
    int x=int16_t(m.ReadU16(c.A0)),y=int16_t(m.ReadU16(c.A0+2))+1;
    int w=int16_t(m.ReadU16(c.A0+4)),b=y+int16_t(m.ReadU16(c.A0+6))-1;
    int edge=w>>3,r=x+w-2;
    for(int i=0;i<2;++i){
        Interrupts_Poll(c,m);
        int a=i?r:x+2,z=i?r-edge:x+edge;
        const bool cover=UiRules::ScrollCover(z-a,b-y,Display_RaceActive);
        a=UiRules::ScrollOuter(a,z,cover);
        const int inset=UiRules::ScrollInset(cover);
        const u32 tint=UiRules::ScrollTint(cover);
        queue(m,polygon(point(a,y+inset,tint),point(z,y,0),point(a,b-inset,tint),point(z,b,0),true));
    }
    blend(m,2);
}
void TrackVideo(Cpu& c,Memory& m){
    u32 color=int16_t(m.ReadU16(c.S7+0x70))*0x010101u;
    for(int i=0;i<2;++i){
        const int x=UiRules::VideoX(i),r=UiRules::VideoX(i+1);
        const int t=UiRules::VideoY(false),b=UiRules::VideoY(true);
        const int u=UiRules::VideoU(i,false),ur=UiRules::VideoU(i,true);
        const int v=UiRules::VideoV(c.S6,false),vb=UiRules::VideoV(c.S6,true);
        auto d=polygon(point(x,t,color,u,v),point(r,t,color,ur,v),
                       point(x,b,color,u,vb),point(r,b,color,ur,vb),true);
        texture(d,0,UiRules::VideoPage(i));queue(m,d);
    }
}

static Draw sprite_quad(int x,int y,int w,int h,u32 tint,u32 uv,u32 identity=0){
    auto a=packed(0,tint,uv);
    a.x=coord(x);a.y=coord(y);
    auto d=polygon(a,a,a,a,true);
    d.sprite=true;d.identity=identity;
    // The map and its markers must use the same view anchor. A zero here
    // would centre the markers while their background is right-aligned.
    d.side=identity||!anchor?2:anchor;
    texture(d,uv>>16,0);d.state.raw=(tint&0x1000000)!=0;
    for(int i=0;i<4;++i){
        if(i&1){d.v[i].x+=w;d.v[i].u+=w;}
        if(i&2){d.v[i].y+=h;d.v[i].v+=h;}
    }
    return d;
}
void add_sprite(Memory& m,int x,int y,int w,int h,u32 tint,u32 uv,u32 identity){
    queue(m,sprite_quad(x,y,w,h,tint,uv,identity));
}
static hud::Markers markers;
static void icon(Cpu& c,Memory& m,u32 index,int x,int y,u32 tint,bool marker=false){
    u32 shape=hud::templates+index*20;
    int w=m.ReadU16(shape+16),h=m.ReadU16(shape+18);
    c.V1=int16_t(w);c.V0=u32(h)<<16|c.V1;
    if(prompts::race(m,index,x,y,w,h,tint))return;
    auto d=sprite_quad(x,y,w,h,tint,m.ReadU32(shape));
    if(hud::enabled()){
        auto art=hud::artwork(int(index));
        if(art&&ui::tile(d,art.atlas,art.cell)&&marker){
            hud::Point p;
            if(markers.center(c,m,p))for(int i=0;i<4;++i){
                d.v[i].x=p.x+(i&1?.5f:-.5f)*w;
                d.v[i].y=p.y+(i&2?.5f:-.5f)*h;
            }
        }
    }
    queue(m,d);
}
void HudSprite(Cpu& c,Memory& m){icon(c,m,c.A0,c.A1,c.A2,c.A3);}
void DrawMarker(Cpu& c,Memory& m){icon(c,m,c.A1,c.A2,c.A3,m.ReadU32(c.SP+16),true);}
void FontGlyph(Cpu& c,Memory& m){
    if(prompts::inline_hint(c,m))return;
    u32 a=m.ReadU32(c.SP+20),tint=m.ReadU32(c.GP+0x1308);
    int v=UiRules::GlyphRow(m.ReadU32(c.A2+12),m.ReadU32(c.SP+16),false);
    auto d=sprite_quad(c.A0,c.A1,m.ReadU8(a+2),m.ReadU8(a+3),tint,u8(c.A3)|(u8(v)<<8)|(u32(m.ReadU16(c.GP+0x1310))<<16));
    if(hud::enabled())ui::tile(d,ui::Atlas::Font,ui::font_index(m.ReadU16(a),m.ReadU8(c.GP+0x1312)));
    queue(m,d);
    c.V0=(tint>>24)|2;
}
void ReflectedFontGlyph(Cpu& c,Memory& m){
    u32 a=m.ReadU32(c.SP+20),loc=m.ReadU32(c.A2+12),color=m.ReadU32(0x8013eb44);
    int l=c.A0,w=m.ReadU8(a+2),h=m.ReadU8(a+3),b=UiRules::GlyphReflection(c.A1,int8_t(m.ReadU8(a+10)));
    int u=c.A3,v=UiRules::GlyphRow(loc,m.ReadU32(c.SP+16),true);
    auto d=polygon(point(l,b+h,color,u,v),point(l+w,b+h,color,u+w,v),point(l,b,color,u,v+h),point(l+w,b,color,u+w,v+h));
    texture(d,m.ReadU16(0x8013eb4c),UiRules::GlyphPage(loc,m.ReadU8(c.A2)));
    if(hud::enabled())ui::tile(d,ui::Atlas::Font,ui::font_index(m.ReadU16(a),m.ReadU8(c.GP+0x1312)));
    queue(m,d);
}
static void shape(Memory& m,u32 a,int x,int y,u32 tint,u32 bottom,bool shaded,int mirror=0,hud::Artwork art={}){
    int r=x+int16_t(m.ReadU16(a+16)),b=y+int16_t(m.ReadU16(a+18));
    if(mirror)std::swap(x,r);
    x+=UiRules::MirrorShift(mirror);r+=UiRules::MirrorShift(mirror);
    auto d=textured(m,a,x,y,r,b,tint,shaded);
    if(mirror==1)for(int i:{1,3})d.v[i].u=UiRules::MirrorU(int(d.v[i].u),mirror);
    // E.g. the 48x48 minimap ends at the first texel of the next tile.
    // Translate its exclusive UV edges before calculating the sampled area.
    align_tile(d.v);
    SetColor(d.v[2],bottom);SetColor(d.v[3],bottom);
    d.state.raw=shaded&&(tint&0x1000000);
    if(anchor)d.side=anchor;
    if(hud::enabled()){
        if(!art)art=hud::artwork(hud::descriptor(a));
        if(art)ui::tile(d,art.atlas,art.cell);
    }
    queue(m,d);
}
void HudShape(Cpu& c,Memory& m,bool shaded){
    shape(m,c.A0,c.A1,c.A2,c.A3,c.A3,shaded);
    c.V0=m.ReadU32(c.A0+12);
}
void HudSpeedDigit(Cpu& c,Memory& m){
    c.T8=m.ReadU32(c.SP+32);
    shape(m,c.A1,c.A2,c.A3,m.ReadU32(c.SP+16),c.T8,true);
    c.V0=m.ReadU32(c.A1+12);
}
void HudClockDigit(Cpu& c,Memory& m){shape(m,c.A1,c.A2,c.A3,m.ReadU32(c.SP+16),c.S4,true);}
void HudPauseArrow(Cpu& c,Memory& m){
    const u32 tint=m.ReadU32(c.SP+16);
    shape(m,c.A1,c.A2,c.A3,tint,tint,true);
}
void TexturePage(Memory& m,u16 mode){queue(m,page(mode));}
void HudTexturePage(Cpu& c,Memory& m){TexturePage(m,(c.A0+2)&15);c.V0=0;}
void HudPanel(Cpu& c,Memory& m){
    int l=c.A1,t=c.A2,r=l+c.A3,b=t+m.ReadU32(c.SP+16);
    auto d=rectangle(l,t,r,b,m.ReadU32(c.SP+20),c.A0!=0);
    d.v[0].x+=int8_t(m.ReadU8(c.SP+24));d.v[1].x+=int8_t(m.ReadU8(c.SP+28));
    d.side=anchor;queue(m,d);
}
void HudWingmanPanel(Cpu& c,Memory& m){
    auto d=rectangle(c.A2,c.A3,c.A2+m.ReadU32(c.SP+16),c.A3+m.ReadU32(c.SP+20),m.ReadU32(c.SP+24),c.A1!=0);
    d.side=anchor;queue(m,d);
}
// The game animates tint, position and UVs in these persistent HUD elements.
// No link, length or opcode is stored in them.
bool TryDefineSprite(Cpu& c,Memory& m){
    u32 e=c.A0,a=hud::templates+c.A1*20;
    m.WriteU32(e+4,m.ReadU32(c.SP+16)&0x1ffffff);m.WriteU32(e+8,(c.A3<<16)|c.A2);
    m.WriteU32(e+12,m.ReadU32(a));
    c.V1=int16_t(m.ReadU16(a+16));c.V0=(u32(m.ReadU16(a+18))<<16)|c.V1;
    m.WriteU32(e+16,c.V0);return true;
}
void DefinePanel(Cpu& c,Memory& m,bool shaded){
    u32 e=c.A0,l=c.A2,t=c.A3<<16,r=l+m.ReadU32(c.SP+16),b=(c.A3+m.ReadU32(c.SP+20))<<16;
    m.WriteU32(e+4,(m.ReadU32(c.SP+24)&0xffffff)|(c.A1?0x2000000:0));
    c.V0=r|t;c.V1=l|t;
    u32 xy[]={c.V1,c.V0,l|b,r|b};
    for(int i=0;i<4;++i){
        if(shaded&&i)m.WriteU32(e+4+8*i,m.ReadU32(c.SP+24+4*i));
        m.WriteU32(e+8+i*(shaded?8:4),xy[i]);
    }
}
void Sprite(Cpu& c,Memory& m,u32 e){
    const auto xy=m.ReadU32(e+8),uv=m.ReadU32(e+12),tint=m.ReadU32(e+4);
    const int x=int16_t(xy),y=int16_t(xy>>16);
    const int w=m.ReadU16(e+16)&1023,h=m.ReadU16(e+18)&511;
    const int slot=hud::sprite_slot(m,c.GP,e);
    auto d=sprite_quad(x,y,w,h,tint,uv,e+4);
    if(hud::enabled()){
        auto art=hud::element(m,slot,uv,w,h);
        if(art&&ui::tile(d,art.atlas,art.cell)){
            // The HD camera artwork already has a transparent number window.
            // The gauge opening follows the live digit slot for each player.
            if(slot==1){
                const u32 digit=e+40*20;
                const int l=int16_t(m.ReadU16(digit+8))-x,t=int16_t(m.ReadU16(digit+10))-y;
                const int r=l+m.ReadU16(digit+16),b=t+m.ReadU16(digit+18);
                if(l>0&&t>0&&l<r&&t<b&&r<w&&b<h){
                    auto part=[&](int x0,int y0,int x1,int y1){
                        auto tile=sprite_quad(x+x0,y+y0,x1-x0,y1-y0,tint,uv,e+4);
                        ui::tile(tile,art.atlas,art.cell,float(x0)/w,float(y0)/h,float(x1)/w,float(y1)/h);
                        queue(m,tile);
                    };
                    part(0,0,w,t);part(0,b,w,h);
                    part(0,t,l,b);part(r,t,w,b);
                    return;
                }
            }
            queue(m,d);
            return;
        }
    }
    // Replay sprite 54 is the camera housing. Sprite 57 fills the number
    // window, with its own palette and highlight. Give the four sides
    // independent clamp edges so filtering cannot bleed into the window.
    if(slot==54){
        const u32 digit=e+3*20;
        const int l=int16_t(m.ReadU16(digit+8))-x,t=int16_t(m.ReadU16(digit+10))-y;
        const int r=l+m.ReadU16(digit+16),b=t+m.ReadU16(digit+18);
        if(l>0&&t>0&&l<r&&t<b&&r<w&&b<h){
            auto part=[&](int dx,int dy,int width,int height){
                u32 tile=(uv&0xffff0000u)|u8(uv+dx)|(u32(u8((uv>>8)+dy))<<8);
                add_sprite(m,x+dx,y+dy,width,height,tint,tile,e+4);
            };
            part(0,0,w,t);part(0,b,w,h-b);
            part(0,t,l,b-t);part(r,t,w-r,b-t);
            return;
        }
    }
    queue(m,d);
}
void Panel(Cpu& c,Memory& m,u32 e,bool shaded,bool clock){
    Draw d;
    d.side=clock?(m.ReadU32(c.GP+0x13e0)?-1:m.ReadU32(0x8011486c)>1?0:1):-1;
    d.state.semi=m.ReadU32(e+4)&0x2000000;
    for(int i=0;i<4;++i)d.v[i]=packed(m.ReadU32(e+8+i*(shaded?8:4)),m.ReadU32(e+4+(shaded?8*i:0)));
    queue(m,d);
}
bool TryRenderMap(Cpu& c,Memory& m){
    const u32 id=c.A0,player=c.S3;
    if(!OwnsView(m,id))return false;
    begin_hud(c,m,id);c.A0=player;
    markers.mirror=m.ReadU32(0x801144d0)!=0;
    markers.course=false;
    markers.radar={};
    if(m.ReadU32(0x801144a4+player*0xb4+0x450)==1){
        markers.course=hud::enabled()&&markers.route.prepare(m,c.GP);
        nfs4_Hud_BuildMapMarkers__Fi(c,m);
        shape(m,UiRules::MapShape(),0,0,0x808080,0x808080,true,markers.mirror?2:0,
              markers.course?hud::Artwork{ui::Atlas::Map,0}:hud::Artwork{});
    }else{
        if(hud::enabled())markers.radar.read(m,player,markers.mirror);
        nfs4_Hud_BuildRadar__Fi(c,m);
        u32 a=UiRules::RadarShape(c.V0);
        const int width=int16_t(m.ReadU16(a+16));
        hud::Artwork radar;
        if(width==23&&m.ReadU16(a+18)==48)radar={ui::Atlas::Radar,c.V0==1?0:1};
        shape(m,a,0,0,0x808080,0x808080,true,0,radar);
        shape(m,a,width,0,0x808080,0x808080,true,1,radar);
    }
    TexturePage(m,3);finish_hud();return true;
}
bool TryRenderTach(Cpu& c,Memory& m){
    const u32 id=c.A0,player=c.S1;
    if(!OwnsView(m,id))return false;
    begin_hud(c,m,id);c.A0=player;
    nfs4_DashHUD_HUDCalc__Fi(c,m);
    c.A0=player;nfs4_Hud_BuildTach__Fi(c,m);
    TexturePage(m,3);finish_hud();return true;
}
void TachNeedle(Cpu& c,Memory& m){
    const int a=c.FP;
    u32 tint=m.ReadU32(c.SP+40),dial=c.S0;
    // Capture the direction before the guest's two base-angle calls reuse
    // the trigonometric scratch fields. Keep dial and needle in phase.
    float dx=int(c.S7),dy=int(c.S4);
    auto scale=[&](int off){return int(m.ReadU32(c.SP+off))/65536.f;};
    auto face=sprite_quad(0,0,28,28,0x808080,dial);
    bool hd=false;
    if(hud::enabled()){
        const float x=29*scale(28),y=29*scale(24);
        hd=ui::tile(face,ui::Atlas::Dial,0,(29+x)/86,(29+y)/86,(57+x)/86,(57+y)/86);
        if(hd){dx=x;dy=y;}
    }
    auto needle=[&](bool tip){
        if(!hd)return point(UiRules::Needle(int(m.ReadU32(c.SP+28)),tip),
                            UiRules::Needle(int(m.ReadU32(c.SP+24)),tip),tint);
        auto v=point(0,0,tint);
        v.x=14+(tip?10:-32)*scale(28);v.y=14+(tip?10:-32)*scale(24);
        return v;
    };
    auto base=[&](int angle){
        c.A0=angle;c.A1=c.SP+24;c.A2=c.SP+28;nfs4_fixedsincos(c,m);
        return needle(false);
    };
    auto p=needle(true);
    auto l=base(UiRules::NeedleBaseAngle(a,false)),r=base(UiRules::NeedleBaseAngle(a,true));
    queue(m,triangle(p,l,r));
    SetColor(p,UiRules::NeedleHighlight(tint));
    auto start=p;start.x=14-dx;start.y=14-dy;
    queue(m,line(start,p,true));
    for(auto v:{&p,&l,&r}){SetColor(*v,0);v->y+=2;}
    queue(m,triangle(p,l,r));
    queue(m,face);
}
}
#endif
