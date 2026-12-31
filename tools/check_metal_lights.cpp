// check_surface_equivalence.py extracts the untextured path from shadePrim.
// Model its small Metal vector API with Clang, then compare a scalar reference.
#include <algorithm>
#include <cmath>
#include <cstdio>

using float2 = float __attribute__((ext_vector_type(2)));
using float3 = float __attribute__((ext_vector_type(3)));
using float4 = float __attribute__((ext_vector_type(4)));
float2 pair_xy(float x,float y){return {x,y};}
float2 pair_xy(float v){return {v,v};}
float4 rgba(float3 rgb,float a){return {rgb.x,rgb.y,rgb.z,a};}
float2 abs(float2 v){return {std::abs(v.x),std::abs(v.y)};}
float2 max(float2 a,float2 b){return {std::max(a.x,b.x),std::max(a.y,b.y)};}
float2 saturate(float2 a){return {std::clamp(a.x,0.f,1.f),std::clamp(a.y,0.f,1.f)};}
float mix(float x,float y,float f){return x+(y-x)*f;}
struct Uniforms {int blend,setMask;};
struct Fragment {float3 color;int page;float2 uv;};

#define float2(...) pair_xy(__VA_ARGS__)
#define float4(...) rgba(__VA_ARGS__)
#include "metal_compose.inc"
#define discard_fragment() return dst
float4 evaluate(Fragment f,float2 dx,float2 dy,float4 dst,Uniforms u,float4 &hud){
#include "metal_lights.inc"
    // A normal polygon must take the existing dither path.
    return {-1,-1,-1,-1};
}
#undef float2
#undef float4
#undef discard_fragment

int main(){
    unsigned count=0;
    for(int mode=-1;mode<=3;++mode)for(int shape=0;shape<=3;++shape)
    for(int x=-14;x<=14;++x)for(int y=-14;y<=14;++y)for(int d=0;d<3;++d){
        float2 dx={.25f-.05f*d,.125f*d},dy={-.125f*d,.25f-.05f*d};
        float4 dst={.1f,.2f,.8f,.3f};
        Uniforms u{mode,(x+y)&1};
        Fragment f{{.8f,.125f,.23f},0x8400|shape,{x*.0625f,y*.0625f}};
        float4 hud={};
        auto c=evaluate(f,dx,dy,dst,u,hud);
        double coverage=1;
        if(shape>=2)for(int k=shape==3?1:0;k<2;++k){
            const double footprint=std::abs(dx[k])+std::abs(dy[k]);
            coverage*=std::clamp(.5+(.5-std::abs(f.uv[k]))/footprint,0.,1.);
        }
        for(int i=0;i<4;++i){
            const double src=i==3?0:f.color[i];
            const double targets[]={src,(src+dst[i])*.5,src+dst[i],dst[i]-src,dst[i]+.25*src};
            double expected=dst[i]*(1.-coverage)+coverage*targets[mode+1];
            if(i==3)expected=u.setMask;
            if(coverage==0)expected=dst[i];
            if(!shape)expected=-1;
            if(shape && i<3){
                float composite=hud[i]+dst[i]*(1-hud.a);
                if(!std::isfinite(composite)||std::abs(composite-expected)>1e-5){
                    std::fprintf(stderr,"HUD blend %d shape %d channel %d at (%d,%d) failed\n",mode,shape,i,x,y);
                    return 1;
                }
            }
            if(!std::isfinite(c[i])||std::abs(c[i]-expected)>1e-5){
                std::fprintf(stderr,"Blend %d shape %d channel %d at (%d,%d) failed\n",mode,shape,i,x,y);
                return 1;
            }
        }
        ++count;
    }
    std::printf("%u CPU checks of Metal light coverage and blending passed\n",count);
}
