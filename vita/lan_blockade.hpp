#pragma once
#include <cstdint>

namespace nfs4lan::blockade {
using Word=std::uint32_t;
constexpr unsigned Words=4;
enum Field : unsigned { Serial, Flags, Slice, Direction };
constexpr Word Road=0x8013dab4, Sections=0x8013dabc, Status=0x8013d864;

inline bool valid(const Word* w,Word sections){
    if(!w)return false;
    if(!w[Flags])return !(w[Slice]|w[Direction]);
    return w[Serial]&&w[Flags]<=7&&sections&&sections<=32767&&w[Slice]<sections&&
           (w[Direction]==1||w[Direction]==0xffffffffu);
}

inline bool local(Word p,Word size){
    return !(p&3)&&p>=0x80010000u&&p<=0x80200000u-size;
}

struct State {
    // Repeat the latest generation (including removals) on each board.
    // Never transport a pointer to the cop, the scene or the road.
    Word data[Words]{};
    Word applied=0;
    bool present=false;

    Word next() const {return data[Serial]==0xffffffffu?1:data[Serial]+1;}

    // A1 on entry to SetupBlockadeElements. It consumes the flags.
    template<class Memory>
    void create(Memory& m,Word addr){
        if(!local(addr,0x1c))return;
        const Word w[Words]={next(),m.ReadU32(addr+8)&7u,
                             m.ReadU32(addr+0x14),m.ReadU32(addr+0x18)};
        if(!w[Flags]||!valid(w,m.ReadU32(Sections)))return;
        for(unsigned i=0;i<Words;++i)data[i]=w[i];
    }

    // Only the host's removal path, never the nested Clear inside Setup.
    template<class Memory>
    void clear(Memory&){
        if(!data[Flags])return;
        data[Serial]=next();
        data[Flags]=data[Slice]=data[Direction]=0;
    }

    // Called by the guest just before scene capture. Pending generations
    // survive until the local track's three custom-object pools are ready.
    template<class Memory>
    bool prepare(Memory& m,Word* args){
        const Word serial=data[Serial];
        if(!args||!serial||serial==applied||(applied&&serial-applied>=0x80000000u))
            return false;
        const Word sections=m.ReadU32(Sections);
        if(!valid(data,sections))return false;
        if(!data[Flags]&&!present){applied=serial;return false;}
        if(!sections||sections>32767||!local(m.ReadU32(Road),sections*32)||
           !local(m.ReadU32(0x8013e5a4),0x55c)||!local(m.ReadU32(0x8013e5a8),0x2fc)||
           !local(m.ReadU32(0x8013e5ac),0x264))return false;
        for(unsigned i=0;i<3;++i)args[i]=data[i+1];
        applied=serial;
        present=args[0]!=0;
        return true;
    }
};
}
