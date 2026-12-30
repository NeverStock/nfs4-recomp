#pragma once
#include <algorithm>
#include <cstdint>

namespace nfs4lan::music {
using u32 = std::uint32_t;

// The front end emits a set of enabled IDs, in order, from 40 checkboxes.
// AudioMus_BuildPlayList stores the accepted IDs at +e8, before +108.
constexpr unsigned Words=2, Ids=40, Capacity=32;
constexpr u32 playlist=0x801144a4+0x108;
constexpr u32 driver=0x8013d83c+0x1d8; // GP + AudioMus driver pointer

template<class Memory>
void capture(Memory& m,u32* out){
    out[0]=out[1]=0;
    const u32 n=m.ReadU32(playlist);
    for(u32 i=0;i<n&&i<Ids;++i){
        const u32 id=m.ReadU32(playlist+4+4*i);
        if(id<Ids)out[id/32]|=1u<<(id%32);
    }
}
inline bool valid(const u32* mask){
    if(mask[1]>=256)return false;
    unsigned count=0;
    for(unsigned i=0;i<Words;++i)
        for(u32 bits=mask[i];bits;bits&=bits-1)++count;
    return count<=Capacity;
}

// One-based playlist position, zero when no active driver (e.g. muted).
// The game's manual skip past the last song switches music off.
constexpr u32 Stopped=Capacity+1, Manual=64;
inline bool validSong(u32 song){return song<=Stopped||(song>Manual&&song<=Manual+Stopped);}

struct Player {
    u32 count=0, target=0, mismatch=0, pending=0;
    bool started=false;

    template<class Memory>
    void install(Memory& m,const u32* mask,u32 host){
        *this={};
        u32 ids[Capacity];
        for(u32 i=0;i<Ids&&count<Capacity;++i)
            if(mask[i/32]&(1u<<(i%32)))ids[count++]=i;
        // Use a common shuffle once per race. Leave the game's random
        // generator, user playlist preferences and local volume alone.
        for(u32 n=count;n>1;--n){
            host=1664525u*host+1013904223u;
            std::swap(ids[n-1],ids[(host>>8)%n]);
        }
        m.WriteU32(playlist,count);
        for(u32 i=0;i<count;++i)m.WriteU32(playlist+4+4*i,ids[i]);
    }

    // Never change a menu, victory or results cue built by BuildPattern.
    template<class Memory>
    u32 raceDriver(Memory& m)const{
        const u32 p=m.ReadU32(driver);
        if(!count||p<0x80010000u||p>0x801ffeacu||(p&3)||m.ReadU32(p+8)!=count)return 0;
        for(u32 i=0;i<count;++i)
            if(m.ReadU8(p+0xe8+i)!=m.ReadU32(playlist+4+4*i))return 0;
        return p;
    }

    // func_8007ACE4 runs just before looking up the local disc entry.
    // PlaySong seeds its initial selection from the machine's timer and
    // sets +24 to shuffle. Automatic advances use +24 to choose the next
    // index. Set it to sequential mode for the already shuffled list.
    template<class Memory>
    void queue(Memory& m){
        const u32 p=raceDriver(m);
        if(!p)return;
        if(pending)m.WriteU32(p+0xc,pending-1);
        else if(!started||m.ReadU32(p+0x24))
            m.WriteU32(p+0xc,target&&target<=count?target-1:0);
        m.WriteU32(p+0x24,0);
        pending=0;
        started=true;
    }

    template<class Memory>
    u32 current(Memory& m)const{
        const u32 p=raceDriver(m);
        if(!p||!started||!m.ReadU32(p))return 0;
        const u32 pos=m.ReadU32(p+0xc), state=m.ReadU32(p+0x14);
        if(pos<count)return (pos+1)|(state==1?Manual:0);
        return pos==~0u?Stopped|Manual:0;
    }

    template<class Memory>
    void follow(Memory& m,u32 song){
        if(!validSong(song))return;
        const u32 next=song&~Manual;
        if(next>count&&next!=Stopped)return;
        if(target!=next){target=next;mismatch=0;}
        const u32 playing=current(m)&~Manual;
        if(!playing||!target||playing==target)mismatch=0;
        // Vita can already have the next song queued 2200 ms before the
        // previous one ends on PC. Allow that transition to finish. Apply
        // explicit skips immediately and recover a missed skip from state.
        else if(song&Manual)mismatch=180;
        else if(mismatch<180)++mismatch;
    }

    // Input_Interface(21,1) reads the rising edge of the track key from
    // this ring. Only this bit on a guest belongs to the host. Let the
    // native SwitchSong handle the fade, purge, HUD and stream restart.
    template<class Memory>
    void input(Memory& m){
        constexpr u32 key=1u<<21, ring=0x801151cc;
        const u32 frame=m.ReadU32(0x8011f36c);
        const u32 button=ring+4*(frame&31),previous=ring+4*((frame-1)&31);
        m.WriteU32(button,m.ReadU32(button)&~key);
        if(mismatch<180||pending||!target)return;
        const u32 p=raceDriver(m);
        if(!p||!m.ReadU32(p)||m.ReadU32(p+0x14))return;
        mismatch=0;
        if((current(m)&~Manual)==target)return;
        if(target==Stopped)m.WriteU32(p+0xc,count-1);
        else{
            // SwitchSong increments the index. A jump to the first song
            // must still fade the current stream instead of stopping it.
            if(m.ReadU32(p+0xc)<count)m.WriteU32(p+0xc,target>1?target-2:0);
            pending=target;
        }
        m.WriteU32(previous,m.ReadU32(previous)&~key);
        m.WriteU32(button,m.ReadU32(button)|key);
    }
};
}
