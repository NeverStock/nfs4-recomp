#include "raster.hpp"
#include "precision.hpp"
#include "platform.hpp"
#include "menu.hpp"
#include "renderer.hpp"
#include "ground_effects.hpp"
#include "hud.hpp"
#include "phase.hpp"
#include "draw_packet.hpp"
#include <algorithm>
#include <cmath>
#include <utility>

namespace nfs4vita {
namespace PgxpMemory { const PgxpValue* projected_vertex(u32,u32); }
unsigned primitive_size(unsigned op){
    if(op>=0x20 && op<0x40){
        unsigned n=op&8?4:3;
        return 1+n+(op&4?n:0)+(op&16?n-1:0);
    }
    if(op>=0x40 && op<0x60)return op&16?4:3;
    if(op>=0x60 && op<0x80)return 2+((op&4)?1:0)+((op&24)?0:1);
    return 0;
}
u16 sample_page(unsigned page,unsigned clut,int u,int v){
    unsigned depth=(page>>7)&3,x=(page&15)*64,y=((page&16)*16+v)&511;
    if(depth>=2)return vram[y][(x+u)&1023];
    unsigned shift=depth?1:2,bits=depth?8:4;
    auto word=vram[y][(x+(u>>shift))&1023];
    unsigned index=(word>>((u&((1u<<shift)-1))*bits))&((1u<<bits)-1);
    return vram[(clut>>6)&511][(((clut&63)<<4)+index)&1023];
}
namespace {
int signed11(u32 a){return int(a&1023)-int(a&1024);}
void rgb(Vertex& p,u32 c){p.r=c&255;p.g=(c>>8)&255;p.b=(c>>16)&255;}
void xy(Vertex& p,u32 w,u32 addr,Style& s){
    p.x=signed11(w);p.y=signed11(w>>16);
    if(addr && !drawing_hud() && (Display_RaceActive||Display_MenuModelFrame)){
        PgxpValue fallback;
#ifdef NFS4_PROJECTED_PRECISION
        const auto* v=PgxpMemory::projected_vertex(addr,w);
#else
        const auto* v=PgxpMemory::TryProjected(addr,w,fallback)?&fallback:nullptr;
#endif
        if(!v&&PgxpGpu::TryGetVertex(w,0,false,fallback)&&std::abs(fallback.X-p.x)<=1.f&&
           std::abs(fallback.Y-p.y)<=1.f&&fallback.Z>0)v=&fallback;
        if(v){
            p.x=v->X;p.y=v->Y;p.q=1.f/v->Z;
            const float world_z=v->Z*v->WorldDepthScale;
            if(world_z>=1.f){
                if(v->WorldDepthScale==1.f&&v->WorldDepthBias==0.f)p.inv_depth=p.q;
                else p.inv_depth=1.f/std::max(1.f,world_z-v->WorldDepthBias);
                p.owner=v->DepthOwner;p.decal=v->SurfaceDecal;
            }
        }
    }
    p.x+=s.ox;p.y+=s.oy;
}
void pixel(const Style& s,int x,int y,float r,float g,float b,float u,float v){
    auto &dst=vram[y][x];if(s.check && (dst&32768))return;
    unsigned flag=0;bool blend=s.semi;
    if(s.tex){
        int tu=(int(std::floor(u+.00001f))&255&~s.um)|s.uo;
        int tv=(int(std::floor(v+.00001f))&255&~s.vm)|s.vo;
        u16 tex=sample_page(s.page,s.clut,tu,tv);if(!tex&&!s.fade)return;
        flag=tex&32768;blend&=flag!=0;
        r=(tex&31)*(s.raw?1.f:r/128.f);g=((tex>>5)&31)*(s.raw?1.f:g/128.f);b=((tex>>10)&31)*(s.raw?1.f:b/128.f);
        if(s.fade){
            const auto& f=*s.fade;
            int x=std::clamp(int((u-s.min_u)/s.du*f.width),0,int(f.width)-1);
            int y=std::clamp(int((v-s.min_v)/s.dv*f.height),0,int(f.height)-1);
            u32 old=f.rgba[y*f.width+x];float alpha=s.weight*(old>>24)/255.f;
            if(!tex && !alpha)return;
            r=r*(1-alpha)+(old&255)*alpha/8;g=g*(1-alpha)+((old>>8)&255)*alpha/8;
            b=b*(1-alpha)+((old>>16)&255)*alpha/8;
        }
    }else{r*=.125f;g*=.125f;b*=.125f;}
    auto channel=[&](float f,unsigned n){
        int color=std::clamp(int(f),0,31), old=(dst>>n)&31;
        if(blend)switch((s.page>>5)&3){
            case 0:color=(color+old)/2;break;case 1:color=old+color;break;
            case 2:color=old-color;break;case 3:color=old+color/4;break;
        }
        return std::clamp(color,0,31)<<n;
    };
    dst=channel(r,0)|channel(g,5)|channel(b,10)|flag|(s.set?32768:0);
}
float cross(const Vertex& a,const Vertex& b,float x,float y){return (b.x-a.x)*(y-a.y)-(b.y-a.y)*(x-a.x);}
bool covers(float d,const Vertex& a,const Vertex& b){return d>0 || (d==0 && (b.y<a.y || (b.y==a.y&&b.x>a.x)));}
void triangle(Vertex a,Vertex b,Vertex c,const Style& s){
    float area=cross(a,b,c.x,c.y);if(!std::isfinite(area)||area==0)return;
    if(area<0){std::swap(b,c);area=-area;}
    const int left=std::max(s.l,int(std::floor(std::min({a.x,b.x,c.x}))));
    const int right=std::min(s.r,int(std::ceil(std::max({a.x,b.x,c.x}))));
    const int top=std::max(s.t,int(std::floor(std::min({a.y,b.y,c.y}))));
    const int bottom=std::min(s.b,int(std::ceil(std::max({a.y,b.y,c.y}))));
    for(int y=top;y<=bottom;++y)for(int x=left;x<=right;++x){
        float wa=cross(b,c,x+.5f,y+.5f),wb=cross(c,a,x+.5f,y+.5f),wc=cross(a,b,x+.5f,y+.5f);
        if(!covers(wa,b,c)||!covers(wb,c,a)||!covers(wc,a,b))continue;
        wa/=area;wb/=area;wc/=area;
        float qa=wa*a.q,qb=wb*b.q,qc=wc*c.q,q=qa+qb+qc;
        pixel(s,x,y,wa*a.r+wb*b.r+wc*c.r,wa*a.g+wb*b.g+wc*c.g,wa*a.b+wb*b.b+wc*c.b,
              (qa*a.u+qb*b.u+qc*c.u)/q,(qa*a.v+qb*b.v+qc*c.v)/q);
    }
}
}
namespace {
struct PackedWords {
    const u8* data;
    u32 operator[](unsigned i) const {u32 word;std::memcpy(&word,data+4*i,4);return word;}
};
struct PacketAddresses {
    u32 base;
    u32 operator[](unsigned i) const {return base+4*i;}
};
template<class Words,class Addresses>
unsigned decode_polygon(Words w,Addresses addr,u32* env,Style& s,Vertex* pts,unsigned op,unsigned n){
    unsigned i=1;
    u32 color=w[0];
    for(unsigned j=0;j<n;++j){
        if(j&&(op&16))color=w[i++];
        rgb(pts[j],color);xy(pts[j],w[i],addr[i],s);++i;
        if(s.tex){
            const u32 uv=w[i++];pts[j].u=uv&255;pts[j].v=(uv>>8)&255;
            if(!j)s.clut=uv>>16;
            if(j==1){env[1]=(env[1]&~0x1ffu)|((uv>>16)&0x1ff);s.page=env[1];}
        }
    }
    return i;
}
void normalize_affine(Vertex* pts,unsigned count){
    adjust_ground_depth(pts,count);
    if(std::any_of(pts,pts+count,[](const Vertex& p){return p.q==1;}))
        for(unsigned i=0;i<count;++i)pts[i].q=1;
}
Style packet_style(unsigned op,const u32* env){
    const unsigned um=(env[2]&31)*8,vm=((env[2]>>5)&31)*8;
    return {int(env[3]&1023),int((env[3]>>10)&511),int(env[4]&1023),int((env[4]>>10)&511),
            signed11(env[5]),signed11(env[5]>>11),int(um),int(vm),int(((env[2]>>10)*8)&um),int(((env[2]>>15)*8)&vm),
            env[1],0,bool(op&4),bool(op&2),bool(op&1),bool(env[6]&1),bool(env[6]&2)};
}
void software_bounds(const Vertex* pts,unsigned count,const Style& s){
    int l=s.r,t=s.b,r=s.l,b=s.t;
    for(unsigned i=0;i<count;++i){
        l=std::min(l,int(std::floor(pts[i].x)));t=std::min(t,int(std::floor(pts[i].y)));
        r=std::max(r,int(std::ceil(pts[i].x)));b=std::max(b,int(std::ceil(pts[i].y)));
    }
    l=std::max(l,s.l);t=std::max(t,s.t);r=std::min(r,s.r);b=std::min(b,s.b);
    graphics_vram_change(l,t,r-l+1,b-t+1);
}
template<class Words,class Addresses>
void draw_words(Words w,Addresses addr,u32 *env){
    ScopedPhase timing(Phase::Packets);
    const unsigned op=w[0]>>24;
    auto s=packet_style(op,env);
    Vertex pts[4];u32 color=w[0];unsigned used=4;
    if(op<0x40){
        const unsigned n=(op&8)?4:3;used=n;
        decode_polygon(w,addr,env,s,pts,op,n);
        normalize_affine(pts,n);
        if(graphics_draw(pts,n,s,addr[0]))return;
        triangle(pts[0],pts[1],pts[2],s);if(n==4)triangle(pts[1],pts[2],pts[3],s);
    }else if(op<0x60){
        used=2;s.tex=false;rgb(pts[0],color);rgb(pts[1],op&16?w[2]:color);
        xy(pts[0],w[1],0,s);xy(pts[1],w[op&16?3:2],0,s);
        if(graphics_draw(pts,2,s,addr[0]))return;
        int len=int(std::max(std::abs(pts[1].x-pts[0].x),std::abs(pts[1].y-pts[0].y)));
        for(int i=0;i<=len;++i){
            float t=len?float(i)/len:0,k=1-t;
            int x=int(std::round(pts[0].x*k+pts[1].x*t)),y=int(std::round(pts[0].y*k+pts[1].y*t));
            if(x>=s.l&&x<=s.r&&y>=s.t&&y<=s.b)pixel(s,x,y,pts[0].r*k+pts[1].r*t,pts[0].g*k+pts[1].g*t,pts[0].b*k+pts[1].b*t,0,0);
        }
    }else {
        Vertex p{};rgb(p,color);xy(p,w[1],0,s);int size=(op>>3)&3,width,height;
        if(!size){u32 dim=w[s.tex?3:2];width=dim&1023;height=(dim>>16)&511;}
        else width=height=size==1?1:size==2?8:16;
        if(s.tex){p.u=w[2]&255;p.v=(w[2]>>8)&255;s.clut=w[2]>>16;}
        for(int i=0;i<4;++i){
            pts[i]=p;if(i&1){pts[i].x+=width;pts[i].u+=(s.page&0x1000)?-width:width;}
            if(i&2){pts[i].y+=height;pts[i].v+=(s.page&0x2000)?-height:height;}
        }
        if(graphics_draw(pts,4,s,addr[0],true))return;
        for(int y=std::max(s.t,int(p.y));y<=s.b&&y<p.y+height;++y)for(int x=std::max(s.l,int(p.x));x<=s.r&&x<p.x+width;++x){
            int u=x-int(p.x),v=y-int(p.y);
            pixel(s,x,y,p.r,p.g,p.b,p.u+((s.page&0x1000)?-u:u),p.v+((s.page&0x2000)?-v:v));
        }
    }
    software_bounds(pts,used,s);
}
}
#ifdef NFS4_PROJECTED_PRECISION
void draw_native_polygon(const DrawPacket& polygon,u32 command,u32* env){
    ScopedPhase timing(Phase::Packets);
#ifdef NFS4_DRAW_PACKET_VERIFY
    u32 reference_env[7];
    std::memcpy(reference_env,env,sizeof(reference_env));
#endif
    auto s=packet_style(polygon.command,env);
    const unsigned page=polygon.vertex[1].uv>>16;
    s.clut=polygon.vertex[0].uv>>16;
    env[1]=s.page=(env[1]&~0x1ffu)|(page&0x1ffu);
    Vertex pts[4];
    const unsigned stride=polygon.flat?8:12;
    for(unsigned i=0;i<polygon.count;++i){
        const auto& v=polygon.vertex[i];
        rgb(pts[i],polygon.vertex[polygon.flat?0:i].colour);
        xy(pts[i],v.xy,command+4+stride*i,s);
        pts[i].u=v.uv&255;
        pts[i].v=(v.uv>>8)&255;
    }
    normalize_affine(pts,polygon.count);
#ifdef NFS4_DRAW_PACKET_VERIFY
    u32 words[12]{};
    if(polygon.flat)words[0]=polygon.vertex[0].colour;
    for(unsigned i=0;i<polygon.count;++i){
        const unsigned word=1+stride/4*i;
        if(!polygon.flat)words[word-1]=polygon.vertex[i].colour;
        words[word]=polygon.vertex[i].xy;
        words[word+1]=polygon.vertex[i].uv;
    }
    words[0]=(words[0]&0xffffffu)|(u32(polygon.command)<<24);
    Vertex expected[4];
    auto reference_style=packet_style(polygon.command,reference_env);
    decode_polygon(words,PacketAddresses{command},reference_env,reference_style,expected,polygon.command,polygon.count);
    normalize_affine(expected,polygon.count);
    if(s.page!=reference_style.page||s.clut!=reference_style.clut||reference_env[1]!=env[1])
        unavailable("native polygon material mismatch",command);
    for(unsigned i=0;i<polygon.count;++i){
        const auto& a=pts[i];const auto& b=expected[i];
        if(a.x!=b.x||a.y!=b.y||a.q!=b.q||a.r!=b.r||a.g!=b.g||a.b!=b.b||a.u!=b.u||a.v!=b.v||
           a.inv_depth!=b.inv_depth||a.owner!=b.owner||a.decal!=b.decal)
            unavailable("native polygon vertex mismatch",command);
    }
#endif
    if(graphics_draw(pts,polygon.count,s,command))return;
    triangle(pts[0],pts[1],pts[2],s);
    if(polygon.count==4)triangle(pts[1],pts[2],pts[3],s);
    software_bounds(pts,polygon.count,s);
}
#endif
void draw_packet(const u32 *words,const u32 *addresses,u32 *env){draw_words(words,addresses,env);}
void draw_packed_words(const u8* words,u32 address,u32 *env){
    draw_words(PackedWords{words},PacketAddresses{address},env);
}
}
