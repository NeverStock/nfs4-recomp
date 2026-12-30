#pragma once
#include "runtime.hpp"
#include <array>

namespace nfs4vita {
struct Vertex;
#ifdef NFS4_DIRECT_DRAWS
namespace PgxpGte { void SetLastSurfaceDecal(float); void advance_overwritten_quads(unsigned); }
namespace direct { struct TyreSegment; }
#endif
namespace geometry {
struct Vec3;
struct RoadTransform {int serial;std::uint64_t matrix;};
#ifdef NFS4_DIRECT_DRAWS
unsigned skid_prefix(Cpu&,Memory&,RoadTransform);
void preview_skid_strip(Memory&,const Cpu&,RoadTransform);
void project_skid_points(RoadTransform,u32 from,u32 to,const u8* first,const u8* second,
                         float scale,u32 (&mac)[4][3],Vec3* camera,unsigned corner,Vertex& start,direct::TyreSegment&);
#endif
RoadTransform road_transform();
void project_road_point(RoadTransform,u32 xy,u32 z,float scale,u32 mac[3],bool last,unsigned road_slot=256);
void prefetch_road_group(Memory&,u32 cache,bool strips);
void run_road_preview();
void report_road_preview();
}
bool ensure_list_worker();
void signal_list_worker();
// Grid positions are in eighths of a quad. The game bisects the 0--2 diagonal.
struct RoadProjection {float scale,projection,center_x,center_y;};
struct RoadBasis : RoadProjection {
    struct Point {float x,y,z;};
    // The coordinates that produced the PC port's corrected screen vertices.
    // A whole run of neighbouring quads can share one camera projection.
    Point camera[81];
    unsigned serial;
};
const RoadBasis* road_mesh_lookup(u32 command,const Vertex* vertices,unsigned count,
                                 int ox,int oy,std::array<u8,4>& grid);
const RoadProjection* direct_road_lookup(u32 command,const Vertex* vertices,int ox,int oy,
                                        std::array<u8,4>& grid,RoadBasis::Point (&camera)[4]);
}
