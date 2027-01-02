// Use the generated game.hpp and precision.hpp from each direct build:
// clang++ -std=c++17 -DNFS4_DIRECT_DRAWS -Ivita -I<generated> tools/check_portable_hud.cpp vita/direct_ui.cpp vita/memory.cpp -o check-hud
// Add -D__SWITCH__ for Nintendo Switch.
#include "portable_hud.hpp"
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <vector>

using namespace nfs4vita;
using namespace nfs4vita::direct;
using ui::Atlas;
using nfs4::graphics::display;

namespace {
struct NoDevices final : Memory::Bus {
    u32 read(u32,unsigned) override{std::abort();}
    void write(u32,unsigned,u32) override{std::abort();}
};
std::vector<Draw> commands;
std::vector<u8> map;
unsigned uploads=0;
constexpr u32 gp=0x800b0000,road=0x80020000,car=0x80032000,rival=0x80033000;
constexpr u32 sprites=0x80036000,second=0x80037000;
u32 define(Memory& m,int id,int width,int height){
    const u32 a=hud::templates+20*id,uv=0x1e820000u+id;
    m.WriteU32(a,uv);
    m.WriteU16(a+16,width);m.WriteU16(a+18,height);
    return uv;
}
void expect(const Draw& d,Atlas atlas,int cell){
    const auto& g=ui::grids[int(atlas)];
    unsigned expected=atlas==Atlas::Map?2:1;
#ifdef __SWITCH__
    if(atlas==Atlas::Font){
        expected=ui::font_atlas;
        assert(g.w==76&&g.h==76&&g.columns==16&&g.count==288);
    }
#endif
    assert(d.state.ui_atlas==expected);
    assert(d.v[0].u==g.x+2+cell%g.columns*g.w);
    assert(d.v[0].v==g.y+2+cell/g.columns*g.h);
    assert(d.v[3].u-d.v[0].u==g.w-4&&d.v[3].v-d.v[0].v==g.h-4);
}
void marker(Cpu& c,Memory& m,u32 ra){
    c.RA=ra;c.A1=122;c.A2=12;c.A3=13;
    m.WriteU32(c.SP+16,0x808080);
    DrawMarker(c,m);
}
} // namespace

// Keep the real handheld queue builders, guest memory and view callbacks.
// Replace the renderer and the tiny subset of game functions they invoke.
namespace nfs4::graphics { void save_driving(){std::abort();} }
namespace nfs4vita {
bool Display_RaceActive=true;
void select_overlay(Overlay){std::abort();}
void Interrupts_Poll(Cpu&,Memory&){}
void nfs4_shapetoclutid(Cpu&,Memory&){std::abort();}
void nfs4_Hud_BuildTach__Fi(Cpu&,Memory&){}
void nfs4_DashHUD_HUDCalc__Fi(Cpu&,Memory&){}
void nfs4_fixedsincos(Cpu& c,Memory& m){
    m.WriteU32(c.A1,16384);m.WriteU32(c.A2,32768);
}
void nfs4_Hud_BuildMapMarkers__Fi(Cpu& c,Memory& m){
    c.S4=0x80031000;c.S6=c.S4+4;
    m.WriteU32(c.S4,rival);m.WriteU32(c.S6,rival);
    marker(c,m,0x800d6900);marker(c,m,0x800d6b4c);
}
void nfs4_Hud_BuildRadar__Fi(Cpu& c,Memory& m){
    c.S1=0x80031000;m.WriteU32(c.S1,rival);
    marker(c,m,0x800d7ca4);marker(c,m,0x800d7de0);
    c.V0=c.S6;
}
namespace direct {
int anchor=0;
bool OwnsView(Memory&,u32 id){return id==1;}
void begin_hud(Cpu&,Memory&,u32){commands.clear();}
void finish_hud(){}
void SetColor(Vertex& v,u32 tint){v.r=u8(tint);v.g=u8(tint>>8);v.b=u8(tint>>16);}
void queue(Memory&,const Draw& draw,u32,bool){commands.push_back(draw);}
bool ui::map_pixels(const u8* bytes,int width){
    assert(width==196);
    map.assign(bytes,bytes+4*width*width);
    ++uploads;
    return true;
}
} // namespace direct
} // namespace nfs4vita

