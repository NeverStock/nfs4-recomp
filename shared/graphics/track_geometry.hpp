#pragma once
#include <algorithm>
#include <array>
#include <bitset>
#include <cmath>
#include <cstdint>
#include <vector>

namespace nfs4::graphics {

// Decoded world data. A chunk stores local vertices, conservative bounds
// and a visibility row. Storage and GPU buffer lifetimes belong to the caller.
using Position=std::array<std::int32_t,3>;

struct TrackVertex {
    std::array<std::int16_t,3> position;
    std::uint16_t light;
};

// Conservative extent about the mesh origin, in local vertex units. Include
// scenery beyond the four authored road corners and the full height of hills.
inline float mesh_radius(const std::vector<TrackVertex>& vertices){
    float squared=0;
    for(const auto& vertex:vertices){
        const auto& p=vertex.position;
        squared=std::max(squared,float(p[0])*p[0]+float(p[1])*p[1]+float(p[2])*p[2]);
    }
    return std::sqrt(squared);
}

// Vertex order is the order of the two indexed triangles (0,1,2) and (2,1,3).
struct Quad {
    std::array<std::uint8_t,4> vertices;
    std::uint16_t material;
};

struct TrackSlice {
    Position centre;
    std::uint8_t chunk;
    std::array<std::int8_t,3> right;
};

struct TrackLinePoint {std::uint8_t vertex,slice,type;};

struct TrackChunk {
    Position origin{};
    std::uint16_t first_slice=0;
    std::array<std::array<std::int16_t,2>,4> bounds{};
    std::vector<std::uint16_t> visibility;
    std::vector<TrackVertex> vertices,scenery_vertices;
    std::array<std::vector<Quad>,4> quads;
    std::vector<Quad> strips,low_strips,scenery,scenery_instances;
    std::vector<TrackLinePoint> lines;
    float radius=0;
};

struct TrackMaterial {
    std::uint16_t shape;
    std::uint8_t flags,uv_flags;
    std::array<std::uint8_t,3> tint;
    std::uint8_t frames,interval;
};

struct ObjectMesh {
    std::int16_t id;
    std::vector<TrackVertex> vertices;
    std::vector<Quad> quads;
    float radius=0;
};

struct ObjectFrame {
    Position position;
    std::array<std::int16_t,4> rotation;
};

struct ObjectInstance {
    unsigned chunk;
    std::uint16_t mesh;
    std::uint8_t type,trigger,depth_bias,flags;
    Position position{};
    std::array<std::int16_t,4> rotation{};
    std::array<std::int16_t,3> scale{};
    std::uint8_t simulation_index=0,break_group=0;
    std::uint16_t frame_interval=0;
    bool midground=false;
    std::vector<ObjectFrame> frames;
    unsigned record_offset=0;
};

struct TrackGeometry {
    std::vector<TrackChunk> chunks;
    std::vector<TrackSlice> slices;
    std::vector<TrackMaterial> materials;
    std::vector<std::uint32_t> colours;
    std::vector<ObjectMesh> objects;
    std::vector<ObjectInstance> instances;
};

struct VisibleChunk {
    std::uint16_t index;
    bool terrain,objects,low_detail,lines;
};

struct TrackView {
    Position camera;
    // World-axis vectors in camera space, in the same 16.16 units as the view.
    std::array<Position,3> axes;
    unsigned chunk,near_distance_squared,far_distance_squared,line_distance_squared;
};

// The first three columns are the camera-space axes. The fourth is
// the camera-space origin. Track and vehicle translations have different units.
using CameraSpaceTransform=std::array<std::array<float,3>,4>;

inline std::int64_t chunk_distance_squared(const TrackView& view,const TrackChunk& candidate){
    // Match the rounding of the game's squared distances at each LOD boundary.
    const auto x=(std::int64_t(view.camera[0])-candidate.origin[0])>>12;
    const auto z=(std::int64_t(view.camera[2])-candidate.origin[2])>>12;
    return ((x*x)>>6)+((z*z)>>6);
}

inline bool chunk_in_view(const TrackGeometry& track,const TrackView& view,const TrackChunk& candidate){
    const auto dx=(std::int64_t(candidate.origin[0])-view.camera[0])>>10;
    const auto dz=(std::int64_t(candidate.origin[2])-view.camera[2])>>10;
    const auto dy=(std::int64_t(track.slices[candidate.first_slice].centre[1])-view.camera[1])>>10;
    unsigned outside=7;
    for(const auto& point:candidate.bounds){
        const auto x=dx+point[0],z=dz+point[1];
        const auto side=x*view.axes[0][0]+dy*view.axes[1][0]+z*view.axes[2][0];
        const auto depth=x*view.axes[0][2]+dy*view.axes[1][2]+z*view.axes[2][2];
        outside&=(side>depth?1u:0u)|(-side>depth?2u:0u)|(depth<0?4u:0u);
    }
    return !outside;
}

template<class Visit>
inline void visit_neighbor_rows(const TrackGeometry& track,unsigned chunk,unsigned distance,Visit visit){
    const unsigned n=unsigned(track.chunks.size());
    const unsigned count=unsigned(track.chunks[chunk].visibility.size());
    const auto steps=std::min(n/2,std::max(1u,(count*(distance-100)+199)/200));
    for(unsigned step=1;step<=steps;++step){
        for(auto neighbor:{(chunk+step)%n,(chunk+n-step)%n}){
            for(auto entry:track.chunks[neighbor].visibility)
                if(!visit(entry))return;
        }
    }
}

inline void select_chunks(const TrackGeometry& track,const TrackView& view,std::vector<VisibleChunk>& result,
                          unsigned distance=100){
    result.clear();
    if(view.chunk>=track.chunks.size())return;
    const auto& row=track.chunks[view.chunk].visibility;
    // A course has a much shorter authored visibility list than its far
    // plane. Extend it along the road, keeping the original row first.
    // The decoder accepts at most 36 entries, each with a 10-bit index.
    constexpr unsigned limit=36;
    std::array<std::uint16_t,limit> extended;
    const auto* entries=row.data();
    unsigned count=unsigned(row.size());
    if(distance>100&&count<limit&&!row.empty()){
        std::bitset<1024> seen;
        for(unsigned i=0;i<count;++i){
            seen.set(row[i]&1023);
            extended[i]=row[i];
        }
        visit_neighbor_rows(track,view.chunk,distance,[&](std::uint16_t entry){
            const unsigned index=entry&1023;
            if(!seen[index]&&!(entry&0x0800)&&(entry&0x6000)!=0x6000){
                extended[count++]=entry;
                seen.set(index);
            }
            return count<limit;
        });
        entries=extended.data();
    }
    unsigned far_limit=view.far_distance_squared;
    if(distance<100){
        std::int64_t max_squared=0;
        for(auto entry:row){
            if((entry&0x0800)||(entry&0x6000)==0x6000)continue;
            max_squared=std::max(max_squared,chunk_distance_squared(view,track.chunks[entry&1023]));
        }
        auto cutoff=(max_squared*distance*distance+5000)/10000;
        if(cutoff<far_limit)far_limit=std::max(unsigned(cutoff),std::min(view.near_distance_squared,far_limit));
    }
    for(unsigned i=0;i<count;++i){
        const unsigned entry=entries[i];
        const bool terrain=(entry&0x2000)==0,objects=(entry&0x4000)==0;
        if((entry&0x0800)||(!terrain&&!objects))continue;
        const std::uint16_t index=std::uint16_t(entry&1023);
        const auto& candidate=track.chunks[index];
        const auto squared=chunk_distance_squared(view,candidate);
        if(squared>far_limit||!chunk_in_view(track,view,candidate))continue;
        const bool low_detail=squared>view.near_distance_squared;
        result.push_back({index,terrain,objects,low_detail,!low_detail&&squared<view.line_distance_squared});
    }
}

// Use the game's horizontal distance in mesh units. Include a mesh as soon
// as its bounds reach the requested range, even if its pivot is farther away.
inline bool in_draw_range(const TrackView& view,const Position& origin,float range,float radius){
    const float x=float(std::int64_t(origin[0])-view.camera[0])/1024.f;
    const float z=float(std::int64_t(origin[2])-view.camera[2])/1024.f;
    const float limit=range+radius;
    return x*x+z*z<=limit*limit;
}

// Courses are ribbons, not closed landscapes. Looking across a gap in the
// scenery must not reveal the back of another stretch of road. Extend the
// authored view only along a continuous sightline through the intervening
// sections. Work in XZ so a hill or a bank cannot cut a hole in the road.
struct RoadSightline {
    struct Ray {float x,z;};
    static float cross(Ray a,Ray b){return a.x*b.z-a.z*b.x;}
    Ray left{},right{};
    bool open=true;

