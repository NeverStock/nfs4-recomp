#pragma once
#include "runtime.hpp"

namespace nfs4vita {

// Immutable inputs for the original GT3, GT4 and FT3 packet encoders.
// The renderer and the guest can still follow the original ordering table.
struct DrawPacket {
    struct Vertex { u32 xy, colour, uv; };
    Vertex vertex[4]{};
    u16 clut=0,page=0;
    u8 count=3,command=0;
    bool flat=false,full_texture=false;
};

struct RoadQuadPositions {
    u8* destination;
    u32 source_address,destination_address,xy[4],precise;
};

struct DrawPacketScope {
    explicit DrawPacketScope(Memory&);
    ~DrawPacketScope();
    Memory& memory;
    bool active;
};

bool draw_packet_worker_active();
bool queue_draw_packet(Memory&,u32 address,const DrawPacket&);
void write_draw_packet(Memory&,u32 address,const DrawPacket&);
extern bool native_road_enabled;
extern bool native_geometry_enabled;
inline bool native_polygons_enabled(){return native_road_enabled||native_geometry_enabled;}
bool queue_native_polygon(Memory&,u32 address,u8* destination,const DrawPacket&);
const DrawPacket* native_polygon_at(Memory&,u32 address,unsigned words);
void draw_native_polygon(const DrawPacket&,u32 command_address,u32* draw_env);
bool defer_direct_road(Cpu&,Memory&);
bool capture_road_positions(Cpu&,Memory&,RoadQuadPositions&,u8* destination=nullptr);
void apply_road_positions(Cpu&,const RoadQuadPositions&,DrawPacket*);
bool read_fifo_triangle(u32 (&xy)[3]);
void tag_fifo_triangle(u32 address,unsigned stride);
void pack_draw_packets();
void report_draw_packets();
bool defer_car_texture(Cpu&,Memory&,u32 packet,u32 record,bool second);

#ifdef NFS4_DRAW_PACKET_VERIFY
struct DrawPacketAudit {
    explicit DrawPacketAudit(const Cpu&);
    void verify(const Cpu&,Memory&,u32,unsigned,GameFunction) const;
    Cpu original;
    u32 general,special;
};
#endif

}