static void menu(Cpu c,Memory& m){
    constexpr u32 help=0x80040000,screen=0x80042000,glyph=0x80048000;
    m.WriteU32(0x80052ef4,help);
    m.WriteU32(0x80051c54,screen);
    auto shape=[&](u32 descriptor)->const Draw&{
        auto d=rectangle(20,20,40,32,0x808080);
        MenuShape(m,d.v,Material{},descriptor);
        return commands.back();
    };
    c.A0=50;c.A1=10;c.A2=glyph+32;c.A3=22;
    m.WriteU32(c.SP+20,glyph);
    m.WriteU16(glyph,'A');m.WriteU8(glyph+2,6);m.WriteU8(glyph+3,8);
    m.WriteU32(c.GP+0x1308,0x806040);
    for(int style=0;style<5;++style){
        display.modern_ui=style>=2;
        display.smooth_ui=style==1||style>=3;
        display.hd_ui=style==4;
        auto& prompt=shape(help+12*32);
        if(style>=2)expect(prompt,Atlas::Prompt,14);
        else assert(!prompt.state.ui_atlas);
        auto& arrow=shape(help+57*32);
        if(style==4)expect(arrow,Atlas::Menu,2);
        else assert(!arrow.state.ui_atlas);
        m.WriteU8(c.GP+0x1312,6);
        FontGlyph(c,m);
        if(style==4)expect(commands.back(),Atlas::Font,33);
        else assert(!commands.back().state.ui_atlas);
    }
    for(int face=0;face<3;++face){
        constexpr int widths[]={6,9,3};
        m.WriteU8(c.GP+0x1312,widths[face]);
        FontGlyph(c,m);
        expect(commands.back(),Atlas::Font,face*96+33);
        assert(commands.back().v[0].r==64&&commands.back().v[3].x==56);
        ReflectedFontGlyph(c,m);
        expect(commands.back(),Atlas::Font,face*96+33);
        assert(commands.back().v[0].y>commands.back().v[2].y);
    }
    m.WriteU8(c.GP+0x1312,5);
    m.WriteU16(glyph,'g');
    FontGlyph(c,m);
    expect(commands.back(),Atlas::Font,2*96+'g'-32);
    // A descriptor slot can also belong to a background or a preview.
    constexpr u32 edge=screen+271*32;
    m.WriteU16(edge+16,7);m.WriteU16(edge+18,6);
    expect(shape(edge),Atlas::Menu,3);
    m.WriteU16(edge+16,128);
    assert(!shape(edge).state.ui_atlas&&!shape(edge+1).state.ui_atlas);
    m.WriteU16(glyph,0x123);
    FontGlyph(c,m);
    assert(!commands.back().state.ui_atlas&&commands.back().v[0].u==22);
    commands.clear();
}

static void instruments(Cpu& c,Memory& m){
    for(int i=0;i<10;++i){
        u32 uv=define(m,44+i,18,14);
        m.WriteU32(0x80111f34+4*i,uv);
        const auto art=hud::element(m,37,uv,18,14);
        assert(art.atlas==Atlas::Hud&&art.cell==i);
        const auto timer=hud::element(m,12,uv,10,9);
        assert(timer.atlas==Atlas::Font&&timer.cell==192+'0'+i-32);
        c.A1=hud::templates+(44+i)*20;c.A2=123;c.A3=202;
        m.WriteU32(c.SP+16,0x806040);m.WriteU32(c.SP+32,0x503010);
        HudSpeedDigit(c,m);
        expect(commands.back(),Atlas::Hud,i);
        assert(commands.back().v[0].r==64&&commands.back().v[3].r==16);
    }
    assert(!hud::element(m,37,0xffffffff,18,14));
    assert(!hud::element(m,37,m.ReadU32(hud::templates+44*20),10,14));
    assert(hud::artwork(103).cell==hud::artwork(79).cell);
    assert(!hud::artwork(120)&&!hud::artwork(-1)&&!hud::artwork(175));
    for(int i=0;i<36;++i){
        define(m,132+i,7,7);c.A0=132+i;c.A1=5;c.A2=9;c.A3=0x808080;
        HudSprite(c,m);
        expect(commands.back(),Atlas::Labels,i);
        assert(c.V0==0x70007&&c.V1==7);
    }
    for(int id:{18,19}){
        define(m,id,5,6);c.A1=hud::templates+id*20;
        HudPauseArrow(c,m);
        expect(commands.back(),Atlas::Menu,4+id-18);
    }
    for(int id:{168,169,170,174}){
        define(m,id,9,6);c.A0=id;c.A1=24;c.A2=17;c.A3=0x808080;
        HudSprite(c,m);
        assert(commands.back().state.ui_atlas==1&&c.V1==9&&c.V0==0x60009);
        assert(commands.back().v[0].v>=ui::grids[int(Atlas::Prompt)].y);
        assert(commands.back().v[0].v<ui::grids[int(Atlas::Prompt)].y+96);
    }
    commands.clear();
    c.S0=0x1e820101;c.S7=14;c.S4=7;
    m.WriteU32(c.SP+28,32768);m.WriteU32(c.SP+24,16384);
    TachNeedle(c,m);
    assert(commands.size()==4&&commands[3].state.ui_atlas==1);
    assert(commands[0].v[0].x==19&&commands[0].v[0].y==16.5f);
    assert(commands[1].v[0].x==-.5f&&commands[1].v[0].y==6.75f);
    const auto& face=ui::grids[int(Atlas::Dial)];
    assert(std::abs(commands[3].v[0].u-(face.x+2+43.5f/86*(face.w-4)))<.001f);
}