    bool advance(const TrackView& view,const TrackSlice& gate,const TrackChunk& section,
                 int direction,bool first){
        // At a join, project the entering section's four extents onto the
        // transverse axis of the road. Its endpoints bound the possible rays.
        const Ray axis{float(direction*gate.right[0]),float(direction*gate.right[2])};
        const float length2=axis.x*axis.x+axis.z*axis.z;
        if(!length2)return true;
        const auto offset=[&](const Position& p){
            return Ray{float(std::int64_t(p[0])-gate.centre[0])/1024.f,
                       float(std::int64_t(p[2])-gate.centre[2])/1024.f};
        };
        const auto eye=offset(view.camera);
        // The chase camera can sit just across the first join. Farther
        // along, crossing a join backwards means the road has folded back.
        if(cross(axis,eye)>=0)return first;
        const auto origin=offset(section.origin);
        float low=0,high=0;
        for(const auto& corner:section.bounds){
            const float t=(origin.x+corner[0])*axis.x+(origin.z+corner[1])*axis.z;
            low=std::min(low,t);high=std::max(high,t);
        }
        const auto ray=[&](float t){
            return Ray{axis.x*(t/length2)-eye.x,axis.z*(t/length2)-eye.z};
        };
        const auto a=ray(high),b=ray(low);
        if(open){left=a;right=b;open=false;return true;}
        // Intersect the two angular intervals without a +/- pi seam. Test
        // containment before moving either endpoint, including wide joins.
        const bool contains_a=cross(left,a)>=0&&cross(a,right)>=0;
        const bool contains_b=cross(left,b)>=0&&cross(b,right)>=0;
        if(!contains_a&&!contains_b)return cross(a,left)>=0&&cross(left,b)>=0;
        if(contains_a)left=a;
        if(contains_b)right=b;
        return true;
    }
};

inline std::bitset<1024> connected_sections(const TrackGeometry& track,const TrackView& view){
    const unsigned n=unsigned(track.chunks.size());
    std::bitset<1024> sections;
    sections.set(view.chunk);
    for(int direction:{1,-1}){
        RoadSightline sight;
        unsigned current=view.chunk;
        for(unsigned step=1;step<n;++step){
            const unsigned next=(current+(direction>0?1:n-1))%n;
            const auto join=track.chunks[direction>0?next:current].first_slice;
            if(!sight.advance(view,track.slices[join],track.chunks[next],direction,step==1))break;
            sections.set(next);
            current=next;
        }
    }
    return sections;
}

// Trees and signs can rise above a bend even when no ray reaches the
// pavement through all the road gates. Follow each side of the course
// until it doubles back towards the eye. Never jump to a later straight.
inline std::bitset<1024> roadside_sections(const TrackGeometry& track,const TrackView& view){
    const unsigned n=unsigned(track.chunks.size());
    std::bitset<1024> sections;
    if(view.chunk>=n)return sections;
    sections.set(view.chunk);
    for(int direction:{1,-1}){
        const auto advance=direction>0?1:n-1;
        unsigned current=view.chunk;
        for(unsigned step=1;step<n;++step){
            const unsigned next=(current+advance)%n;
            const unsigned join=direction>0?next:current;
            const auto& gate=track.slices[track.chunks[join].first_slice];
            const auto dx=std::int64_t(gate.centre[0])-view.camera[0];
            const auto dz=std::int64_t(gate.centre[2])-view.camera[2];
            // Check the tangent at the join and the chord through the
            // section: on a hairpin it can start turning back mid-section.
            if(step>1&&direction*(gate.right[0]*dz-gate.right[2]*dx)<0)break;
            const auto& end=track.slices[track.chunks[(join+advance)%n].first_slice];
            const auto sx=double(end.centre[0])-gate.centre[0];
            const auto sz=double(end.centre[2])-gate.centre[2];
            if(step>1&&sx*dx+sz*dz<0)break;
            sections.set(next);
            current=next;
        }
    }
    return sections;
}

inline CameraSpaceTransform track_transform(const TrackView& view,const Position& origin){
    CameraSpaceTransform result{};
    constexpr float unit=1.f/1024,axis_unit=1.f/65536;
    for(unsigned axis=0;axis<3;++axis){
        const float offset=float(std::int64_t(origin[axis])-view.camera[axis])*unit;
        for(unsigned component=0;component<3;++component){
            const float direction=float(view.axes[axis][component])*axis_unit;
            result[axis][component]=direction;
            result[3][component]+=direction*offset;
        }
    }
    return result;
}

// Only cull against the sides and behind the camera. The ordinary visibility
// row and its 2D road bounds can both exclude geometry that is on screen.
inline bool resident_in_view(const TrackView& view,const Position& origin,float radius,float slope){
    float x=0,z=0;
    for(unsigned i=0;i<3;++i){
        const float offset=float(std::int64_t(origin[i])-view.camera[i])/(1024.f*65536.f);
        x+=offset*view.axes[i][0];
        z+=offset*view.axes[i][2];
    }
    return z>=-radius && std::abs(x)<=slope*(z+radius)+radius;
}

inline CameraSpaceTransform object_transform(const TrackView& view,const ObjectInstance& object,unsigned ticks,
                                             std::array<float,9>* axes=nullptr){
    auto position=object.position;
    std::array<float,4> q{};
    if(!object.frames.empty()){
        const unsigned interval=std::max(1u,unsigned(object.frame_interval));
        const size_t frame=(ticks/interval)%(object.frames.size()-1);
        const auto& a=object.frames[frame];
        const auto& b=object.frames[frame+1];
        const float fraction=float(ticks%interval)/interval;
        float dot=0;
        for(unsigned i=0;i<4;++i)dot+=float(a.rotation[i])*b.rotation[i];
        for(unsigned i=0;i<4;++i)q[i]=a.rotation[i]*(1-fraction)+(dot<0?-1.f:1.f)*b.rotation[i]*fraction;
        for(unsigned i=0;i<3;++i)position[i]=a.position[i]+std::int32_t(
            float(std::int64_t(b.position[i])-a.position[i])*fraction);
    }else for(unsigned i=0;i<4;++i)q[i]=float(object.rotation[i]);

    auto transform=track_transform(view,position);
    std::array<float,3> scale{1,1,1};
    if(object.type==2||object.type==5){
        for(unsigned i=0;i<3;++i)scale[i]=float(object.scale[i])/256.f;
    }else if(object.type==9)scale={q[2]/256.f,q[1]/256.f,q[2]/256.f};

    std::array<std::array<float,3>,3> local={{{1,0,0},{0,1,0},{0,0,1}}};
    if((object.flags&1)&&!object.midground){
        const float x=float(std::int64_t(position[0])-view.camera[0]);
        const float z=float(std::int64_t(position[2])-view.camera[2]);
        const float length=std::sqrt(x*x+z*z);
        const float c=length?z/length:1,s=length?x/length:0;
        local={{{c,0,-s},{0,1,0},{s,0,c}}};
    }else if(object.type==9){
        const float angle=q[0]*(6.283185307179586f/4096);
        const float c=std::cos(angle),s=std::sin(angle);
        local={{{c,0,-s},{0,1,0},{s,0,c}}};
    }else{
        const auto [x,y,z,w]=q;
        const float squared=x*x+y*y+z*z+w*w;
        if(squared>0){
            const float k=2/squared;
            local={{{1-k*(y*y+z*z),k*(x*y+w*z),k*(x*z-w*y)},
                    {k*(x*y-w*z),1-k*(x*x+z*z),k*(y*z+w*x)},
                    {k*(x*z+w*y),k*(y*z-w*x),1-k*(x*x+y*y)}}};
        }
    }
    const auto camera=transform;
    for(unsigned column=0;column<3;++column)for(unsigned row=0;row<3;++row){
        if(axes)(*axes)[column*3+row]=scale[column]*local[column][row];
        transform[column][row]=scale[column]*(camera[0][row]*local[column][0]+
            camera[1][row]*local[column][1]+camera[2][row]*local[column][2]);
    }
    return transform;
}

// Live props (including displaced signs) supply a 16.16 orientation.
// Consume the input immediately because it may point into game scratch memory.
template<class ReadAxis>
inline void orient_object(CameraSpaceTransform& transform,std::array<float,9>& axes,ReadAxis read){
    for(unsigned i=0;i<9;++i)axes[i]=float(read(i))*(1.f/65536.f);
    const auto camera=transform;
    for(unsigned col=0;col<3;++col)for(unsigned row=0;row<3;++row){
        float value=0;
        for(unsigned i=0;i<3;++i)value+=camera[i][row]*axes[col*3+i];
        transform[col][row]=value;
    }
}
}
