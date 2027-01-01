"""Compare deferred GXM lights and tyre strips with the ordinary producer and mesh path on a host."""
import argparse
from pathlib import Path
import subprocess
import tempfile


NATIVE = Path(__file__).resolve().parents[1] / 'vita'

HEAD = r'''
#include <algorithm>
#include <array>
#include <cassert>
#include <cmath>
#include <cstdio>
#include <random>
#include "renderer.hpp"
#include "ground_effects.hpp"
#include "../shared/graphics/command_rules.hpp"
using nfs4::graphics::CommandRules;
#include "gxm/mesh.hpp"
namespace nfs4vita::mesh {
#include "gxm/clip.hpp"
}
struct SDL_Rect {int x,y,w,h;};
struct SDL_Texture {};
using SDL_BlendMode=int;
constexpr int SDL_BLENDMODE_ADD=2,SDL_BLENDMODE_BLEND=1;
namespace nfs4vita {
using mesh::Sampling;
struct RoadBasis {struct Point {float x,y,z;};};
constexpr int W=960,H=544;
SDL_Texture white,*solid_white=&white,*bound=&white;
unsigned scene=5,stamp=7,submitted=0;
bool camera_start=false,mesh_available=true,hud=false,effect=false;
bool drawing_hud(){return hud;}
bool race_scene_effect_packet(u32){return effect;}
float white_uv=.5f/2048;
std::vector<mesh::Vertex> mesh_vertices;
'''

QUEUE = r'''
struct {
    MeshPacket packet{};
    bool seen=false;
    template<class F> void emplace(F fill){
        assert(!seen);seen=true;fill(packet);
    }
} preparation;
'''

