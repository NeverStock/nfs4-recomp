#pragma once
#include "portable_ui.hpp"
#include "runtime.hpp"
#include "../shared/graphics/display_options.hpp"
#include "../shared/graphics/ui_rules.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>
#include <new>

namespace nfs4vita::direct::hud {
using ui::Atlas;
using nfs4::graphics::UiRules;
inline bool enabled(){
    const auto& options=nfs4::graphics::display;
    return options.modern_ui&&options.smooth_ui&&options.hd_ui;
}
struct Artwork {
    Atlas atlas=Atlas::Hud;
    int cell=-1;
    explicit operator bool()const{return cell>=0;}
};

// The template number, persistent sprite slot and atlas cell are independent.
// These IDs match HudArt, HudExtras and HudLabels in the desktop renderer.
inline constexpr u32 templates=0x80111f5c;
inline int descriptor(u32 address){
    const u32 offset=address-templates;
    return offset<175*20&&offset%20==0?int(offset/20):-1;
}
#include "portable_hud_layout.hpp"
static_assert(sizeof(template_art)/sizeof(template_art[0])==175);
inline Artwork artwork(int id){
    return unsigned(id)<175?template_art[id]:Artwork{};
}

inline int sprite_slot(Memory& m,u32 gp,u32 element){
    for(u32 offset:{0x18d4u,0x18d8u}){
        u32 start=m.ReadU32(gp+offset),relative=element-start;
        if(start&&relative<0x80cu&&relative%20==0)return int(relative/20);
    }
    return -1;
}
inline Artwork element(Memory& m,int slot,u32 uv,int w,int h){
    if(slot<0||w<=0||h<=0)return {};
    if(slot>=12&&slot<=36){
        int code=-1;
        if(w==3&&h==5)code=':';
        else if(w==2&&h==3)code='.';
        else if(w==11&&h==11&&slot==21)code='/';
        else if(w==10&&h==9){
            for(int i=0;i<10;++i)
                if(m.ReadU32(0x80111f34u+4*i)==uv){code='0'+i;break;}
        }
        return {Atlas::Font,code<0?-1:ui::font_index(code,3)};
    }
    // Resolve changing digits, badges, camera number and playback speed from
    // the live template. Fall back to the game texture on an unknown layout.
    auto match=[&](int first,int last){
        for(int id=first;id<=last;++id){
            const u32 a=templates+20*id;
            if(m.ReadU32(a)==uv&&m.ReadU16(a+16)==w&&m.ReadU16(a+18)==h)return artwork(id);
        }
        return Artwork{};
    };
    switch(slot){
    case 0:return match(77,77);
    case 1:return match(128,128);
    case 4:case 6:case 8:return match(105,107);
    case 5:case 7:case 9:case 11:return match(123,127);
    case 10:return match(118,119);
    case 37:return match(44,53);
    case 38:return match(71,71);
    case 39:return match(54,59);
    case 40:return match(62,62);
    case 49:return match(26,26);
    case 50:return match(27,27);
    case 51:case 52:case 55:return match(108,111);
    case 53:return match(63,63);
    case 54:return match(0,0);
    case 56:return match(114,117);
    case 57:return match(1,13);
    case 67:case 68:return match(20,22);
    case 69:case 70:return match(24,25);
    }
    if(slot>=41&&slot<=48)return match(slot-13,slot-13);
    if(slot>=63&&slot<=66)return match(slot-49,slot-49);
    return {};
}

struct Point {
    float x=0,y=0;
    Point operator-(Point b)const{return {x-b.x,y-b.y};}
    Point operator+(Point b)const{return {x+b.x,y+b.y};}
    Point operator*(float k)const{return {x*k,y*k};}
    float dot(Point b)const{return x*b.x+y*b.y;}
    float squared()const{return dot(*this);}
};
struct Radar {
    int x=0,z=0;
    Point across,along;
    void read(Memory& m,u32 player,bool mirror){
        *this={};
        const u32 car=m.ReadU32(0x80110570+player*0x110);
        if(!car)return;
        auto field=[&](u32 a){return int(m.ReadU32(car+a));};
        x=field(0xa0);z=field(0xa8);
        const float scale=mirror?-65536.f:65536.f;
        across={field(0xf0)/scale,field(0x108)/scale};
        along={field(0xf8)/131072.f,field(0x110)/131072.f};
    }
    bool project(Memory& m,u32 car,u32 variant,Point& center)const{
        if(!car||(!across.squared()&&!along.squared()))return false;
        const float unit=variant==1?65536.f:262144.f;
        const int64_t dx=int64_t(int(m.ReadU32(car+0xa0)))-x;
        const int64_t dz=int64_t(z)-int(m.ReadU32(car+0xa8));
        const Point delta{dx/unit,dz/unit};
        center={23+delta.dot(across),24+delta.dot(along)};
        return true;
    }
};

struct Projection {
    int div_x,div_z,cosine,sine,left,top;
    static Projection read(Memory& m,u32 gp){
        auto param=[&](u32 a){return int(m.ReadU32(gp+a));};
        return {param(0x1418),param(0x141c),param(0x13ec),param(0x13f0),param(0x1420),param(0x1424)};
    }
    bool operator==(const Projection& p)const{
        return div_x==p.div_x&&div_z==p.div_z&&cosine==p.cosine&&sine==p.sine&&left==p.left&&top==p.top;
    }
    Point project(int x,int z)const{
        float u=float(x)/div_x,v=float(z)/div_z;
        return {22.5f+left+(cosine*u-sine*v)/65536.f,25.5f-top-(sine*u+cosine*v)/65536.f};
    }
};

class Route {
    // One course per race, shared by split-screen views. Keep only the data
    // used by the map. Course changes can reuse the same guest RAM address.
    struct Section {
        int x,z;
        Point center;
    };
    std::unique_ptr<Section[]> sections;
    u32 count=0;
    Projection transform{};
    static bool drawable(float d){return d>=1e-8f&&d<=16;}
    static int field(const u8* ptr){
        int32_t value;
        std::memcpy(&value,ptr,sizeof(value));
        return value;
    }
    bool matches(const u8* road,u32 n,const Projection& current)const{
        if(count!=n||!(transform==current))return false;
        for(u32 i=0;i<n;++i,road+=32)
            if(sections[i].x!=field(road)||sections[i].z!=field(road+8))return false;
        return true;
    }
    static constexpr int scale=4,inner=48*scale,pad=2;
    static bool rasterize(const Section* road,u32 n);
public:
    static constexpr int width=inner+2*pad;
    bool prepare(Memory& m,u32 gp){
        const u32 address=m.ReadU32(0x8013dab4),n=m.ReadU32(0x8013dabc);
        if(m.ReadU16(UiRules::MapShape()+16)!=48||m.ReadU16(UiRules::MapShape()+18)!=48||
           !address||n<3||n>8192)return false;
        const auto* start=m.mapped_span(address,n*32,false);
        const auto current=Projection::read(m,gp);
        if(!start||!current.div_x||!current.div_z||!(current.cosine||current.sine))return false;
        if(matches(start,n,current))return true;
        std::unique_ptr<Section[]> pending(new(std::nothrow) Section[n]);
        if(!pending)return false;
        bool visible=false;
        for(u32 i=0;i<n;++i){
            auto& p=pending[i];
            p.x=field(start+i*32);p.z=field(start+i*32+8);
            p.center=current.project(p.x,p.z);
            if(p.center.x<-2||p.center.x>50||p.center.y<-2||p.center.y>50)return false;
            if(i&&drawable((p.center-pending[i-1].center).squared()))visible=true;
        }
        if(!visible||!rasterize(pending.get(),n))return false;
        sections=std::move(pending);
        count=n;
        transform=current;
        return true;
    }
    bool marker(int index,bool mirror,Point& pos)const{
        if(u32(index)>=count)return false;
        pos=sections[index].center;
        if(mirror)pos.x=45-pos.x;
        return true;
    }
};

// The map is a 48-unit square with a 45-unit viewport. Store the nearest
// distance first so overlapping segments never paint outlines across a road.
inline bool Route::rasterize(const Section* road,u32 n){
    std::unique_ptr<float[]> distance(new(std::nothrow) float[inner*inner]);
    std::unique_ptr<u8[]> pixels(new(std::nothrow) u8[width*width*4]{});
    if(!distance||!pixels)return false;
    std::fill_n(distance.get(),inner*inner,4.f);
    auto stroke=[&](Point a,Point b){
        const auto d=b-a;
        const float inv=1.f/d.squared();
        constexpr int radius=2*scale;
        const int left=std::max(0,int(std::min(a.x,b.x)*scale)-radius);
        const int right=std::min(inner-1,int(std::max(a.x,b.x)*scale)+radius);
        const int top=std::max(0,int(std::min(a.y,b.y)*scale)-radius);
        const int bottom=std::min(inner-1,int(std::max(a.y,b.y)*scale)+radius);
        for(int y=top;y<=bottom;++y)for(int x=left;x<=right;++x){
            const Point delta=Point{(x+.5f)/scale,(y+.5f)/scale}-a;
            const float t=std::clamp(delta.dot(d)*inv,0.f,1.f);
            auto& value=distance[y*inner+x];
            value=std::min(value,(delta-d*t).squared());
        }
    };
    for(u32 i=0;i<n;++i){
        const Point a=road[i].center,b=road[i+1==n?0:i+1].center;
        if(drawable((a-b).squared()))stroke(a,b);
    }
    const Point origin=road[0].center,previous=road[n-1].center,next=road[1].center;
    const auto tangent=next-previous;
    if(drawable((previous-origin).squared())&&drawable((next-origin).squared())&&tangent.squared()>1e-8f){
        const Point tick=Point{-tangent.y,tangent.x}*(2.36f/std::sqrt(tangent.squared()));
        stroke(origin-tick,origin+tick);
    }
    auto coverage=[](float d){return std::clamp(d*scale+.5f,0.f,1.f);};
    for(int y=0;y<inner;++y)for(int x=0;x<inner;++x){
        const float d=std::sqrt(distance[y*inner+x]);
        const float line=coverage(.87f-d),edge=coverage(1.75f-d);
        const float gx=std::abs((x+4*scale)%(7*scale)+.5f-3.5f*scale);
        const float gy=std::abs((y+3*scale)%(7*scale)+.5f-3.5f*scale);
        const float grid=std::clamp(.21f*scale+.5f-std::min(gx,gy),0.f,1.f);
        const float alpha=148+107*edge;
        auto channel=[&](float background,float border,float ink){
            return u8(std::min(255.f,.5f+(background+(border-background)*edge+ink*line)*255.f/alpha));
        };
        u8* pixel=pixels.get()+4*((y+pad)*width+x+pad);
        pixel[0]=channel(3+grid*12,2,211);
        pixel[1]=channel(8+grid*19,4,218);
        pixel[2]=channel(12+grid*23,5,224);
        pixel[3]=u8(alpha+.5f);
    }
    return ui::map_pixels(pixels.get(),width);
}

// Each view builds synchronously on the simulation thread. Copy the final
// fractional position into the draw, never a pointer to live track or car RAM.
struct Markers {
    Route route;
    Radar radar;
    bool mirror=false,course=false;
    bool center(Cpu& c,Memory& m,Point& p)const{
        if(c.RA==0x800d7ca4||c.RA==0x800d7de0)
            return radar.project(m,m.ReadU32(c.S1),c.S6,p);
        if(!course||(c.RA!=0x800d6900&&c.RA!=0x800d6b4c))return false;
        const u32 car=m.ReadU32(c.RA==0x800d6900?c.S4:c.S6);
        return car&&route.marker(int16_t(m.ReadU16(car+8)),mirror,p);
    }
};
} // namespace nfs4vita::direct::hud