static void sprites_and_replay(Cpu& c,Memory& m){
    m.WriteU32(c.GP+0x18d4,sprites);m.WriteU32(c.GP+0x18d8,second);
    auto setup=[&](u32 e,int id,int w,int h,int x,int y){
        m.WriteU32(e+4,0x808080);
        m.WriteU32(e+8,x|(y<<16));
        m.WriteU32(e+12,define(m,id,w,h));
        m.WriteU32(e+16,w|(h<<16));
    };
    for(u32 player:{sprites,second}){
        for(auto& pair:std::initializer_list<std::pair<int,int>>{
            {0,77},{4,106},{5,125},{7,125},{9,125},{11,125},{51,108},{52,109},{52,110},
            {53,63},{54,0},{55,111},{56,114},{56,117},{57,3},{57,13},{67,21},{70,25},
            {41,28},{48,35},{49,26},{50,27},{38,71},{39,59},{40,62},{10,119}}){
            u32 e=player+20*pair.first;
            setup(e,pair.second,7,7,220,19);
            Sprite(c,m,e);
            auto art=hud::artwork(pair.second);
            expect(commands.back(),art.atlas,art.cell);
            assert(commands.back().identity==e+4&&commands.back().side==2);
        }
        u32 gauge=player+20;
        setup(gauge,128,55,32,13,14);
        // Gears 1 through 6, neutral and reverse share one shaded socket.
        // Cutting out the original sprite rectangle removes its HD backing.
        for(int i=0;i<8;++i){
            const u32 digit=player+(41+i)*20;
            setup(digit,28+i,13,5,19,38);
            commands.clear();
            Sprite(c,m,gauge);
            Sprite(c,m,digit);
            assert(commands.size()==2);
            const auto& frame=commands[0];
            expect(frame,Atlas::Hud,20);
            assert(frame.identity==gauge+4&&frame.side==2);
            assert(frame.v[0].x==13&&frame.v[0].y==14&&frame.v[3].x==68&&frame.v[3].y==46);
            const auto& glyph=commands[1];
            expect(glyph,Atlas::Hud,10+i);
            assert(glyph.identity==digit+4&&glyph.side==frame.side);
            assert(glyph.v[0].x==19&&glyph.v[0].y==38&&glyph.v[3].x==32&&glyph.v[3].y==43);
        }
        display.hd_ui=false;
        commands.clear();
        Sprite(c,m,gauge);
        assert(commands.size()==1&&!commands[0].state.ui_atlas&&commands[0].identity==gauge+4);
        display.hd_ui=true;
    }
    u32 camera=sprites+54*20;
    setup(camera,0,31,19,32,48);
    setup(camera+60,5,17,5,40,59);
    commands.clear();Sprite(c,m,camera);Sprite(c,m,camera+60);
    assert(commands.size()==2);expect(commands[0],Atlas::Extras,0);expect(commands[1],Atlas::Extras,5);
    for(auto flag:{&display.modern_ui,&display.hd_ui,&display.smooth_ui}){
        *flag=false;commands.clear();
        Sprite(c,m,camera);
        assert(commands.size()==4);
        for(const auto& d:commands)assert(!d.state.ui_atlas);
        *flag=true;
    }
}