TYRES = r'''
constexpr float atlas_uv=1.f/2048;
Sampling scene_filter(bool){return Sampling::Default;}
unsigned calls=0,selected=0;
Key keys[2];
Material page_image(Key k,const TileFade*,float,Cutout,bool share,bool reflection){
    assert(calls<2&&share&&!reflection);
    keys[calls++]=k;
    return {solid_white,{16,32,256,256},false,9,k.pass==int(selected)};
}
'''
TEST = r'''
// Integrate the real atlas mask at fractional positions. Four taps give the
// linear sample at each GXM pixel centre, with the normalised UV converted
// back to texels. This catches a wrong atlas stride, offset or blend mode.
void stars(){
    direct_preparation=false;
    constexpr auto mask=light_mask();
    static_assert(mask[0]==0xffffffffu);
    auto texel=[&](int x,int y){return float(mask.at(y*8+x)>>24)/255;};
    for(int i=0;i<256;++i){
        const float x=70.f+i/256.f,y=31.f+((i*17)%256)/256.f;
        MeshPacket p{};
        p.n=4;p.fit=1;p.xscale=W/320.f;p.yscale=H/240.f;p.alpha=255;
        p.state.scissor={0,0,W,H};
        for(int k=0;k<4;++k){
            p.points[k].x=x+(k&1);p.points[k].y=y+(k>>1);
        }
        p.points[0].light=LightShape::Star;
        PreparedBlock out;
        prepare_mesh(p,out);
        assert(out.vertices.size()==4&&out.batches.size()==1&&out.batches[0].mode==SDL_BLENDMODE_BLEND);
        const auto& a=out.vertices.front();const auto& b=out.vertices.back();
        float left=(1+a.x)*W/2,top=(1-a.y)*H/2;
        float width=(b.x-a.x)*W/2,height=(a.y-b.y)*H/2;
        float sum=0,cx=0,cy=0;
        for(int py=int(top);py<=int(top+height);++py)for(int px=int(left);px<=int(left+width);++px){
            float s=(px+.5f-left)/width,t=(py+.5f-top)/height;
            if(s<0||s>=1||t<0||t>=1)continue;
            float u=(a.u+(b.u-a.u)*s)*2048-.5f,v=(a.v+(b.v-a.v)*t)*2048-.5f;
            int l=int(u),r=int(v);u-=l;v-=r;
            float w=(1-v)*((1-u)*texel(l,r)+u*texel(l+1,r))+v*((1-u)*texel(l,r+1)+u*texel(l+1,r+1));
            sum+=w;cx+=w*(px+.5f);cy+=w*(py+.5f);
        }
        assert(std::abs(sum-p.xscale*p.yscale)<.02f);
        assert(std::abs(cx/sum-(x+.5f)*p.xscale)<.001f&&std::abs(cy/sum-(y+.5f)*p.yscale)<.001f);
    }
    std::puts("256 star phases passed with <0.001 px centroid error");
}
void tyres(){
    Target t{};
    t.valid=t.wide=t.dirty=true;t.image=bound;t.scene=scene;t.layout=2;
    t.rect={0,256,512,240};t.xscale=W/512.f;t.yscale=H/240.f;
    t.guest_clip=t.rect;t.native_clip={0,0,W,H};
    recent_target={&t,stamp,t.guest_clip};
    Style s{};
    s.l=0;s.t=256;s.r=511;s.b=495;s.semi=s.tex=true;
    Vertex v[4]{};
    std::mt19937 rng(143);
    direct_preparation=false;
    for(int i=0;i<20000;++i){
        s.page=rng()&511;s.clut=rng()&65535;
        int op=(s.page>>5)&3;
        selected=op?1+i%2:0;
        calls=0;preparation.seen=false;
        unsigned l=255,r=0,top=255,bottom=0;
        for(auto& a:v){
            a.x=float(rng()%512);a.y=float(256+rng()%240);
            a.q=1.f/(2+rng()%8192);a.inv_depth=a.q;a.decal=true;
            a.u=rng()%256;a.v=rng()%256;a.r=a.g=a.b=rng()%256;
            l=std::min(l,unsigned(a.u));r=std::max(r,unsigned(a.u));
            top=std::min(top,unsigned(a.v));bottom=std::max(bottom,unsigned(a.v));
        }
        if(!i){
            ++stamp;assert(!graphics_tyre(v,s));--stamp;
            hud=true;assert(!graphics_tyre(v,s));hud=false;
            s.vm=8;assert(!graphics_tyre(v,s));s.vm=0;
            v[2].decal=false;assert(!graphics_tyre(v,s));v[2].decal=true;
        }
        assert(graphics_tyre(v,s)&&preparation.seen&&calls==(op?2u:1u));
        for(unsigned j=0;j<calls;++j){
            auto k=keys[j];
            assert(k.pass==int(j+bool(op))&&k.blend==op&&k.page==(s.page&0x19f));
            assert(k.clut==(s.page>=256?0u:s.clut&0x7fff));
            assert(k.l==int(l/16)*16&&k.r==int(r/16)*16+15);
            assert(k.t==int(top/16)*16&&k.b==int(bottom/16)*16+15);
        }
        auto ref=preparation.packet;
        assert(ref.local&&ref.textured&&ref.state.decal&&ref.state.depth&&!ref.state.write_depth);
        assert(ref.state.mode==(selected==2?(op==2?mesh::subtract_blend:SDL_BLENDMODE_ADD):SDL_BLENDMODE_BLEND));
        ref.local=false;
        adjust_ground_depth(ref.points,4);
        PreparedBlock fast,base;
        prepare_mesh(preparation.packet,fast);prepare_mesh(ref,base);
        assert(fast.vertices.size()==4&&base.vertices.size()==4);
        assert(!std::memcmp(fast.vertices.data(),base.vertices.data(),4*sizeof(mesh::Vertex)));
    }
    preparation.seen=false;
    std::puts("20000 tyre packets matched producer depth adjustment across all four blend modes");
}
void test(){
    std::mt19937 rng(0x800c99b8);
    Target t{};
    t.valid=t.wide=t.dirty=true;t.image=bound;t.scene=scene;t.layout=2;
    t.rect={0,256,320,240};t.xscale=W/320.f;t.yscale=H/240.f;
    t.guest_clip=t.rect;recent_target={&t,stamp,t.guest_clip};
    Style s{};
    s.l=0;s.t=256;s.r=319;s.b=495;
    Vertex v[4];
    auto rejected=[&](){assert(!graphics_light(v,3,s)&&!preparation.seen);};
    ++stamp;rejected();--stamp;
    camera_start=true;rejected();camera_start=false;
    t.dirty=false;rejected();t.dirty=true;
    hud=true;rejected();hud=false;
    effect=true;rejected();effect=false;
    v[2].owner=1;rejected();v[2].owner=0;
    v[1].decal=true;rejected();v[1].decal=false;
    --s.r;rejected();++s.r;
    ++t.layout;rejected();--t.layout;
    ++t.guest_clip.y;rejected();--t.guest_clip.y;
    PreparedBlock fast,base;
    direct_preparation=false;
    unsigned emitted=0,depth=0,resets=0;
    for(unsigned k=0;k<150000;++k){
        const unsigned n=2+rng()%3,blend=rng()%4;
        const Rect clip=t.native_clip=(k&1)?Rect{0,0,W,H}:Rect{50,40,585,331};
        s.page=blend*32;s.ox=int(rng()%400)-120;s.oy=int(rng()%400)+100;
        for(unsigned i=0;i<n;++i){
            auto& p=v[i];p={};
            p.x=(int(rng()%2400)-1200)*.25f;p.y=(int(rng()%2000)-1000)*.25f;
            p.q=rng()%4?1.f/(1+rng()%350):1.f;
            p.r=rng()%256;p.g=rng()%256;p.b=rng()%256;
            p.inv_depth=rng()%5?1.f/(1+rng()%1000):0.f;
        }
        if(n==2&&(k&2))v[0].light=LightShape::Ray;
        if(!(k%9)){v[0].r=v[0].g=v[0].b=0;v[1]=v[0];}
        preparation.seen=false;
        assert(graphics_light(v,n,s));
        MeshPacket p{};
        p.n=n;p.view=t.rect;p.fit=1;p.xscale=t.xscale;p.yscale=t.yscale;
        p.alpha=blend==0?128:blend==3?64:255;
        p.state={solid_white,blend==2?mesh::subtract_blend:blend?SDL_BLENDMODE_ADD:SDL_BLENDMODE_BLEND,
                 clip,0,0,true,n>=2};
        bool affine=false;
        unsigned outside=15;
        for(unsigned i=0;i<n;++i){
            auto& a=p.points[i]=v[i];
            a.x+=s.ox;a.y+=s.oy;
            affine|=a.q==1;p.state.depth&=a.inv_depth>0;
            float x=(a.x-p.view.x)*p.xscale,y=(a.y-p.view.y)*p.yscale;
            outside&=unsigned(x<clip.x-2.f)|(unsigned(x>clip.x+clip.w+2.f)<<1)|
                     (unsigned(y<clip.y-2.f)<<2)|(unsigned(y>clip.y+clip.h+2.f)<<3);
        }
        if(affine)for(unsigned i=0;i<n;++i)p.points[i].q=1;
        auto a=p.points[0],b=p.points[1];
        if(n==2&&blend==1&&a.x==b.x&&a.y==b.y&&a.r==0&&a.g==0&&a.b==0){
            assert(!preparation.seen);++resets;continue;
        }
        assert(preparation.seen&&preparation.packet.local);
        fast.vertices.clear();base.vertices.clear();
        fast.batches.clear();base.batches.clear();
        if(!outside)prepare_mesh(p,base);
        std::fill_n(v,4,Vertex{}); // producer is free to recycle its input
        prepare_mesh(preparation.packet,fast);
        assert(fast.vertices.size()==base.vertices.size()&&fast.batches.size()==base.batches.size());
        if(base.batches.empty())continue;
        ++emitted;depth+=p.state.depth;
        auto x=fast.batches[0];const auto& y=base.batches[0];
        if(x.road_basis){
            assert(x.road_basis==pixel_basis);
            for(auto& v:fast.vertices){
                const float input[]={v.x,v.y,v.z,1};
                float clip[4]{};
                for(unsigned i=0;i<4;++i)for(unsigned j=0;j<4;++j)
                    clip[i]+=input[j]*pixel_basis[4*j+i];
                v.x=clip[0];v.y=clip[1];v.z=clip[2];v.w=clip[3];
            }
            x.road_basis=nullptr;
        }
        assert(compatible(x,y)&&x.first==y.first&&x.count==y.count&&x.page==y.page&&
               x.compact_quads==y.compact_quads&&!std::memcmp(&x.bounds,&y.bounds,sizeof(x.bounds)));
        assert(!std::memcmp(fast.vertices.data(),base.vertices.data(),base.vertices.size()*sizeof(mesh::Vertex)));
    }
    assert(emitted&&depth&&resets);
    std::printf("150000 draws, %u emitted, %u depth, %u line resets\n",emitted,depth,resets);
}
}
int main(){nfs4vita::stars();nfs4vita::tyres();nfs4vita::test();}
'''


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--compiler', default='clang++')
    args = parser.parse_args()
    code = (NATIVE/'renderer_gxm.cpp').read_text()

    def region(first, last):
        start = code.index(first)
        return code[start:code.index(last, start)]

    source = (HEAD + region('struct Rect{', 'SDL_Window *window') +
              region('struct { Target* target;', '#endif') +
              region('bool same(Rect', 'bool submit_geometry') +
              region('struct PixelBounds {', '#ifdef NFS4_DIRECT_GXM') +
              'std::vector<Batch> batches;\n' +
              region('bool compatible(', '#ifdef NFS4_DIRECT_GXM') +
              region('struct MeshPacket {', 'void commit_mesh(') +
              QUEUE + region('struct Key{','struct Image {') +
              'struct Cutout{};\n' + TYRES + region('bool graphics_tyre(', '#endif') + TEST)
    with tempfile.TemporaryDirectory() as folder:
        cpp = Path(folder)/'test.cpp'
        exe = cpp.with_suffix('.exe')
        cpp.write_text(source)
        subprocess.run([args.compiler, '-std=c++17', '-O2', '-ffp-contract=off', '-I', NATIVE,
                        cpp, '-o', exe], check=True)
        subprocess.run([exe], check=True)


if __name__ == '__main__':
    main()
