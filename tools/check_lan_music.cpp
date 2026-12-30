// Compile with a C++17 compiler. Only emulates the game's selection fields.
#include "../vita/lan_music.hpp"
#include <array>
#include <cassert>
#include <cstring>

using namespace nfs4lan::music;
constexpr u32 p=0x80182000,ring=0x801151cc,key=1u<<21;
struct Memory{
    std::array<unsigned char,0x200000> ram{};
    u32 ReadU32(u32 a){u32 v;std::memcpy(&v,ram.data()+(a&0x1fffff),4);return v;}
    void WriteU32(u32 a,u32 v){std::memcpy(ram.data()+(a&0x1fffff),&v,4);}
    unsigned char ReadU8(u32 a){return ram[a&0x1fffff];}
    void WriteU8(u32 a,unsigned char v){ram[a&0x1fffff]=v;}
    void build(u32 randomIndex){
        WriteU32(driver,p);
        WriteU32(p,85);
        WriteU32(p+8,ReadU32(playlist));
        for(u32 i=0;i<ReadU32(playlist);++i)
            WriteU8(p+0xe8+i,static_cast<unsigned char>(ReadU32(playlist+4+i*4)));
        WriteU32(p+0xc,randomIndex);
        WriteU32(p+0x24,1);
    }
} host,guest;

int main(){
    Player h,g;
    u32 mask[Words]{};
    capture(host,mask);
    assert(valid(mask));
    g.install(guest,mask,0);
    g.queue(guest);
    assert(g.current(guest)==0);
    mask[1]=256;assert(!valid(mask));
    mask[1]=1;mask[0]=~0u;assert(!valid(mask));
    assert(!validSong(Manual)&&!validSong(~0u));
    host.WriteU32(playlist,4);
    host.WriteU32(playlist+4,1);
    host.WriteU32(playlist+8,3);
    host.WriteU32(playlist+12,9);
    host.WriteU32(playlist+16,33);
    capture(host,mask);
    assert(valid(mask)&&mask[0]==522&&mask[1]==2);
    h.install(host,mask,9876);
    g.install(guest,mask,9876);
    host.build(2);
    guest.build(1);
    h.queue(host);
    g.queue(guest);
    for(u32 i=0;i<4;++i)assert(host.ReadU8(p+0xe8+i)==guest.ReadU8(p+0xe8+i));
    assert(h.current(host)==1&&g.current(guest)==1);
    assert(!host.ReadU32(p+0x24)&&!guest.ReadU32(p+0x24));

    // Automatic advance, including a second stream queued early on Vita.
    guest.WriteU32(p+0xc,1);
    g.queue(guest);
    for(int i=0;i<140;++i){
        g.follow(guest,h.current(host));
        g.input(guest);
        assert(!(guest.ReadU32(ring)&key));
    }
    host.WriteU32(p+0xc,1);
    h.queue(host);
    g.follow(guest,h.current(host));
    assert(g.current(guest)==h.current(host));

    // Only the host can issue the native skip, including ring wrap at 0.
    guest.WriteU32(ring,key|16);
    guest.WriteU32(ring+124,key|8);
    g.input(guest);
    assert(guest.ReadU32(ring)==16);
    host.WriteU32(p+0x14,1);
    host.WriteU32(p+0xc,3);
    g.follow(guest,h.current(host));
    g.input(guest);
    assert(guest.ReadU32(ring)==(key|16)&&guest.ReadU32(ring+124)==8);
    guest.WriteU32(p+0xc,guest.ReadU32(p+0xc)+1);
    g.queue(guest);
    host.WriteU32(p+0x14,0);
    assert(g.current(guest)==4&&g.current(guest)==h.current(host));
    g.follow(guest,h.current(host));
    g.input(guest);
    assert(guest.ReadU32(ring)==16);

    // Recover a lost switch and a wrapped playlist without staying muted.
    host.WriteU32(p+0xc,0);
    for(int i=0;i<180;++i)g.follow(guest,h.current(host));
    g.input(guest);
    assert(guest.ReadU32(ring)&key);
    guest.WriteU32(p+0xc,guest.ReadU32(p+0xc)+1);
    g.queue(guest);
    assert(g.current(guest)==1);
    guest.WriteU32(p,0);
    assert(!g.current(guest));
    guest.WriteU32(p,85);
    host.WriteU32(p+0xc,~0u);
    g.follow(guest,h.current(host));
    g.input(guest);
    assert((guest.ReadU32(ring)&key)&&guest.ReadU32(p+0xc)==3);
    // A different playlist, for instance a results cue, remains untouched.
    guest.WriteU8(p+0xe8,255);
    guest.WriteU32(p+0x24,1);
    g.queue(guest);
    assert(!g.current(guest)&&guest.ReadU32(p+0x24)==1);
}
