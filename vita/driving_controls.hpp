#pragma once
#include "controls.hpp"
#include "../shared/graphics/display_options.hpp"

namespace nfs4vita {
// Read the local pad once per Input_Update. Leave the serial pad, analog
// axes, the other player and the game's binding tables untouched.
struct DrivingControls {
    bool active;
    bool switch_pad;
    u16 held;

    static DrivingControls capture(Memory& m);
    static constexpr u32 map=0x80114ecc, stride=0x130, look=map+2*stride+22*4;
    // Active-high masks after poll_vita_pad / poll_switch_pad convert the
    // physical devices to the game's common serial order.
    enum : u16 {
        PadSelect=1, Up=1<<4, Down=1<<6, ZL=1<<8, ZR=1<<9, L=1<<10, R=1<<11,
        TriangleB=1<<12, CircleX=1<<13, CrossA=1<<14, SquareY=1<<15
    };
    // Releasing the modifier first must not shift gears, select a new
    // camera or pull the handbrake while the command button is still held.
    void filter_chords(u16& consumed,bool police){
        consumed&=held;
        if(!active)consumed=0;
        else if(held&SquareY){
            u16 commands=switch_pad?R:(PadSelect|Up|Down|CircleX);
            if(police)commands|=switch_pad?(L|TriangleB|CircleX):(CrossA|TriangleB);
            consumed|=held&commands;
        }else held&=~consumed;
    }

    u32 button(Memory& m,u32 address,u32 original) const {
        if(!active)return original;
        const bool modifier=held&SquareY;
        if(address==look){
            if(!switch_pad&&modifier)return 0;
            return held&(switch_pad?CrossA:CircleX)?255:0;
        }
        const u32 offset=address-map;
        if(offset>=stride)return original;
        // The guest distinguishes a tap from a held camera button and
        // selects the secondary map while the radio modifier is down.
        const bool radio=modifier&&m.ReadU32(map+45*4)!=0;
        u16 mask;
        switch(offset/4){
        case 0: mask=SquareY;break;
        case 6: mask=radio?0:(switch_pad?TriangleB:CrossA);break;
        case 7: return switch_pad?original:0;
        case 24: case 40: mask=radio?0:(switch_pad?CircleX:TriangleB);break;
        case 25: mask=modifier?0:(switch_pad?R:Up);break;
        case 26: mask=modifier?0:(switch_pad?L:Down);break;
        case 27:
            if(switch_pad)return original;
            mask=modifier?0:PadSelect;break;
        case 45: mask=switch_pad?L:Down;break;
        case 46: mask=switch_pad?TriangleB:CrossA;break;
        case 47: mask=switch_pad?CircleX:TriangleB;break;
        case 56: mask=switch_pad?R:PadSelect;break;
        default: return original;
        }
        return held&mask?255:0;
    }

    // The radio path skips pedal reads that share a classic binding with a
    // command. Apply both digital pedals at the common exit, even on release.
    void pedals(Memory& m,u32 player,u32 flags) const {
        if(!active||player)return;
        if(!switch_pad){
            // Up shifts on Vita. The alternate map skips the horn slot,
            // so set its flag here for Square + Circle.
            const bool horn=(held&(SquareY|CircleX))==(SquareY|CircleX);
            m.WriteU8(flags,(m.ReadU8(flags)&~2u)|(horn?2:0));
        }
        m.WriteU8(flags-2,held&(switch_pad?ZR:R)?255:0);
        m.WriteU8(flags-1,held&(switch_pad?ZL:L)?255:0);
    }
};
}
