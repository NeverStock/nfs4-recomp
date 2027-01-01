#pragma once
#include "scene_view.hpp"
#include <cmath>

namespace nfs4::graphics {

// Built once per resident batch, including all vertices of the first
// scroll phase. Subsequent phases change only UVs. Test homogeneous
// coordinates so near-plane crossings never require division by W.
struct BatchBounds {
    float x=0,y=0,z=0,rx=-1,ry=0,rz=0;
    template<class Vertices>
    void build(const Vertices& points,unsigned start,unsigned count){
        rx=-1;
        if(!count)return;
        const auto& first=points[start];
        float l=first.x,r=l,b=first.y,t=b,n=first.z,f=n;
        for(unsigned i=0;i<count;++i){
            const auto& v=points[start+i];
            if(v.w!=1.f)return;
            l=std::min(l,v.x);r=std::max(r,v.x);
            b=std::min(b,v.y);t=std::max(t,v.y);
            n=std::min(n,v.z);f=std::max(f,v.z);
        }
        x=(l+r)*.5f;y=(b+t)*.5f;z=(n+f)*.5f;
        rx=(r-l)*.5f;ry=(t-b)*.5f;rz=(f-n)*.5f;
    }
    bool outside(const ClipBasis& m)const{
        if(rx<0)return false;
        const auto center=[&](unsigned i){return x*m[i]+y*m[i+4]+z*m[i+8]+m[i+12];};
        const auto radius=[&](unsigned i){
            return rx*std::abs(m[i])+ry*std::abs(m[i+4])+rz*std::abs(m[i+8]);
        };
        // Independent support intervals overestimate reach. Leave an
        // extra clip unit for the rounding of the GPU matrix product.
        const float w=center(3)+radius(3)+1.f;
        return w<0||std::abs(center(0))>w+radius(0)||std::abs(center(1))>w+radius(1);
    }
};
struct SceneBatch {
    unsigned page,first_vertex,vertex_count,first_index,index_count;
    bool cutout,two_sided,graded;
    int blend;
    std::uint16_t window=0;
    BatchBounds bounds{};
};
using BatchList=std::vector<SceneBatch>;
struct ChunkBatches {BatchList near,far,scenery,lines;};

// A lighting preview may use only the Z column. Defer projection until
// submission, but use the same transform, mesh choice and traversal order.
template<class Storage,class Visit>
inline void visit_world(const SceneView& view,const Storage& storage,Visit visit){
    const auto terrain=[&](const VisibleChunk& item){
        if(!item.terrain||view.hidden_terrain[item.index])return;
        const auto& chunk=storage.chunks[item.index];
        const auto& section=storage.track.chunks[item.index];
        const auto& origin=section.origin;
        // The gameplay row may still reach beyond the visual radius.
        if(!in_draw_range(view.camera,origin,view.scenery_range,section.radius))return;
        // Detail flags in the game row are for simulation callbacks. Use
        // the same full mesh and markings on both sides of that row.
        const auto& ground=chunk.near.empty()?chunk.far:chunk.near;
        visit(track_transform(view.camera,origin),SceneInstance{origin,-1,nullptr},ground,
              &chunk.scenery,chunk.lines.empty()?nullptr:&chunk.lines);
    };
    for(const auto& item:view.chunks)terrain(item);
    for(const auto& item:view.distant_chunks)terrain(item);
    for(const auto& object:view.objects)
        visit(object.transform,SceneInstance{object.origin,object.light,&object.axes},
              storage.objects[object.mesh],nullptr,nullptr);
}

struct TriangleCounts {unsigned ground=0,objects=0;};

// Issue complete ranges in game order. A camera can stream these straight
// to its backend or record them on a worker. Road markings are biased
// toward the eye and neither write depth nor select a distance palette.
template<class Storage,class Range>
inline TriangleCounts prepare_world(const SceneView& view,const Storage& storage,
                                    const Perspective& lens,Range range){
    TriangleCounts counts;
    visit_world(view,storage,[&](const CameraSpaceTransform& transform,const SceneInstance& pose,
                                 const BatchList& primary,const BatchList* scenery,const BatchList* lines){
        auto basis=clip_basis(transform,lens);
        if(scenery){
            counts.ground+=range(basis,pose,true,primary);
            counts.objects+=range(basis,pose,true,*scenery);
        }else counts.objects+=range(basis,pose,true,primary);
        if(lines){
            for(unsigned i=0;i<16;i+=4)basis[i+2]-=basis[i+3]*0.00002f;
            counts.ground+=range(basis,pose,false,*lines);
        }
    });
    return counts;
}

// Optional worker output. Borrow only immutable batches and poses, with no
// reference to a graphics API. Resolve texture pages at consumption time.
struct WorldPlan {
    struct Range {ClipBasis basis;SceneInstance pose;bool depth;};
    struct Command {const SceneBatch* batch;unsigned range;};
    std::vector<Range> ranges;
    std::vector<Command> solid,blended;
    TriangleCounts counts;
    int width=0,height=0;
    std::uint32_t generation=0;

