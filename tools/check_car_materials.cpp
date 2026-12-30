// Exercise the actual resident mesh builder without exposing a runtime test API.
// clang++ -std=c++17 -O2 -fno-access-control -DNFS4_DIRECT_DRAWS -Ivita tools/check_car_materials.cpp vita/scene_geometry.cpp vita/scene_meshes.cpp vita/memory.cpp -o check-cars
#include "race_scene_render.hpp"
#include <cassert>
#include <cstdio>
#include <cstdlib>

using namespace nfs4vita;
namespace nfs4vita {
u16 vram[512][1024]{};
u16 sample_page(unsigned page,unsigned,int u,int v){
    assert(page==256);
    return vram[v][u];
}
bool Disc::find(const char*,DiscFile&){std::abort();}
bool Disc::read(const DiscFile&,u32,void*,u32){std::abort();}
void select_overlay(Overlay){std::abort();}
[[noreturn]] void unavailable(const char*,u32){std::abort();}
}
struct Devices final : Memory::Bus {
    u32 read(u32,unsigned) override {std::abort();}
    void write(u32,unsigned,u32) override {std::abort();}
};
struct Backend {
    struct Surface {float u,v;u32 color;};
    static Surface* surface(unsigned);
    using Texture=int;
    struct Buffers {
        bool upload(const scene_geometry::ResidentMeshData& data){return data.indices.size()==3;}
    };
    static Texture create_texture(bool){return 1;}
    static void destroy_texture(Texture){}
    static inline u32 texel;
    static void upload_texture(Texture,int,int,int w,int,const u32* pixels){texel=pixels[w+1];}
};
using Scene=RaceSceneRenderer<Backend>;
static void check_overlays(){
    static Devices bus;
    static Memory ram(bus);
    Scene::RaceSceneStorage storage{};
    RaceSceneFrame frame{};
    RaceSceneCar car{};
    constexpr u32 model=0x80020000,points=model+64,face=model+128,materials=model+256,overlay=model+512;
    car.part.model=model;
    car.materials=materials;
    car.overlay=overlay;
    car.plate_offsets={20,7,40,9};
    ram.WriteU16(model,3);
    ram.WriteU16(model+2,1);
    ram.WriteU32(model+16,points);
    ram.WriteU32(model+24,face);
    ram.WriteU16(points+6,32);
    ram.WriteU16(points+14,32);
    ram.WriteU8(face+4,1);
    ram.WriteU8(face+5,2);
    ram.WriteU16(face+8,1);
    ram.WriteU16(face+10,256);
    for(unsigned id=0;id<4;id++){
        ram.WriteU16(materials+16*id+6,256);
        ram.WriteU16(materials+16*id+14,1);
        if(id)ram.WriteU32(overlay+4*(id-1),id|((50+id)<<16)|(12<<24));
    }
    for(int v=0;v<256;v++)for(int u=0;u<256;u++)vram[v][u]=u+256*v+1;
    auto check=[&](int x,int y){
        Backend::texel=0;
        const auto* part=Scene::prepare_scene_car(storage,ram,car,frame);
        assert(part&&part->draws.size()==1);
        assert(part->has_plate==(car.shift==0&&car.variants==0));
        if(Backend::texel!=texture_colour(vram[y][x],0,-1))
            std::fprintf(stderr,"Expected texel (%d,%d) %08x, got %08x\n",x,y,texture_colour(vram[y][x],0,-1),Backend::texel);
        assert(Backend::texel==texture_colour(vram[y][x],0,-1));
        assert(Scene::prepare_scene_car(storage,ram,car,frame)==part);
        return part;
    };
    const auto* clean=check(20,7);
    car.shift=0x10000;
    check(0,0);
    car.shift=0x10206;
    check(6,2);
    frame.car_variants.emplace_back();
    car.variants=1;
    for(unsigned i=1;i<=3;i++){
        frame.car_variants[0][0]=i;
        check(50+i,12);
    }
    ram.WriteU8(overlay+10,87);
    check(87,12);
    car.variants=0;
    car.shift=0;
    assert(Scene::prepare_scene_car(storage,ram,car,frame)==clean);
    // The traffic panel reported on Landstrasse has options 0x22. Its
    // shared selection word becomes nonzero on impact, but it still uses
    // row 170. The zero overlay is not an alternate tile at the page origin.
    constexpr unsigned options=0x22;
    static_assert(car_has_skin_shift(options)&&!car_has_overlays(options));
    static_assert(!car_has_skin_shift(9)&&car_has_overlays(9));
    car.shift=car_has_skin_shift(options)?0x1aa00:0;
    ram.WriteU32(overlay,0);
    frame.car_variants[0][0]=1;
    car.variants=car_has_overlays(options)?1:0;
    check(0,170);
    assert(car_material_variant(0x80,0x810)==2);
    assert(car_material_variant(0x4100,0x8010)==1);
}
static void check_reflections(){
    Scene::SceneModel model{};
    RaceSceneCar car{};
    Scene::SceneTile tile{};
    for(int k=-64;k<64;k++)model.normals.push_back({{0,int16_t(k),int16_t(k)},false});
    Backend::Surface data[128];
    for(int window:{0,0x4080,0x8080,0xc080}){
        car.maps[1].uv=window;
        Scene::VramSample sample{256,0,0,-1,nullptr,window};
        for(int phase=0;phase<256;phase++){
            car.scroll=u8(phase);
            Scene::fill_surface(model,car,1,tile,data);
            for(int i=0;i<128;i++){
                int x=int(data[i].u*Scene::atlas_size),y=int(data[i].v*Scene::atlas_size);
                assert(x==i&&y==i+(phase&63));
                int u=(window&128)+i,v=(window>>8)+((i+phase)&63);
                assert(sample(x,y,0)==texture_colour(vram[v][u],0,-1));
            }
        }
    }
    car.rotation[1]=4096;
    for(int base:{0,128}){
        car.maps[0].uv=base;
        Scene::fill_surface(model,car,0,tile,data);
        for(int i=0;i<128;i++)assert(int(data[i].u*Scene::atlas_size)==base+i);
    }
}
int main(){
    check_overlays();
    check_reflections();
    std::puts("PASS traffic row 170, plate, zero shift, livery, damage variants, material refresh and 131072 scrolling reflection samples");
}
