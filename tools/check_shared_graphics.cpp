// c++ -std=c++17 -O2 tools/check_shared_graphics.cpp -o check-shared
// No SDK, game runtime, or renderer include directory is needed.
#include "../shared/graphics/vehicle_presentation.hpp"
#include "../shared/graphics/scene_scroll.hpp"
#include "../shared/graphics/track_lighting.hpp"
#include "../shared/graphics/effect_rules.hpp"
#include "../shared/graphics/preview_material.hpp"
#include "../shared/graphics/ui_rules.hpp"
#include "../shared/graphics/ui_sampling.hpp"
#include "../shared/graphics/track_builder.hpp"
#include <cmath>
#include <cassert>
#include <cstdio>

namespace {
using namespace nfs4::graphics;
using U32=std::uint32_t;
struct Memory {
    std::array<std::uint8_t,256> bytes{};
    auto mapped_span(U32 address,U32 count,bool) const {
        return address<=bytes.size()&&count<=bytes.size()-address?bytes.data()+address:nullptr;
    }
    std::uint8_t ReadU8(U32 a) const {return a<bytes.size()?bytes[a]:0;}
    std::uint16_t ReadU16(U32 a) const {return ReadU8(a)|(ReadU8(a+1)<<8);}
    U32 ReadU32(U32 a) const {return ReadU16(a)|(U32(ReadU16(a+2))<<16);}
};
struct Reader {
    struct View {};
    const Memory& memory;
    bool transform(U32,U32,VehiclePart::Transform&) const {return false;}
    VehiclePart::Transform camera(const View&,const TrackLighting::Position&) const {return {};}
};
struct Vertex {float x,y,z; U32 color;};
}

static void preview_footprint(){
    struct Layer {unsigned page,palette;std::uint8_t uv[6];};
    // Compare byte UVs and sampler identity with the original float scan.
    for(unsigned i=0;i<65536;++i){
        Layer layer{i&511u,i^0x8234u,{}};
        for(int j=0;j<6;++j)layer.uv[j]=std::uint8_t(i*(1+j*4)+(i>>8)*(9-j));
        bool semi=(i&1024)!=0,reflect=(i&2048)!=0,subtract=(i&4096)!=0;
        const auto p=PreviewMaterial::resolve(layer,semi,reflect,subtract);
        float x0=255,y0=255,x1=0,y1=0;
        for(int j=0;j<6;j+=2){
            x0=std::min(x0,float(layer.uv[j]));x1=std::max(x1,float(layer.uv[j]));
            y0=std::min(y0,float(layer.uv[j+1]));y1=std::max(y1,float(layer.uv[j+1]));
        }
        const int mask=reflect?63:0;
        assert(p.l==(int(x0)&~mask)&&p.r==(int(x1)|mask));
        assert(p.t==(int(y0)&~mask)&&p.b==(int(y1)|mask));
        assert(p.page==(layer.page&0x19f));
        assert(p.clut==((layer.page&256)?0u:layer.palette&32767u));
        const int mode=semi?int((layer.page>>5)&3):-1;
        assert(p.blend==mode&&p.two==(mode==1||mode==3||(mode==2&&subtract)));
    }
}

static void moving_horizon(){
    // Celtic Ruins alternates mirrored cloud tiles across 4-bit pages
    // and stacks the landscape strips in separate 64-row atlas bands.
    using Sky=EffectRules;
    static_assert(Sky::DomeEdge(5,8709,6,8709,75,63)==0x063f4bu);
    static_assert(Sky::DomeEdge(6,8709,5,8709,203,127)==0x057fcbu);
    static_assert(Sky::DomeEdge(5,8709,0x86,8709,75,63)==0u);
    static_assert(Sky::DomeEdge(5,8709,6,8710,75,63)==0u);
    static_assert(Sky::HorizonJoin(0,155,0,141));
    static_assert(!Sky::HorizonJoin(128,191,64,123));
    for(unsigned a:{0u,64u,128u})for(unsigned b:{0u,64u,128u}){
        assert(Sky::HorizonJoin(a,a+63,b,b+63));
        assert(Sky::HorizonMargin(63,63,195,143)==0);
        assert(Sky::HorizonFraction(180,90,90,63)==1);
        const auto edge=Sky::HorizonEdge(132,((b+63)<<8)|70);
        for(unsigned row=0;row<=63;row++)
            assert(((edge>>8)&255)-((a+63)-(a+row))==b+row);
    }
    std::puts("PASS Celtic Ruins cross-page sky and stacked landscape");
    // Route Adonf uses both shorter crops beside a 155-row panel.
    // Changing the pitch must never change the inferred texture height.
    // Feeding a perspective-corrected y into HorizonFraction made it
    // intermittently infer a different integer height during camera pans.
    using Rules=EffectRules;
    for(int rows : {141,143,155}){
        const int weight=rows*65536/155;
        for(int step=-512;step<=512;++step){
            const float bottom=180.f+step*.0625f,top=bottom-150.f;
            const float z0=32000.f,z1=z0+step*32.f;
            const float cut=Rules::HorizonCoordinate(bottom,top,weight);
            const float depth=Rules::HorizonDepth(z0,z1,weight);
            const float fraction=Rules::HorizonFraction(bottom,top,cut,float(rows));
            assert(fraction==rows/155.f);
            const double t=weight/65536.0;
            assert(std::abs(depth*((1-t)/z0+t/z1)-1)<1e-6);
            const float y=bottom+(top-bottom)*Rules::HorizonProject(fraction,1.f/z0,1.f/z1);
            const double expected=bottom+(top-bottom)*(rows*double(z1))/((155-rows)*double(z0)+rows*double(z1));
            assert(std::abs(y-expected)<.0001);
        }
    }
    assert(Rules::HorizonDepth(0,1,32768)==0);
    assert(Rules::HorizonDepth(1,0,32768)==0);
    std::puts("PASS stable panorama crops over 3075 camera samples");
}

