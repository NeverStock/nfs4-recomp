// Host test. Use the generated directory from a portable build for precision.hpp.
// clang++ -std=c++17 -Ivita -Ibuild/vita/generated tools/check_portable_prompts.cpp vita/memory.cpp -o check-prompts
// Repeat with -D__SWITCH__ for the Nintendo layout.
#include "portable_prompts.hpp"
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

using namespace nfs4vita;
using namespace nfs4vita::direct;
namespace p=nfs4vita::direct::prompts;
namespace prefs=nfs4::graphics;
static std::vector<Draw> submitted;
static unsigned saved;
namespace nfs4::graphics {void save_driving(){++saved;}}
namespace nfs4vita {void select_overlay(Overlay){std::abort();}}
namespace nfs4vita::direct {
int anchor=0;
void SetColor(Vertex& v,u32 rgb){v.r=u8(rgb);v.g=u8(rgb>>8);v.b=u8(rgb>>16);}
void queue(Memory&,const Draw& d,u32,bool){submitted.push_back(d);}
}
struct NoDevices final : Memory::Bus {
    u32 read(u32,unsigned) override {std::abort();}
    void write(u32,unsigned,u32) override {std::abort();}
};

static void check_tile(const Draw& d,ui::Atlas atlas,unsigned cell){
    const auto& g=ui::grids[unsigned(atlas)];
    assert(int(cell)<g.count&&d.state.tex&&d.state.ui_atlas==1);
    assert(d.v[0].u==g.x+2+int(cell%g.columns)*g.w);
    assert(d.v[0].v==g.y+2+int(cell/g.columns)*g.h);
    assert(d.v[3].u-d.v[0].u==g.w-4&&d.v[3].v-d.v[0].v==g.h-4);
}

static void preset(Memory& m){
    constexpr u32 it=0x80021900,port=it+32;
    m.WriteU32(it+16,port);
    assert(!p::step_preset(m,it,true));
    m.WriteU32(it+4,p::presets);
    m.WriteU8(p::presets,2);
    prefs::display.modern_ui=false;
    assert(!p::step_preset(m,it,true));
    prefs::display.modern_ui=true;
    m.WriteU8(port,2);
    assert(!p::step_preset(m,it,true));
    m.WriteU8(port,0);
    assert(!p::step_preset(m,it,false));
    assert(!saved&&p::step_preset(m,it,true)&&p::driving_guide());
    assert(m.ReadU8(p::presets)==2);
    assert(p::step_preset(m,it,true)&&!p::driving_guide()&&m.ReadU8(p::presets)==0);
    assert(p::step_preset(m,it,false)&&p::driving_guide()&&m.ReadU8(p::presets)==0);
    assert(p::step_preset(m,it,false)&&!p::driving_guide()&&m.ReadU8(p::presets)==2);
    assert(saved==4);

    constexpr u32 item=it+64,scratch=it+128;
    m.WriteU32(it+12,port);
    m.WriteU32(it+4,p::race_presets);
    m.WriteU32(p::race_presets,2);
    m.WriteU32(item+4,21);
    assert(p::Step(m,it,true)&&m.ReadU32(p::race_presets)==2);
    p::PauseChoice(m,item,scratch);
    assert(m.ReadU16(scratch)=='M');
    assert(p::Step(m,it,true)&&m.ReadU32(p::race_presets)==0);
    p::PauseChoice(m,item,scratch);
    assert(!m.ReadU16(scratch)&&!p::Step(m,it,true));

    m.WriteU32(item+0x1c,it);
    m.WriteU32(it+4,p::front_levels);
    m.WriteU8(port,1);
    const unsigned before=saved;
    m.WriteU8(p::front_levels+1,85);
    auto previous=p::FrontSlider(m,item);
    p::FrontChanged(m,previous);
    p::RaceChanged(m,p::race_levels-4);
    assert(saved==before);
    m.WriteU8(p::front_levels+1,0);
    p::FrontChanged(m,previous);
    m.WriteU32(p::race_levels+8,127);
    p::RaceChanged(m,p::race_levels+8);
    m.WriteU32(p::race_levels+8,128);
    p::RaceChanged(m,p::race_levels+8);
    assert(saved==before+2);
    for(unsigned i=0;i<4;++i)m.WriteU8(p::front_levels+i,85);
    p::Restore(m);
    assert(m.ReadU8(p::front_levels)==85&&m.ReadU8(p::front_levels+1)==0);
    assert(m.ReadU8(p::front_levels+2)==127&&m.ReadU8(p::front_levels+3)==85);
}