    template<class World,class Storage>
    void encode(const World& world,const Storage& storage,int w,int h){
        generation=0;
        ranges.clear();solid.clear();blended.clear();
        width=w;height=h;
        counts=prepare_world(world,storage,world.projection(w,h),
            [&](const ClipBasis& basis,const SceneInstance& pose,bool depth,const BatchList& batches){
                if(batches.empty())return 0u;
                const unsigned range=unsigned(ranges.size());
                ranges.push_back({basis,pose,depth});
                unsigned triangles=0;
                for(const auto& batch:batches){
                    (batch.blend<0?solid:blended).push_back({&batch,range});
                    triangles+=batch.index_count/3;
                }
                return triangles;
            });
        generation=world.generation;
    }
};

// Opaque ranges are consumed immediately. Keep only blended batches for
// the final pass. Borrowed buffers, clip planes and axes live through flush.
template<class Buffers>
class ScenePasses {
    struct Draw {
        const Buffers* buffers;
        const SceneBatch* batch;
        ClipBasis basis;
        float depth;
        bool palette;
        SceneInstance instance;
        std::uint32_t color;
        const std::array<float,4>* clip;
    };
    std::vector<Draw> blended;
public:
    template<class Emit>
    unsigned submit(const Buffers& buffers,const BatchList& batches,const ClipBasis& basis,
                    const SceneInstance& pose,bool write,bool palette,Emit emit,
                    float scale=1,std::uint32_t color=0xffffffff,const std::array<float,4>* clip=nullptr){
        unsigned triangles=0;
        for(const auto& batch:batches){
            if(batch.blend>=0)
                blended.push_back({&buffers,&batch,basis,basis[15]*scale,palette,pose,color,clip});
            else emit(buffers,batch,basis,write,palette,color,clip);
            triangles+=batch.index_count/3;
        }
        return triangles;
    }

    template<class Emit>
    TriangleCounts consume(WorldPlan& plan,const Buffers& terrain,SceneInstance& current,Emit emit){
        unsigned last=~0u;
        for(const auto& cmd:plan.solid){
            const auto& range=plan.ranges[cmd.range];
            if(last!=cmd.range){current=range.pose;last=cmd.range;}
            emit(terrain,*cmd.batch,range.basis,range.depth,range.depth,0xffffffff,nullptr);
        }
        for(const auto& cmd:plan.blended){
            const auto& r=plan.ranges[cmd.range];
            blended.push_back({&terrain,cmd.batch,r.basis,r.basis[15],r.depth,r.pose,0xffffffff,nullptr});
        }
        plan.generation=0;
        return plan.counts;
    }

    template<class Emit>
    void flush(SceneInstance& current,Emit emit){
        // Equal depths retain source order, including interleaved materials.
        const auto farther=[](const Draw& a,const Draw& b){return a.depth>b.depth;};
        if(!std::is_sorted(blended.begin(),blended.end(),farther))
            std::stable_sort(blended.begin(),blended.end(),farther);
        for(const auto& draw:blended){
            current=draw.instance;
            emit(*draw.buffers,*draw.batch,draw.basis,false,draw.palette,draw.color,draw.clip);
        }
        blended.clear();
    }
};
}
