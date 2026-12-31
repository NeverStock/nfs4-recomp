#pragma once
#include "runtime.hpp"
#include "../shared/graphics/display_options.hpp"

namespace nfs4vita {
// Match RaceCamera.ChaseMode when the starting sequence hands control to the player.
// Keep Camera_NextMode on the correct slot, including the shared split-screen list.
inline bool apply_start_camera(Memory& memory,u32 camera,u32 presets,u32& mode){
    if(!nfs4::graphics::driving.chase)return false;
    if(memory.ReadU8(camera+0x74)&0x80)presets=0x801107c4;
    for(u16 slot=0;slot<3;++slot){
        const u32 view=memory.ReadU16(presets+4u*slot);
        if(view<2||view>4)continue;
        memory.WriteU16(camera+0x72,slot);
        mode=view;
        return true;
    }
    // A custom list may have no chase preset. Leave its cursor intact.
    mode=2;
    return true;
}
}
