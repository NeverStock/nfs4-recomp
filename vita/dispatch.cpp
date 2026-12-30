#include "runtime.hpp"
#include "platform.hpp"
#include <algorithm>
#include <cstdio>
#include <cstdlib>

namespace nfs4vita {
static Overlay active=Overlay::main;
static bool race_resident=false;
struct CachedEntry { u32 address=0; GameFunction function=nullptr; };
static CachedEntry calls[512]{};
void select_overlay(Overlay overlay){
    std::fill_n(calls,512,CachedEntry{});
    active=overlay;
    if(overlay==Overlay::main)race_resident=false;
    if(overlay==Overlay::race)race_resident=true;
}
static GameFunction lookup(Overlay overlay,u32 address) {
    const auto& table=game_tables[static_cast<unsigned>(overlay)];
    const Entry *end=table.entries+table.count;
    auto *entry=std::lower_bound(table.entries,end,address,
               [](const Entry& e,u32 a){return e.address<a;});
    return entry!=end && entry->address==address ? entry->function : nullptr;
}
GameFunction find_function(u32 address) {
    u32 p=address & 0x1fffffffu;
    if(p<0x800000)address=0x80000000u|p;
    auto &cached=calls[(address>>2)&511];
    if(cached.address==address&&cached.function)return cached.function;
    GameFunction found=active==Overlay::main?nullptr:lookup(active,address);
    // FRONT.BIN overlays only the start of NFS4.EXE. Its CD and system callbacks
    // continue executing in the resident part of NFS4.EXE while the menu runs.
    if(!found&&active==Overlay::front&&race_resident)found=lookup(Overlay::race,address);
    if(!found)found=lookup(Overlay::main,address);
    cached={address,found};
    return found;
}
void Dispatcher_Call(Cpu& c,Memory& m,u32 address) {
#ifdef NFS4_DIRECT_DRAWS
    // Schedule callbacks use canonical game addresses. The cache is reset
    // by select_overlay, including transitions back from a front-end overlay.
    if(address-0x80000000u<0x800000u){
        const auto& entry=calls[(address>>2)&511];
        if(entry.address==address&&entry.function){entry.function(c,m);return;}
    }
#endif
    if(bios_call(c,m,address))return;
    if(auto f=find_function(address)){f(c,m);return;}
    if(address>=0x80000008 && !(address&3)){
        u32 w=m.ReadU32(address-8), op=w>>26;
        if(op==3 || (!op && (w&63)==9) || (op==1 && ((w>>16)&30)==16))return;
    }
    unavailable("unmapped game function",address);
}
}
