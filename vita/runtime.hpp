#pragma once
#include <cstdint>
#include <cstring>

namespace nfs4vita {

using u32 = std::uint32_t;
using u16 = std::uint16_t;
using u8 = std::uint8_t;
#ifdef NFS4_DIRECT_DRAWS
namespace direct {
extern u32 watch_first,watch_limit;
void check_write(u32,unsigned);
[[noreturn]] void legacy(const char*,u32);
void watch_order(u32,u32);
}
#endif
// Time complete draw-list builders and the command-chain consumer only during
// a hardware driving test. Nested calls are charged to the innermost scope.
enum class RaceWork { World, Cars, CommandList };
#ifdef __vita__
struct RaceWorkScope {
    int previous;
#ifdef NFS4_INDEPENDENT_SIM
    u32 view_since=0;
    explicit RaceWorkScope(RaceWork,bool sealed=false);
#else
    explicit RaceWorkScope(RaceWork);
#endif
    ~RaceWorkScope();
};
void race_work_snapshot(std::uint64_t now,std::uint64_t (&totals)[3]);
#else
struct RaceWorkScope {explicit RaceWorkScope(RaceWork){}};
#endif
struct Cpu {
    u32 At, V0, V1, A0, A1, A2, A3, T0, T1, T2, T3, T4, T5, T6, T7;
    u32 S0, S1, S2, S3, S4, S5, S6, S7, T8, T9, K0, K1, GP, SP, FP, RA;
    u32 HI, LO, SR, Cause, EPC, BadVAddr, PRId;
};

struct Memory {
    struct Bus {
        virtual u32 read(u32 physical, unsigned bytes) = 0;
        virtual void write(u32 physical, unsigned bytes, u32 value) = 0;
    };
    explicit Memory(Bus& devices) : devices(devices) {}
    u8 ReadU8(u32 a){return load<u8>(a);}
    u16 ReadU16(u32 a){return load<u16>(a);}
    u32 ReadU32(u32 a){return load<u32>(a);}
#ifdef NFS4_DIRECT_DRAWS
    // The caller has already checked the entire scalar and its projection tag.
    template<class T> u32 primary_scalar(u32 off)const{
        static_assert(sizeof(T)==2||sizeof(T)==4);
        T value;
        std::memcpy(&value,ram+off,sizeof(value));
        return u32(value);
    }
#endif
    void WriteU8(u32 a,u8 v){store(a,v);}
    void WriteU16(u32 a,u16 v){store(a,v);}
    void WriteU32(u32 a,u32 v){store(a,v);}
    // Direct access for a complete contiguous region used by native geometry.
    // Keep wrapping, device registers and executable-overlay writes on the bus.
    u8* mapped_span(u32 address,u32 bytes,bool writable){
        if(!bytes)return nullptr;
        const u32 physical=address&0x1fffffffu,off=physical&(sizeof(ram)-1);
        if(physical<0x800000u && bytes<=sizeof(ram)-off &&
           (!writable||pending<0||off>=0x10800u||off+bytes<=0x10000u)){
            check_draw_packet_access(off,bytes,writable?PacketAccess::Write:PacketAccess::Read);
            return ram+off;
        }
        const u32 local=physical-0x1f800000u;
        if(local<sizeof(scratch)&&bytes<=sizeof(scratch)-local)return scratch+local;
        return nullptr;
    }
    u32 ReadWordLeft(u32 current, u32 address);
    u32 ReadWordRight(u32 current, u32 address);
    void WriteWordLeft(u32 address, u32 value);
    void WriteWordRight(u32 address, u32 value);
    void stage_overlay(u32 sector);
    void cancel_overlay() { pending = -1; }
#ifdef NFS4_PROJECTED_PRECISION
    enum class PacketAccess { Read, Write, Replace };
    void defer_draw_packet(u32 address,u32 bytes){
#ifdef NFS4_DIRECT_DRAWS
        direct::legacy("deferred primitive",address);
#endif
        const u32 off=address&0x1fffffu;
        if(off<packet_start)packet_start=off;
        if(off+bytes>packet_limit)packet_limit=off+bytes;
    }
    void flush_draw_packets();
    // The ordering-table consumer reads live links while native polygons are pending.
    const u8* ordering_ram();
    u32 ordering_header(const u8* ordering,u32 address);
    // Validate a native polygon destination without reading its old payload.
    u8* native_geometry_destination(u32 address,u32 bytes);
#else
    enum class PacketAccess { Read, Write, Replace };
#endif
private:
    Bus& devices;
    int pending = -1;
#ifdef NFS4_PROJECTED_PRECISION
    u32 packet_start=0x200000u,packet_limit=0;
#endif
    u8 ram[0x200000]{};
    u8 scratch[0x1000]{};
#ifdef NFS4_PROJECTED_PRECISION
    void materialize_draw_packet_range(u32 off,u32 bytes,PacketAccess access);
    void check_draw_packet_access(u32 off,u32 bytes,PacketAccess access=PacketAccess::Read){
#ifdef NFS4_DIRECT_DRAWS
        if(access!=PacketAccess::Read&&off<direct::watch_limit&&off+bytes>direct::watch_first)
            direct::check_write(off,bytes);
#else
        if(off<packet_limit&&off+bytes>packet_start)materialize_draw_packet_range(off,bytes,access);
#endif
    }
#else
    void check_draw_packet_access(u32,u32,PacketAccess=PacketAccess::Read){}
#endif
    template<class T> T read(u32 address);
    template<class T> void write(u32 address, T value);
    template<class T> T load(u32 address){
        const u32 physical=address&0x1fffffffu, off=physical&(sizeof(ram)-1);
        if(physical<0x800000&&off<=sizeof(ram)-sizeof(T)){
            check_draw_packet_access(off,sizeof(T));
            T result;
            std::memcpy(&result,ram+off,sizeof(result));
            return result;
        }
        const u32 scratch_off=physical-0x1f800000u;
        if(scratch_off<=sizeof(scratch)-sizeof(T)){
            T result;
            std::memcpy(&result,scratch+scratch_off,sizeof(result));
            return result;
        }
        return read<T>(address);
    }
    template<class T> void store(u32 address,T value){
        const u32 physical=address&0x1fffffffu, off=physical&(sizeof(ram)-1);
        if(physical<0x800000&&off<=sizeof(ram)-sizeof(T)&&(off-0x10000u>=0x800u||pending<0)){
            const auto access=sizeof(T)==4&&!(off&3)?PacketAccess::Replace:PacketAccess::Write;
            check_draw_packet_access(off,sizeof(T),access);
            std::memcpy(ram+off,&value,sizeof(value));
        }else if(physical-0x1f800000u<=sizeof(scratch)-sizeof(T))
            std::memcpy(scratch+(physical-0x1f800000u),&value,sizeof(value));
        else write(address,value);
    }
};
// VIDEO_destroy can recycle a channel before its release callback fires.
// The sound overlay owns slot zero only. A released header starts with -2.
inline bool can_release_stream(Memory& memory,u32 channel){
    auto ram=[](u32 address,u32 bytes){
        const u32 offset=address&0x1fffffffu;
        return offset!=0&&offset<=0x200000u-bytes;
    };
    if(!ram(channel-4,4))return false;
    const u32 header=memory.ReadU32(channel-4);
    return ram(header,8)&&memory.ReadU8(header)==0&&ram(memory.ReadU32(0x8013fdbc),8);
}
using GameFunction = void (*)(Cpu&, Memory&);
struct Entry { u32 address; GameFunction function; };
struct FunctionTable { const Entry *entries; unsigned count; };
enum class Overlay { main, front, race };
extern const FunctionTable game_tables[3];
void select_overlay(Overlay overlay);
GameFunction find_function(u32 address);
void Dispatcher_Call(Cpu& cpu, Memory& memory, u32 address);
bool bios_call(Cpu& cpu, Memory& memory, u32 address);
// The port always tracks geometry. Constant settings avoid a global memory read
// and branch for each translated arithmetic or load/store instruction.
inline constexpr bool Pgxp_CpuTracking=true, Pgxp_Enabled=true;
inline constexpr bool Pgxp_MemoryTracking=true;
#ifdef NFS4_DIRECT_DRAWS
// The only consumer of the screen-coordinate history is raster.cpp's
// fallback for packet XY words. Direct draws read the precise FIFO and
// memory values, and reject packet primitives before reaching the rasterizer.
inline constexpr bool Pgxp_VertexCache=false;
#else
inline constexpr bool Pgxp_VertexCache=true;
#endif
extern bool Display_RaceActive, Display_MenuModelFrame, HighStakesSettings_UnlockAll;
}
