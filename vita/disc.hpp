#pragma once
#include "runtime.hpp"
#include <cstdio>
#include <string>
#if defined(NFS4_INDEPENDENT_SIM) || defined(__SWITCH__)
#include <memory>
#endif

namespace nfs4vita {
template<unsigned Sectors,unsigned SectorBytes,unsigned Slots> struct DiscCache;
struct BankCache;
struct DiscFile { u32 sector, bytes; };
class Disc {
public:
    Disc()=default;
    Disc(const Disc&)=delete;
    Disc& operator=(const Disc&)=delete;
    ~Disc();
    bool open(const char *path);
    bool sector(u32 lba, u8 *data);
    bool raw_sector(u32 lba, u8 *data);
    const u8* effect_sector(u32 lba,u8* fallback,unsigned& fills);
    void start_streaming(bool race=true);
    bool streamed_sector(u32 lba) const {
        return ahead && (Display_RaceActive || (stream_start && lba>=stream_start));
    }
    bool menu_sector(u32 lba) const {return lba<stream_start;}
    bool shared_effect_sector(u32 lba) const {
        return lba>=shared_fx.sector && lba-shared_fx.sector<shared_fx.bytes/2048+(shared_fx.bytes%2048!=0);
    }
    void hint_stream(u32 lba);
#if defined(NFS4_INDEPENDENT_SIM) || defined(__SWITCH__)
    bool loading_sector(u32 lba);
    bool cached_effect(u32 lba) const;
#endif
    void report_streaming()const;
    bool find(const char *path, DiscFile& result);
    bool read(const DiscFile& file, u32 offset, void *data, u32 bytes);
    bool load_boot(Memory& memory, Cpu& cpu);
private:
    std::FILE *image=nullptr;
    DiscFile root{},shared_fx{};
    u32 stream_start=0;
    std::string base;
    int part=-1;
    static constexpr unsigned block_sectors=32, sector_size=2352;
    std::string source;
    BankCache* banks=nullptr;
#if defined(NFS4_INDEPENDENT_SIM) || defined(__SWITCH__)
    std::unique_ptr<u8[]> shared_bank;
    void warm_shared_bank();
    unsigned deferred_polls=0;
#endif
#if defined(__vita__) && defined(NFS4_INDEPENDENT_SIM)
    // Interleaved engine banks and music compete for the rolling window.
    using StreamCache=DiscCache<block_sectors,sector_size,16>;
#else
    using StreamCache=DiscCache<block_sectors,sector_size,8>;
#endif
    StreamCache* ahead=nullptr;
#if defined(NFS4_DIRECT_DRAWS) && (defined(NFS4_INDEPENDENT_SIM) || defined(__SWITCH__))
    using MenuCache=DiscCache<block_sectors,sector_size,128>;
    MenuCache* menu=nullptr;
    void warm_menu();
public:
    void release_menu();
private:
#endif
    u8 block[block_sectors*sector_size]{};
    u32 block_first=0,block_count=0;
    bool sector_bytes(u32 lba,unsigned offset,unsigned count,u8 *data);
};
}