static void inline_text(Memory& m){
    constexpr u32 a=0x80028000;
    auto check=[&](const char* text,const char* token="",p::Key key=p::None,int span=0){
        const char* first=std::strstr(text,token);
        assert(first);
        std::memset(m.mapped_span(a-10,128,true),0,128);
        std::memcpy(m.mapped_span(a,std::strlen(text)+1,true),text,std::strlen(text)+1);
        for(u32 i=0;i<std::strlen(text);++i){
            const auto found=p::hint(m,a+i,text[i]);
            bool inside=text+i>=first&&text+i<first+std::strlen(token);
            assert(found.key==(inside?key:p::None));
            assert(found.span==(first==text+i?span:0));
        }
    };
    check("press x to select","x",p::CrossA,11);
    check("PRESS X OR I TO SELECT","X",p::CrossA,12);
    check("[+L1] POLICE BACK-UP","L1",p::L,20);
    prefs::driving.modern=true;
    check("lights (+l1)","l1",p::SquareY,19);
    prefs::driving.modern=false;
    check("PRESS R1 WHEN FINISHED","R1",p::R,21);
    check("PRESS START","START",p::Start,56);
    check("start button to update","start",p::Start,49);
    check("RESTART RACE");check("START RACE");check("R1 L1 X");check("PRESS X");
    check("PRESS START BUTTON","START",p::Start,56);
    Cpu c{};
    c.S4=a+7;c.S3='S';c.S2=52;c.A1=36;c.GP=0x80100000;c.SP=0x80180000;
    m.WriteU32(c.GP+0x1308,0x03808080);
    m.WriteU32(c.SP+20,0x80130000);
    m.WriteU8(0x80130003,7);
    assert(!p::inline_hint(c,m));
    c.RA=0x800cc8a4;
    submitted.clear();
    for(unsigned i=0;i<5;++i){
        c.S3="START"[i];
        assert(p::inline_hint(c,m)&&c.V0==3);
        ++c.S4;
    }
    assert(submitted.size()==1&&submitted.front().sprite);
    check_tile(submitted[0],ui::Atlas::Prompt,p::Start);
}

static void help_and_hud(Memory& m){
    constexpr u32 help=0x80033000;
    m.WriteU32(p::help_shapes,help);
    auto d=rectangle(18,15,34,25,0x00ffff);
    texture(d,0,0);
    assert(!p::menu(m,d,help+12*32+1)&&!p::menu(m,d,help+30*32));
    assert(p::menu(m,d,help+12*32));
    check_tile(d,ui::Atlas::Prompt,p::CrossA);
    assert(d.v[0].r==128&&d.v[0].g==128&&d.v[0].b==128);
    assert(p::menu_key(53)==p::CircleX&&p::menu_key(55)==p::SquareY);
    constexpr p::Key directions[]={p::Up,p::Down,p::Left,p::Right};
    for(unsigned i=0;i<4;++i)assert(p::menu_key(26+i)==directions[i]);
    auto race=[&](unsigned id,p::Key expected){
        submitted.clear();
        assert(p::race(m,id,10,40,9,6,0x008080)&&submitted.size()==1);
        check_tile(submitted[0],ui::Atlas::Prompt,expected);
        assert(submitted[0].sprite&&submitted[0].side==1&&submitted[0].v[0].x==11&&submitted[0].v[3].x==18);
    };
    anchor=1;
    prefs::driving.modern=true;
    assert(!p::race(m,171,1,1,9,6,0));
    race(168,p::TriangleB);race(169,p::CircleX);race(170,p::SquareY);race(174,p::Up);
    m.WriteU32(0x8013e510,1);
    race(170,p::SquareY);
    m.WriteU32(0x80114ecc+45*4,0x1234);
#ifdef __SWITCH__
    race(168,p::CircleX);race(169,p::TriangleB);race(170,p::L);race(174,p::Up);
#else
    race(168,p::TriangleB);race(169,p::CrossA);race(170,p::Down);race(174,p::CircleX);
#endif
    prefs::display.modern_ui=false;
    assert(!p::race(m,170,1,1,9,6,0)&&!p::menu(m,d,help+12*32));
    prefs::display.modern_ui=true;
    prefs::driving.modern=false;
    anchor=0;
}