static void scrolling_labels(){
    // Match the old GXM coverage test on both sides of the 115 x 11
    // menu label, including intermediate widths in the opening animation.
    for(int w=0;w<=320;++w)for(int h=1;h<=32;++h)for(bool right:{false,true}){
        const int outer=right?10+w-2:12;
        const int inner=right?outer-(w>>3):10+(w>>3);
        const int width=std::abs(inner-outer),shortSide=h-1-4;
        const bool old=width>=4&&width<=32&&shortSide>=4&&shortSide<=18;
        const bool cover=UiRules::ScrollCover(inner-outer,h-1,false);
        assert(cover==old);
        assert(UiRules::ScrollOuter(outer,inner,cover)==outer+(old?(outer>inner?1:-1):0));
        assert(UiRules::ScrollInset(cover)==(old?0:2));
        assert(UiRules::ScrollTint(cover)==(old?0xffffffu:0x808080u));
        assert(!UiRules::ScrollCover(inner-outer,h-1,true));
    }
    std::puts("PASS 20544 scrolling label edges and race exclusions");
}

static void effects_and_ui(){
    static_assert(!EffectRules::FlareTextureAfterScene(true,4094u)); // sun or moon
    static_assert(EffectRules::FlareTextureAfterScene(true,0u));    // lens ghost
    static_assert(EffectRules::FlareTextureAfterScene(false,0u));
    static_assert(EffectRules::FlareTextureAfterScene(false,512u));
    static_assert(EffectRules::LampDepth(-100.0)==1.0f);
    static_assert(EffectRules::LampBias(1024)==2.0f);
    static_assert(EffectRules::DrawRain(-1023,511)&&!EffectRules::DrawRain(0,-512));
    static_assert(EffectRules::RainX(-5,2)==-3&&EffectRules::RainY(1,-4)==-1);
    static_assert(EffectRules::SplashColor(33)==0xfcfcfcu);
    static_assert(EffectRules::InRange(9,12)&&!EffectRules::InRange(10,12));
    static_assert(UiRules::GlyphRow(0x0fff0000,4,true)==2);
    static_assert(UiRules::Needle(-65536,true)==4&&UiRules::Needle(-65536,false)==46);
    static_assert(UiRules::MirrorU(0,1)==255&&UiRules::MirrorShift(2)==-3);
    static_assert(UiRules::VideoX(2)==473&&UiRules::VideoU(1,true)==96);
    static_assert(UiRules::Coordinate(1024)==-1024&&UiRules::Coordinate(-1025)==1023);
    static_assert(UiSampling::TileBias(48,47)==0&&UiSampling::TileBias(48,48)==-.5f);
    static_assert(UiSampling::TileBias(-48,48)==.5f&&UiSampling::TileBias(-48,-48)==-.5f);
    for(int i=-256;i<256;++i)for(int j=-256;j<256;++j){
        int shade=j>>(((i-8)*16)&31);
        assert(EffectRules::Palette(4,i,8,j)==0x8012236cu+128+2*std::clamp(shade,0,15));
        float bias=!i||!j||std::abs(j)+1==std::abs(i)?0.f:(i*j>0?-.5f:.5f);
        assert(UiSampling::TileBias(float(i),float(j))==bias);
    }
    struct Shape {const char* name;int width,height;};
    assert(train_panel(Shape{"TRNI",64,32})&&!train_panel(Shape{"TRN1",64,32}));
    assert(!train_panel(Shape{"TRNZ",65,32}));
    static_assert(sizeof(TrackLayout<false,true>::Tile)<sizeof(TrackLayout<true,false>::Tile));
}

int main(){
    scrolling_labels();
    moving_horizon();
    effects_and_ui();
    preview_footprint();
    Memory m;
    m.bytes[4]=19;
    const int fog[]={16*115,16*64,16*2,0,1<<23,2048};
    TrackLighting light;
    light.setup(m,0,256,fog);
    assert(light.sample(m,{},Vertex{0,0,4,1},-1,4,nullptr)==0x012043);
    m.bytes[32]=0x80;
    m.bytes[34]=3;
    m.bytes[44]=17;
    std::array<std::uint16_t,4> uv{0x0201,0x0202,0x0203,0x0204};
    int top=2,bottom=2;
    std::vector<SceneScroll> windows;
    const auto records=AnimationTable{32,1}.index(m);
    assert(bind_scroll(m,records,17,64,uv,top,bottom,windows)==1);
    m.bytes[65]=1;
    assert(top==0&&bottom==0&&uv[3]==4&&windows[0].sample(m)==1);
    Reader source{m};
    VehiclePart wheel{0,47,0,0,0};
    auto pose=wheel.begin(source,nullptr);
    assert(!pose.valid);
    pose.valid=true;
    pose.travel_axis={0,1,0};
    pose.travel[0]=14;
    VehiclePart::Transform part{};
    float depth=4;
    std::array<float,3> slope{};
    std::array<float,4> clip{};
    assert(wheel.present(source,pose,part,depth,slope,clip));
    assert(part[3][1]==14&&depth==0);
    const VehiclePart body{0,41,0,0,0};
    assert(!body.present(source,pose,part,depth,slope,clip));
    assert(part[3][1]==14);
    std::puts("PASS shared graphics without a platform SDK");
}