static void track_map(Cpu& c,Memory& m){
    define(m,120,48,48);define(m,122,4,4);
    m.WriteU32(0x801144a4+0xb4+0x450,1);
    c.S3=1;c.A0=1;
    assert(TryRenderMap(c,m)&&uploads==0&&!commands[2].state.ui_atlas);
    m.WriteU32(0x8013dab4,road);m.WriteU32(0x8013dabc,6);
    m.WriteU32(gp+0x1418,100);m.WriteU32(gp+0x141c,100);
    m.WriteU32(gp+0x13ec,65536);
    int course[][2]={{20,20},{23,20},{23,23},{20,23},{17,23},{17,20}};
    for(int i=0;i<6;++i){
        m.WriteU32(road+i*32,course[i][0]*100-2250);
        m.WriteU32(road+i*32+8,2550-course[i][1]*100);
    }
    m.WriteU16(rival+8,1);
    anchor=1;
    auto render=[&](){c.A0=1;assert(TryRenderMap(c,m));assert(commands.size()==4);};
    render();
    assert(uploads==1&&map[3]==0);
    constexpr int width=hud::Route::width;
    auto pixel=[](int x,int y){return map[4*((y*4+2)*width+x*4+2)];};
    assert(pixel(20,18)>180&&pixel(20,15)<40);
    expect(commands[2],Atlas::Map,0);
    for(int i=0;i<2;++i){
        expect(commands[i],Atlas::Hud,27);
        assert(commands[i].v[0].x==21&&commands[i].v[0].y==18&&commands[i].side==1);
    }
    m.WriteU32(0x801144d0,1);
    render();
    assert(uploads==1&&commands[0].v[0].x==20&&commands[2].v[0].x==45&&commands[2].v[1].x==-3);
    m.WriteU32(road+32,100);
    render();
    assert(uploads==2&&commands[0].v[0].x==19.5f);
    m.WriteU32(0x8013dabc,8193);
    render();
    assert(uploads==2&&!commands[2].state.ui_atlas&&commands[0].v[0].x==12);
    m.WriteU32(0x801144d0,0);
    anchor=0;
}

static void radar(Cpu& c,Memory& m){
    m.WriteU32(0x801144a4+0xb4+0x450,0);
    m.WriteU32(0x80110570+0x110,car);
    m.WriteU32(car+0xf0,65536);m.WriteU32(car+0x110,65536);
    m.WriteU32(car+0xa0,1000<<16);
    m.WriteU32(rival+0xa0,(1008<<16)+32768);m.WriteU32(rival+0xa8,5<<16);
    auto render=[&](int variant,float x,float y){
        const auto a=UiRules::RadarShape(variant);
        m.WriteU16(a+16,23);m.WriteU16(a+18,48);
        c.S3=1;c.S6=variant;c.A0=1;
        assert(TryRenderMap(c,m)&&commands.size()==5);
        for(int i=0;i<2;++i){
            expect(commands[2+i],Atlas::Radar,variant==1?0:1);
            assert(commands[i].v[0].x==x-2&&commands[i].v[0].y==y-2);
        }
        assert(commands[2].v[0].x==0&&commands[3].v[0].x==46);
        assert(commands[2].v[1].x==23&&commands[3].v[1].x==23);
    };
    render(1,31.5f,21.5f);render(2,25.125f,23.375f);
    m.WriteU32(0x801144d0,1);
    render(1,14.5f,21.5f);
    m.WriteU32(0x801144d0,0);
    m.WriteU32(car+0xf0,0);m.WriteU32(car+0x110,0);
    m.WriteU32(car+0x108,65536);m.WriteU32(car+0xf8,-65536);
    render(1,18,19.75f);
}

int main(){
    NoDevices bus;
    auto memory=std::make_unique<Memory>(bus);
    Cpu c{};c.GP=gp;c.SP=0x800a0000;
    menu(c,*memory);
    instruments(c,*memory);
    sprites_and_replay(c,*memory);
    track_map(c,*memory);
    radar(c,*memory);
    std::puts("PASS portable menu, fonts, HUD, replay, gauges, labels, map projection, radar and classic fallback");
}
