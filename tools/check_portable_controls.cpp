// clang++ -std=c++17 -O2 -Ivita tools/check_portable_controls.cpp vita/memory.cpp -o check-controls
#include "driving_controls.hpp"
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <initializer_list>

using namespace nfs4vita;
namespace nfs4vita { void select_overlay(Overlay){std::abort();} }
struct NoDevices final : Memory::Bus {
    u32 read(u32,unsigned) override { std::abort(); }
    void write(u32,unsigned,u32) override { std::abort(); }
};

using Pad=DrivingControls;
struct Layout {
    bool on_switch;
    u16 gas,brake,handbrake,look,camera,up,down,radio_extra;
};

static void check_layout(Memory& m,Layout keys){
    constexpr u32 flags=0x80128002,original=83;
    Pad pad{false,keys.on_switch,0xffff};
    auto action=[&](u32 slot){return pad.button(m,Pad::map+slot*4,original);};
    auto behind=[&]{return pad.button(m,Pad::look,original);};
    m.WriteU32(flags-2,0xc558c769);
    for(u32 i=0;i<Pad::stride/4;++i)assert(action(i)==original);
    assert(behind()==original);
    pad.pedals(m,0,flags);
    assert(m.ReadU32(flags-2)==0xc558c769);

    pad.active=true;
    // Only the local pad owns the first map and the first look-behind slot.
    for(u32 i=0;i<Pad::stride;i+=4)
        assert(pad.button(m,Pad::map+Pad::stride+i,original)==original);
    assert(pad.button(m,Pad::look+4,original)==original);
    assert(pad.button(m,Pad::map-4,original)==original);
    assert(action(1)==original&&action(4)==original&&action(5)==original&&action(23)==original);
    pad.pedals(m,1,flags);
    assert(m.ReadU32(flags-2)==0xc558c769);

    pad.held=keys.handbrake;
    assert(action(6)==255&&behind()==0&&action(24)==0&&action(40)==0);
    pad.held=keys.look;
    assert(behind()==255&&action(6)==0&&action(0)==0);
    pad.held=keys.camera;
    assert(action(24)==255&&action(40)==255&&behind()==0&&action(6)==0);
    pad.held=keys.up;
    assert(action(25)==255&&action(26)==0&&action(7)==(keys.on_switch?original:0));
    pad.held=keys.down;
    assert(action(25)==0&&action(26)==255);
    pad.pedals(m,0,flags);
    assert(m.ReadU32(flags-2)==0xc5580000);

    // With no radio commands assigned, holding the modifier must not eat
    // the handbrake or camera. A populated command map redirects both.
    constexpr u32 backup=Pad::map+45*4;
    m.WriteU32(backup,0);
    pad.held=Pad::SquareY|keys.handbrake|keys.camera;
    assert(action(0)==255&&action(6)==255&&action(24)==255&&action(40)==255);
    m.WriteU32(backup,0x1234);
    assert(action(6)==0&&action(24)==0&&action(40)==0);
    pad.held=Pad::SquareY|keys.handbrake;
    assert(action(46)==255&&action(47)==0&&action(45)==0);
    pad.held=Pad::SquareY|keys.camera;
    assert(action(46)==0&&action(47)==255&&action(45)==0);
    pad.held=Pad::SquareY|keys.down;
    assert(action(45)==255&&action(26)==0&&action(46)==0&&action(47)==0);
    pad.held=Pad::SquareY|keys.up;
    assert(action(25)==0&&action(7)==(keys.on_switch?original:0));
    pad.held=Pad::SquareY|keys.radio_extra;
    assert(action(56)==255&&action(25)==0&&action(26)==0);

    if(!keys.on_switch){
        pad.held=Pad::SquareY|Pad::CircleX;
        pad.pedals(m,0,flags);
        assert(!behind()&&m.ReadU32(flags-2)==0xc55a0000);
        pad.held=Pad::SquareY|Pad::PadSelect;
        assert(action(56)==255&&action(27)==0);
    }
    for(u16 key:{keys.handbrake,keys.camera,keys.down,keys.radio_extra}){
        u16 consumed=0;
        pad.held=Pad::SquareY|key|keys.gas;
        pad.filter_chords(consumed,true);
        assert(pad.held==(Pad::SquareY|key|keys.gas));
        pad.held=key|keys.gas;
        pad.filter_chords(consumed,true);
        assert(pad.held==keys.gas);
        pad.held=0;
        pad.filter_chords(consumed,true);
        pad.held=key;
        pad.filter_chords(consumed,true);
        assert(pad.held==key);
    }
    // Pedals stay independent through radio commands and their release.
    auto pedals=[&](u16 held,u32 expected){
        pad.held=held;
        pad.pedals(m,0,flags);
        assert(m.ReadU32(flags-2)==(0xc5580000|expected));
        assert(action(25)==0&&action(26)==0);
    };
    pedals(keys.gas,0x00ff);
    pedals(Pad::SquareY|keys.gas|keys.brake,0xffff);
    pedals(Pad::SquareY|keys.brake,0xff00);
    pedals(Pad::SquareY,0);
    pedals(0,0);
    assert(behind()==0&&action(0)==0&&action(6)==0&&action(24)==0&&action(40)==0);
    assert(m.ReadU32(backup)==0x1234);
}

int main(){
    static NoDevices bus;
    static Memory ram(bus);
    check_layout(ram,{false,Pad::R,Pad::L,Pad::CrossA,Pad::CircleX,Pad::TriangleB,Pad::Up,Pad::Down,Pad::PadSelect});
    check_layout(ram,{true,Pad::ZR,Pad::ZL,Pad::TriangleB,Pad::CrossA,Pad::CircleX,Pad::R,Pad::L,Pad::R});
    std::puts("PASS Vita and Switch driving actions, shifts, radio, pedals and original controls");
}
