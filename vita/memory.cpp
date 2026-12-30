#include "runtime.hpp"
#include <cstring>

namespace nfs4vita {
void Memory::stage_overlay(u32 sector) {
    if (sector == 42) pending = int(Overlay::front);
    if (sector == 195) pending = int(Overlay::race);
}

template<class T> T Memory::read(u32 address) {
    const u32 p = address & 0x1fffffffu;
    T value;
    if (p < 0x800000) {
        const u32 off=p & (sizeof(ram)-1);
        check_draw_packet_access(off,sizeof(T));
        if(off+sizeof(T)>sizeof(ram))check_draw_packet_access(0,off+sizeof(T)-sizeof(ram));
        if (off+sizeof(T)<=sizeof(ram)) std::memcpy(&value,ram+off,sizeof(T));
        else {
            value=0;
            for (unsigned i=0;i<sizeof(T);++i)
                value |= u32(ram[(off+i)&(sizeof(ram)-1)]) << (i*8);
        }
    } else if (p-0x1f800000u <= sizeof(scratch)-sizeof(T)) {
        std::memcpy(&value,scratch+(p-0x1f800000u),sizeof(T));
    } else value=static_cast<T>(devices.read(p,sizeof(T)));
    return value;
}

template<class T> void Memory::write(u32 address,T value) {
    const u32 p=address & 0x1fffffffu;
    if (p < 0x800000) {
        const u32 off=p & (sizeof(ram)-1);
        check_draw_packet_access(off,sizeof(T),PacketAccess::Write);
        if(off+sizeof(T)>sizeof(ram))check_draw_packet_access(0,off+sizeof(T)-sizeof(ram),PacketAccess::Write);
        if (pending>=0 && off-0x10000u<0x800u) {
            select_overlay(static_cast<Overlay>(pending));
            pending=-1;
        }
        if (off+sizeof(T)<=sizeof(ram)) std::memcpy(ram+off,&value,sizeof(T));
        else for (unsigned i=0;i<sizeof(T);++i) ram[(off+i)&(sizeof(ram)-1)]=value>>(i*8);
    } else if (p-0x1f800000u <= sizeof(scratch)-sizeof(T)) {
        std::memcpy(scratch+(p-0x1f800000u),&value,sizeof(T));
    } else devices.write(p,sizeof(T),value);
}

template u8 Memory::read<u8>(u32);
template u16 Memory::read<u16>(u32);
template u32 Memory::read<u32>(u32);
template void Memory::write<u8>(u32,u8);
template void Memory::write<u16>(u32,u16);
template void Memory::write<u32>(u32,u32);
u32 Memory::ReadWordLeft(u32 v,u32 a) {
    unsigned shift=(a&3)*8;
    return (v & (0xffffffu>>shift)) | (ReadU32(a&~3u)<<(24-shift));
}
u32 Memory::ReadWordRight(u32 v,u32 a) {
    unsigned shift=(a&3)*8;
    return (v & (0xffffff00u<<(24-shift))) | (ReadU32(a&~3u)>>shift);
}
void Memory::WriteWordLeft(u32 a,u32 v) {
    unsigned shift=(a&3)*8;
    WriteU32(a&~3u,(ReadU32(a&~3u)&(0xffffff00u<<shift)) | (v>>(24-shift)));
}
void Memory::WriteWordRight(u32 a,u32 v) {
    unsigned shift=(a&3)*8;
    WriteU32(a&~3u,(ReadU32(a&~3u)&(0xffffffu>>(24-shift))) | (v<<shift));
}
}
