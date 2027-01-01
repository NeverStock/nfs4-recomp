"""Check GXM staging code on identical inputs without timing a framebuffer read."""
from pathlib import Path
import argparse
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]


def section(name, start, stop):
    src = (ROOT / 'vita' / name).read_text(encoding='utf-8')
    i = src.index(start)
    return src[i:src.index(stop, i)]


PRELUDE = r"""
#include "surface_rules.hpp"
#include "atlas_layout.hpp"
#include <array>
#include <algorithm>
#include <cassert>
#include <cstdint>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <memory>
#include <random>
#include <vector>
using u32=uint32_t;
using u16=uint16_t;
using nfs4::graphics::SurfaceRules;
constexpr int atlas_size=nfs4::graphics::AtlasLayout::size;
struct SceneModel{
    struct Normal{std::array<int16_t,3> xyz;bool glass;};
    std::vector<Normal> normals;
};
struct SceneTile{int x,y;};
struct Surface{float u,v;u32 color;};
struct RaceSceneCar{
    u32 reflection_tint[2]{};
    struct Map{u16 uv,clut,page;} maps[2]{};
    uint8_t scroll=0;
    std::array<int16_t,10> rotation{};
    std::array<int32_t,3> translation{};
};
static u32 modulate(u32 color){return color|0xff000000u;}
namespace mesh{
    std::vector<std::unique_ptr<u32[]>> pool;
    u32* reserve_colors(unsigned n){
        pool.push_back(std::make_unique<u32[]>(n));
        return pool.back().get();
    }
}
void check(bool ok,const char*){assert(ok);}
struct Backend{
@TINT@
};
@SURFACE@
struct Outputs {
    std::array<u16,25> values{};
    void WriteU16(unsigned addr,u16 sample){values.at(addr/2)=sample;}
};
struct Display{unsigned width,height,pitch; const void* base;};
void sample(const Display& fb,unsigned disp_w,unsigned disp_h,int x0,int y0,bool valid,Outputs& m){
    const unsigned dest=0;
    unsigned white=0;
@SAMPLE@
}
int main(){
    std::mt19937 random(285);
    SceneModel model;
    for(int i=0;i<128;++i)
        model.normals.push_back({{int16_t(int(random()%8193)-4096),int16_t(int(random()%8193)-4096),
                                  int16_t(int(random()%8193)-4096)},(i&1)!=0});
    RaceSceneCar car;
    Surface a[128],b[128],c[128],d[128];
    for(int n=0;n<4096;++n){
        for(auto& i:car.rotation)i=int(random()%8193)-4096;
        for(auto& i:car.translation)i=int(random()%8193)-4096;
        car.scroll=uint8_t(n);
        car.maps[n&1].uv=u16(random());
        car.reflection_tint[0]=random();car.reflection_tint[1]=random();
        SceneTile left{int(random()%800),int(random()%800)},right{int(random()%800),int(random()%800)};
        fill_surface(model,car,n&1,left,a);
        fill_surface(model,car,n&1,right,b);
        fill_surface(model,car,n&1,left,c,&right,d);
        assert(!std::memcmp(a,c,sizeof(a))&&!std::memcmp(b,d,sizeof(b)));
    }
    struct Draw{unsigned n;u32 value;const u32* data;};
    std::vector<Draw> draws;
    for(int i=0;i<4096;++i){
        unsigned count=1+random()%256,tint=(i/11)%6;
        draws.push_back({count,tint,Backend::car_colors(tint,count)});
    }
    assert(Backend::tint_hits>0);
    for(auto& draw:draws)for(unsigned i=0;i<draw.n;++i)assert(draw.data[i]==draw.value);
    std::vector<u32> image(1024*544);
    for(auto& pixel:image)pixel=random();
    const Display fb{960,544,1024,image.data()};
    for(int i=0;i<65536;++i){
        unsigned w=i&1?320:426,h=240;
        int x=int(random()%(w+10))-5,y=int(random()%(h+10))-5;
        bool valid=(i%17)!=0;
        Outputs out;
        sample(fb,w,h,x,y,valid,out);
        for(unsigned j=0;j<25;++j){
            unsigned sx=x+j%5,sy=y+j/5;
            u16 word=0;
            if(valid&&sx<w&&sy<h){
                unsigned ix=(sx*2+1)*fb.width/(2*w),iy=(sy*2+1)*fb.height/(2*h);
                u32 rgb=image.at(iy*fb.pitch+ix);
                word=((rgb>>3)&31)|((rgb>>6)&992)|((rgb>>9)&31744);
            }
            assert(out.values[j]==word);
        }
    }
    std::puts("GXM staging passed: 1048576 reflection vertices, 4096 retained tint draws, 1638400 visibility pixels");
}
"""


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--cxx', default='c++')
    args = parser.parse_args()
    code = PRELUDE.replace('@TINT@', section('renderer_gxm.cpp', 'struct TintStream', 'static inline unsigned culled='))
    code = code.replace('@SURFACE@', section('race_scene_render.hpp', 'static void fill_surface', 'static bool draw_reflection'))
    code = code.replace('@SAMPLE@', section('boot_video.cpp', 'unsigned columns[5]', 'if(motion_capture_enabled())'))
    with tempfile.TemporaryDirectory(prefix='gxm-streams-') as tmp:
        source = Path(tmp) / 'streams.cpp'
        exe = source.with_suffix('.exe')
        source.write_text(code, encoding='utf-8')
        subprocess.run([args.cxx, '-std=c++17', '-O2', '-I', ROOT / 'shared/graphics', source, '-o', exe], check=True)
        subprocess.run([exe], check=True)


if __name__ == '__main__':
    main()