static void guide(Memory& m){
    constexpr u32 screen=0x80065000,item=screen+512;
    Cpu c{};
    c.A0=screen;c.S0=screen+0x2b6c;
    m.WriteU32(0x80051ee0,screen);
    m.WriteU8(screen+0x6e,5);
    m.WriteU8(screen+0x6d,1);
    m.WriteU16(screen+0x96,1);
    c.A1=p::guide_lines+27*12;
    submitted.clear();
    prefs::display.modern_ui=false;
    assert(!ControllerHeader(c,m)&&!ControllerDiagram(c,m)&&!ControllerKey(c,m));
    assert(submitted.empty());
    prefs::display.modern_ui=true;
    prefs::display.hd_ui=false;
    prefs::display.smooth_ui=false;
    assert(ControllerHeader(c,m)&&!submitted.empty());
    check_tile(submitted.front(),ui::Atlas::Labels,(p::on_switch?'N':'P')-'A');
    submitted.clear();
    assert(ControllerDiagram(c,m)&&submitted.size()==1);
    check_tile(submitted.front(),ui::Atlas::Controller,0);
    m.WriteU16(screen+0x96,0);
    assert(ControllerDiagram(c,m)&&submitted.size()==1);
    assert(ControllerKey(c,m));
    check_tile(submitted.back(),ui::Atlas::Prompt,p::SquareY);
    for(unsigned i=0;i<3;++i){
        m.WriteU8(p::layouts+13*32+2*i+1,i?255:31);
        p::caption(m,item,screen,i);
        assert(m.ReadU16(item)==66&&m.ReadU16(item+2)==147+12*i);
    }
    prefs::driving.modern=true;
    m.WriteU8(p::layouts+12*32+1,27);
    m.WriteU8(p::layouts+12*32+3,255);
    p::caption(m,item,screen,0);
    assert(m.ReadU16(item)==66&&m.ReadU16(item+2)==131);
    p::caption_end(81,73);
    p::caption(m,item,screen,1);
    assert(m.ReadU16(item)==156&&m.ReadU16(item+2)==131);
    constexpr p::Key keys[]={p::SquareY,p::on_switch?p::CrossA:p::CircleX,
        p::on_switch?p::R:p::Up,p::on_switch?p::L:p::Down,p::on_switch?p::TriangleB:p::CrossA,
        p::on_switch?p::CircleX:p::TriangleB,p::on_switch?p::ZL:p::L,p::on_switch?p::ZR:p::R};
    constexpr unsigned lines[]={0,1,2,3,11,10,12,13};
    for(unsigned i=0;i<8;++i){
        c.A1=p::guide_lines+(lines[i]+14)*12;
        assert(ControllerKey(c,m));
        check_tile(submitted.back(),ui::Atlas::Prompt,keys[i]);
    }
    c.A1=p::guide_lines+18*12;
    submitted.clear();
    assert(ControllerKey(c,m));
    if(p::on_switch)check_tile(submitted.front(),ui::Atlas::Prompt,p::Up);
    else{
        assert(submitted.size()==4);
        check_tile(submitted.front(),ui::Atlas::Prompt,p::SquareY);
        check_tile(submitted.back(),ui::Atlas::Prompt,p::CircleX);
    }
}

int main(){
    static NoDevices bus;
    static Memory m(bus);
    preset(m);
    inline_text(m);
    help_and_hud(m);
    guide(m);
    std::puts("PASS handheld button prompts, controller guide, presets and radio bindings");
}
