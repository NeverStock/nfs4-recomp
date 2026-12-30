#pragma once
#include "lan_finish.hpp"

namespace nfs4lan::race {
struct Knockout {
    static constexpr Word Front=0x801158b8, Manager=0x80115d90;
    unsigned racers=0;
    bool locked=false;

    // LoadDescription expands the disc's tournament data into a 0x2924-byte
    // table. Read it in Front_BuildStream, before ReleaseDescription frees it.
    // The guest FE stays in its local stock car selector throughout the series.
    template<class Memory>
    void stream(Memory& m){
        racers=0;
        if(m.ReadU8(Front+4)!=2||m.ReadU32(Manager+4)!=1)return;
        const Word table=m.ReadU32(Manager+0x18),event=m.ReadU32(Manager+8);
        if(table<0x80010000||table>0x80200000-0x2924||event>=m.ReadU8(table+12))return;
        const Word index=m.ReadU8(table+14)+event;
        if(index>=64)return;
        const Word desc=table+0x24+84*index;
        if(!m.ReadU8(desc+5))return;
        const Word active=m.ReadU32(Manager+0x10),round=m.ReadU32(Manager+0xc);
        if(active>=2&&active<=6&&round<m.ReadU8(desc+1)&&round+active==m.ReadU8(desc+6))
            racers=active;
    }

    // AdvanceToNextTrack consumes these same copied positions after cleanup.
    // Its active rows are in original driver order with earlier losers skipped.
    // A final or a host defeat ends the native event and reopens the room.
    template<class Memory>
    unsigned finish(Memory& m){
        locked=false;
        // Setup+0x24 can still carry the race's results state here. The FE
        // restores its own command after Nfs2_CleanUpGameModule returns.
        for(unsigned seat=0;seat<racers;++seat){
            if(m.ReadU32(finish::Stats+seat*finish::Stride+0x84)!=racers)continue;
            locked=racers>2&&seat!=0;
            return seat;
        }
        return racers;
    }
};
}
