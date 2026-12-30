#pragma once
#include "runtime.hpp"
#include "../shared/graphics/effect_rules.hpp"
#include <algorithm>
#include <cstring>
#include <cmath>

namespace nfs4vita {
inline u32 texture_colour(u16 word,int pass,int blend){
    if(!word)return 0;
    const bool flag=(word&0x8000)!=0;
    // Reject the other STP class before applying blend alpha. Reapplying
    // alpha to a rejected texel would draw a black fringe in the first pass.
    if((pass==1&&flag)||(pass==2&&!flag))return 0;
    auto expand=[](unsigned v){return (v<<3)|(v>>2);};
    u32 rgba=expand(word&31)|(expand((word>>5)&31)<<8)|(expand((word>>10)&31)<<16)|0xff000000u;
    if(flag&&blend==0)rgba=(rgba&0xffffffu)|0x80000000u;
    if(flag&&blend==3)rgba=(rgba&0xffffffu)|0x40000000u;
    return rgba;
}

inline float horizon_fraction(float bottom,float top,float cut,float rows){
    return nfs4::graphics::EffectRules::HorizonFraction(bottom,top,cut,rows);
}
inline float horizon_project(float fraction,float bottom_q,float top_q){
    return nfs4::graphics::EffectRules::HorizonProject(fraction,bottom_q,top_q);
}

inline float horizon_margin(unsigned neighbour_rows,float rows,float x,float opposite){
    return nfs4::graphics::EffectRules::HorizonMargin(neighbour_rows,rows,x,opposite);
}

inline unsigned dome_neighbour(unsigned point,bool right){
    return nfs4::graphics::EffectRules::DomeNeighbour(point,right);
}
// Tagged edges change palette. Untagged edges select a neighbouring
// 4-bit or 8-bit page with the current palette.
constexpr unsigned dome_edge_tag=nfs4::graphics::EffectRules::DomeEdgeTag();

// Match the two boundary texels of adjacent panorama strips in the
// active palette. Sky transparency and all interior texels stay intact.
template<class Sample>
inline void horizon_column(u32* column,int stride,int height,u32 edge,Sample sample){
    if(!edge)return;
    const int last=(edge>>8)&255;
    for(int i=0;i<height&&i<=last;++i){
        auto& a=column[(height-1-i)*stride];
        if(!(a>>24))continue;
        const u32 b=sample(edge>>16,edge&255,last-i);
        if((b>>24)!=(a>>24))continue;
        a=(a&b)+(((a^b)&0xfefefefeu)>>1);
    }
}

// The GXM sampler filters straight-alpha colours. A transparent black
// neighbour darkens the RGB before blending. Extend only RGB by one texel,
// leaving coverage unchanged. Never use an already extended texel as input.
inline void extend_cutout_rgb(u32* row,int width,int height,int stride){
    for(int y=0;y<height;++y,row+=stride)for(int x=0;x<width;++x){
        if(row[x]>>24)continue;
        const u32 neighbour=x&&row[x-1]>>24?row[x-1]:
            x+1<width&&row[x+1]>>24?row[x+1]:
            y&&row[x-stride]>>24?row[x-stride]:
            y+1<height&&row[x+stride]>>24?row[x+stride]:
            // A bilinear footprint at the corner of a stroke can
            // contain just one covered texel, diagonally opposite.
            y&&x&&row[x-stride-1]>>24?row[x-stride-1]:
            y&&x+1<width&&row[x-stride+1]>>24?row[x-stride+1]:
            y+1<height&&x&&row[x+stride-1]>>24?row[x+stride-1]:
            y+1<height&&x+1<width&&row[x+stride+1]>>24?row[x+stride+1]:0;
        row[x]=neighbour&0xffffff;
    }
}

// Decode a contiguous material directly from packed VRAM words. Palette and
// blend conversion are shared by every texel using the same palette entry.
template<unsigned bits>
bool decode_indexed(const u16 (&vram)[512][1024],unsigned page,unsigned clut,int left,int top,
                    int width,int height,int pass,int blend,u32* out,int stride,bool* visible=nullptr){
    constexpr unsigned pack=16/bits,mask=(1u<<bits)-1;
    u32 colours[1u<<bits];
    const auto* palette=vram[(clut>>6)&511];const unsigned cx=(clut&63)*16;
    for(unsigned i=0;i<=mask;++i)colours[i]=texture_colour(palette[(cx+i)&1023],pass,blend);
    u32 coverage=0xffffffffu,any=0;
    for(int y=0;y<height;++y){
        const auto* source=vram[((page&16)*16+top+y)&511];
        auto* row=out+y*stride;
        int x=0;
        // Unpack complete words without an inner loop or lane tests.
        // Preserve the left and right partial words and the VRAM wrap.
        for(;x<width&&(unsigned(left+x)%pack);++x){
            unsigned u=unsigned(left+x);
            auto word=source[((page&15)*64+u/pack)&1023];
            u32 colour=colours[(word>>(bits*(u%pack)))&mask];
            row[x]=colour;coverage&=colour;any|=colour;
        }
        unsigned index=(page&15)*64+unsigned(left+x)/pack;
        for(;x+int(pack)<=width;x+=pack){
            const unsigned word=source[index++&1023];
            const u32 a=colours[word&mask],b=colours[(word>>bits)&mask];
            row[x]=a;row[x+1]=b;
            if constexpr(bits==4){
                const u32 c=colours[(word>>8)&15],d=colours[word>>12];
                row[x+2]=c;row[x+3]=d;
                coverage&=a&b&c&d;any|=a|b|c|d;
            }else{
                coverage&=a&b;any|=a|b;
            }
        }
        if(x<width){
            const unsigned u=unsigned(left+x),lane=u%pack;
            unsigned pixels=source[((page&15)*64+u/pack)&1023]>>(lane*bits);
            const unsigned n=std::min<unsigned>(pack-lane,width-x);
            for(unsigned i=0;i<n;++i){
                const u32 colour=colours[pixels&mask];
                row[x++]=colour;coverage&=colour;any|=colour;pixels>>=bits;
            }
        }
    }
    if(visible)*visible|=(any>>24)!=0;
    return (coverage>>24)==255;
}

// The car's second reflection repeats a 128 x 64 window over the complete
// UV domain. Repeat before cutout filtering so its neighbours, including
// those across an internal wrap, match the per-texel sampler.
inline void decode_reflection_window(const u16 (&vram)[512][1024],unsigned page,unsigned clut,
                                     int window,int pass,int blend,u32* tile,bool& cutout,bool& visible){
    constexpr int stride=258;
    const int left=window&128,top=(window>>8)&192;
    auto* out=tile+stride+1;
    unsigned depth=(page>>7)&3;
    if(depth<2){
        const bool opaque=depth?
            decode_indexed<8>(vram,page,clut,left,top,128,64,pass,blend,out,stride,&visible):
            decode_indexed<4>(vram,page,clut,left,top,128,64,pass,blend,out,stride,&visible);
        cutout|=!opaque;
    }else{
        for(int y=0;y<64;++y){
            const auto* source=vram[(page&16)*16+top+y];
            for(int x=0;x<128;++x){
                const u32 color=texture_colour(source[((page&15)*64+left+x)&1023],pass,blend);
                out[y*stride+x]=color;
                cutout|=(color>>24)!=255;
                visible|=(color>>24)!=0;
            }
        }
    }
    for(int y=0;y<64;++y){
        auto* row=out+y*stride;
        std::copy_n(row,128,row+128);
        row[-1]=row[0];row[256]=row[255];
    }
    for(int y=64;y<256;y+=64)
        std::copy_n(tile+stride,64*stride,tile+(y+1)*stride);
    std::copy_n(tile+stride,stride,tile);
    std::copy_n(tile+256*stride,stride,tile+257*stride);
}

// A resident cutout is filtered in straight alpha, like the HUD.
// Fill transparent RGB before replicating the border, never from an
// adjacent tile. Do this once on upload for each distance palette.
inline void filter_scene_cutout(u32* pixels,int w,int h){
    const int stride=w+2;
    auto* out=pixels+stride+1;
    extend_cutout_rgb(out,w,h,stride);
    for(int y=0;y<h;++y){
        auto* row=out+y*stride;
        row[-1]=row[0];
        row[w]=row[w-1];
    }
    std::memcpy(pixels,pixels+stride,stride*sizeof(u32));
    std::memcpy(pixels+(h+1)*stride,pixels+h*stride,stride*sizeof(u32));
}

// Interpolate a half step along a wagon panel. Keep the original sample
// centres, and clamp the cubic between the two adjacent colours so a
// light rib cannot leave a halo on the dark side. Across a hole interpolate
// coverage linearly and take colour only from covered pixels.
inline u32 panel_midpoint(u32 a,u32 b,u32 c,u32 d){
    if(b==c)return b;
    const int left=b>>24,right=c>>24,total=left+right;
    if(!total)return b;
    u32 out=u32((total+1)/2)<<24;
    for(int shift=0;shift<24;shift+=8){
        const int l=u8(b>>shift),r=u8(c>>shift);
        int v;
        if(left==255&&right==255){
            const int before=(a>>24)==255?u8(a>>shift):l;
            const int after=(d>>24)==255?u8(d>>shift):r;
            v=std::clamp((9*(l+r)-before-after+8)/16,std::min(l,r),std::max(l,r));
        }else v=(l*left+r*right+total/2)/total;
        out|=u32(v)<<shift;
    }
    return out;
}

// Input and output both have a one-texel gutter. The new pitch is 2*w+1.
// Complete the horizontal pass first, including both clamped ends.
inline void expand_panel(const u32* src,int w,int h,u32* dst){
    const int pitch=2*w+1;
    for(int y=0;y<h;++y){
        const u32* line=src+(y+1)*(w+2)+1;
        u32* row=dst+(2*y+1)*pitch+1;
        for(int x=0;x<w;++x){
            row[2*x]=line[x];
            if(x+1<w)row[2*x+1]=panel_midpoint(line[x-1],line[x],line[x+1],line[x+2]);
        }
        row[-1]=row[0];row[2*w-1]=row[2*w-2];
    }
    for(int y=0;y+1<h;++y){
        auto* row=dst+(2*y+2)*pitch;
        const auto* before=row-(y?3:1)*pitch;
        const auto* after=row+(y+2<h?3:1)*pitch;
        for(int x=0;x<pitch;++x)
            row[x]=panel_midpoint(before[x],row[x-pitch],row[x+pitch],after[x]);
    }
    std::memcpy(dst,dst+pitch,pitch*sizeof(u32));
    std::memcpy(dst+2*h*pitch,dst+(2*h-1)*pitch,pitch*sizeof(u32));
}

// A scene tile has a one-texel clamp border for bilinear filtering. Build
// this from decoded pixels, including the four corners. Alpha flags are
// accumulated over all grades, including empty and semi-transparent ones.
inline bool decode_scene_tile(const u16 (&vram)[512][1024],unsigned page,unsigned clut,
                              int left,int top,int w,int h,int pass,int blend,
                              u32* tile,bool& cutout,bool& visible){
    const unsigned depth=(page>>7)&3;
    if(depth>=2 || left<0 || top<0 || w<=0 || h<=0 || w*h<(depth?256:16))return false;
    const int stride=w+2;
    auto* out=tile+stride+1;
    const bool opaque=depth?decode_indexed<8>(vram,page,clut,left,top,w,h,pass,blend,out,stride,&visible):
                            decode_indexed<4>(vram,page,clut,left,top,w,h,pass,blend,out,stride,&visible);
    cutout|=!opaque;
    for(int y=0;y<h;++y){
        auto* row=out+y*stride;
        row[-1]=row[0];
        row[w]=row[w-1];
    }
    std::memcpy(tile,tile+stride,stride*sizeof(u32));
    std::memcpy(tile+(h+1)*stride,tile+h*stride,stride*sizeof(u32));
    return true;
}
}
