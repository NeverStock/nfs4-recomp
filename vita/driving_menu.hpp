#pragma once
#include "../shared/graphics/display_options.hpp"
#include <cstdint>

namespace nfs4lan {
// Extend only the six-item Game Options page. The original selection and
// item pointers remain valid while the virtual seventh item has focus.
template<class Memory>
struct DrivingMenu {
    using u32=std::uint32_t;
    enum Focus { Stock, Item, Page } focus=Stock;
    unsigned choice=0;

    static bool match(Memory& m,u32 screen){
        if(!screen||(m.ReadU32(screen+4)&65535)!=94||m.ReadU32(screen+0x28))return false;
        constexpr u32 ids[]={454,455,457,458,459,461};
        for(unsigned i=0;i<6;++i){
            const auto item=m.ReadU32(screen+16+4*i);
            if(!item||m.ReadU32(item+4)!=ids[i])return false;
        }
        return true;
    }
    unsigned input(Memory& m,u32 screen,u32 address){
        constexpr unsigned up=0x200,down=0x400,left=0x800,right=0x1000,back=0x10;
        const auto key=m.ReadU32(address);
        if(key<=1)return 0;
        const bool accept=key==2||key==0x2000;
        if(focus==Stock){
            const auto selected=m.ReadU32(screen+8);
            if(!((key==up&&selected==0)||(key==down&&selected==5)))return 0;
            focus=Item;
        }else if(focus==Item){
            if(accept){focus=Page;choice=0;}
            else if(key==up||key==down||key==back){
                m.WriteU32(screen+8,key==up?5:0);
                focus=Stock;
            }
        }else if(key==up||key==down)choice=(choice+(key==up?2:1))%3;
        else if(key==back||(accept&&choice==2))focus=Item;
        else if(choice<2&&(key==left||key==right||accept)){
            auto& prefs=nfs4::graphics::driving;
            auto& flag=choice==0?prefs.modern:prefs.chase;
            flag=!flag;
            nfs4::graphics::save_driving();
        }
        m.WriteU32(address,1);
        return key==up?3:key==left?5:key==right?6:4;
    }
    unsigned range() const {
        if(focus==Stock)return 0x706u;
        if(focus==Item)return 0x10700u;
        // 0x10500 is reserved for LAN. Bit 17 marks fully virtual pages.
        return nfs4::graphics::driving.modern?0x30700u:0x30500u;
    }
    unsigned draw(Memory& m,u32 screen,u32 sp,unsigned row) const {
        const bool active=focus==Page?row==(choice==0?1u:choice==1?3u:4u):focus==Item&&row==6;
        m.WriteU32(sp+0x10,active?128:0);
        m.WriteU32(sp+0x14,active&&focus==Page&&choice<2?1:0);
        m.WriteU32(sp+0x18,0);
        m.WriteU32(sp+0x1c,14);
        m.WriteU32(sp+0x20,10|((43+row*18)<<16));
        m.WriteU32(sp+0x24,115|(11<<16));
        if(focus!=Page&&row<6){
            const auto item=m.ReadU32(screen+16+row*4);
            return m.ReadU32(item)&1?~0u:m.ReadU32(item+4);
        }
        const char* label="DRIVING";
        if(focus==Page){
            const auto& prefs=nfs4::graphics::driving;
            const char* labels[]={"GAMEPAD",prefs.modern?"MODERN":"CLASSIC",
                                  "START VIEW",prefs.chase?"CHASE":"ORIGINAL","BACK",
#ifdef __SWITCH__
                                  "ZR GAS","ZL BRAKE/REV"
#else
                                  "R GAS","L BRAKE/REV"
#endif
            };
            if(row>=sizeof(labels)/sizeof(labels[0]))return ~0u;
            label=labels[row];
        }
        // Draw__9tMenuNFS4 has 16 spare bytes before its saved registers.
        unsigned i=0;
        for(;i<15&&label[i];++i)m.WriteU8(sp+0x28+i,label[i]);
        m.WriteU8(sp+0x28+i,0);
        return 0x4c414eu;
    }
};
}
