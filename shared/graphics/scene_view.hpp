#pragma once
#include "track_geometry.hpp"
#include "race_options.hpp"

namespace nfs4::graphics {

using ClipBasis=std::array<float,16>;
struct Perspective {
    float scale_x,scale_y,centre_x,centre_y;
    float near_plane,far_plane;
};

inline ClipBasis clip_basis(const CameraSpaceTransform& transform,const Perspective& projection){
    // Infinite far projection. Track, cars, shadows and effects must share
    // window depth 1 - near / z, including at the far end of a long straight.
    ClipBasis basis;
    for(unsigned column=0;column<4;++column){
        const auto& coordinate=transform[column];
        const float z=coordinate[2];
        basis[4*column]=coordinate[0]*projection.scale_x+z*projection.centre_x;
        basis[4*column+1]=coordinate[1]*projection.scale_y+z*projection.centre_y;
        basis[4*column+2]=z;
        basis[4*column+3]=z;
    }
    basis[14]-=2*projection.near_plane;
    return basis;
}

inline std::uint32_t visibility_word(const VisibleChunk& entry){
    return std::uint32_t(entry.index) | (entry.low_detail?0u:4u<<16) |
           (entry.terrain?1u<<24:0u) | (entry.objects?2u<<24:0u);
}

// One camera owns the copied object poses until its last transparent draw.
// Only seal the view after the last object has been collected.
struct SceneView {
    using ObjectAxes=std::array<float,9>;
    struct ObjectPose {
        unsigned mesh;
        CameraSpaceTransform transform;
        Position origin;
        int light;
        ObjectAxes axes;
    };
    std::vector<ObjectPose> objects;
    int view=-1;
    unsigned ticks=0;
    TrackView camera{};
    std::vector<VisibleChunk> chunks;
    std::vector<VisibleChunk> distant_chunks;
    std::bitset<1024> hidden_terrain,hidden_scenery;
    float scenery_range=0;
    unsigned resident_count=0;
    float lens=190,centre_x=160,centre_y=120;

    // Allow extra horizontal space for the widescreen projection and mirrors.
    float side_slope()const{return std::max(1.f,(240.f+std::abs(centre_x-160))/std::max(lens,1.f));}

    bool begin(const TrackGeometry& track,int id,unsigned time,float focal,float x,float y){
        view=-1;
        objects.clear();
        resident_count=0;
        distant_chunks.clear();
        hidden_terrain.reset();
        hidden_scenery.reset();
        // Keep the 200% game view identical for all extended modes. Only
        // the native pass may see extra geometry beyond that view.
        auto local=race_options;
        // Scale the stock full-detail radius. Using the far limit for
        // low-detail strips would already cover most courses at 200%.
        // One distance unit is 32768 world units or 32 mesh units.
        const auto base=camera.near_distance_squared?
            std::min(camera.near_distance_squared,camera.far_distance_squared):camera.far_distance_squared;
        scenery_range=local.draw==RaceOptions::unlimited?std::numeric_limits<float>::infinity():
            std::sqrt(float(base))*32.f*local.draw/100.f;
        if(local.draw==RaceOptions::unlimited||local.draw>200)local.draw=200;
        auto rules=camera;
        rules.near_distance_squared=local.distance_squared(camera.near_distance_squared);
        rules.far_distance_squared=local.distance_squared(camera.far_distance_squared);
        rules.line_distance_squared=local.distance_squared(camera.line_distance_squared);
        select_chunks(track,rules,chunks,local.draw);
        if(camera.chunk>=track.chunks.size())return false;
        view=id;ticks=time;lens=focal;centre_x=x;centre_y=y;
        // The original row can explicitly show a crossing, an overpass or
        // just its props. Neighbour rows are for gameplay and cannot make
        // a disconnected section visible from this camera.
        hidden_terrain=hidden_scenery=~connected_sections(track,camera);
        for(auto entry:track.chunks[camera.chunk].visibility){
            if(entry&0x0800)continue;
            hidden_terrain.set(entry&1023,(entry&0x2000)!=0);
            // The stock object LOD flag limits simulation submissions.
            // Keep resident placements on a visible road at every LOD.
            hidden_scenery.set(entry&1023,(entry&0x6000)==0x6000);
        }
        // Fill eligible gaps without growing the game's 36-entry buffer.
        std::bitset<1024> terrain;
        for(const auto& entry:chunks)if(entry.terrain)terrain.set(entry.index);
        const float slope=side_slope();
        for(unsigned i=0;i<track.chunks.size();++i){
            const auto& chunk=track.chunks[i];
            if(!hidden_terrain[i]&&!terrain[i]&&in_draw_range(camera,chunk.origin,scenery_range,chunk.radius)&&
               resident_in_view(camera,chunk.origin,chunk.radius,slope))
                distant_chunks.push_back({std::uint16_t(i),true,false,false,true});
        }
        return true;
    }

    static bool before(const ObjectPose& a,const ObjectPose& b){
        return a.mesh!=b.mesh?a.mesh<b.mesh:a.origin<b.origin;
    }

    // The game only submits props from its short visibility row. Seed this
    // camera with resident placements, then let live poses replace matches.
    template<class Active>
    void add_scenery(const TrackGeometry& track,Active active){
        const float slope=side_slope();
        const auto roadside=roadside_sections(track,camera);
        for(const auto& object:track.instances){
            if(!object.frames.empty()||object.mesh>=track.objects.size())continue;
            // Beyond the visible ribbon, only extend the local roadside
            // below eye level. An uphill prop without its supporting ground
            // can float against the sky. Authored crossings and persistent
            // scenery are independent of this extra visibility pass.
            if(object.chunk<track.chunks.size()&&hidden_scenery[object.chunk]&&
               (!roadside[object.chunk]||object.position[1]>camera.camera[1]))continue;
            float scale=1;
            int light=-1;
            if(object.type==9){
                scale=std::max(std::abs(int(object.rotation[1])),std::abs(int(object.rotation[2])))/256.f;
                light=object.rotation[3];
            }else if(object.type==2||object.type==5){
                for(int s:object.scale)scale=std::max(scale,std::abs(s)/256.f);
                if(object.type==2)light=std::int16_t(object.simulation_index+256*object.break_group);
            }
            const float radius=scale*track.objects[object.mesh].radius;
            if(!in_draw_range(camera,object.position,scenery_range,radius)||
               !resident_in_view(camera,object.position,radius,slope))continue;
            // A displaced or destroyed sign must not reappear on its post.
            if(object.type==5&&active(object))continue;
            auto& pose=objects.emplace_back();
            pose.mesh=object.mesh;pose.origin=object.position;pose.light=light;
            pose.transform=object_transform(camera,object,ticks,&pose.axes);
        }
        std::sort(objects.begin(),objects.end(),before);
        objects.erase(std::unique(objects.begin(),objects.end(),[](const auto& a,const auto& b){
            return a.mesh==b.mesh&&a.origin==b.origin;
        }),objects.end());
        resident_count=unsigned(objects.size());
    }

    template<class ReadAxis>
    void add_object(unsigned mesh,const Position& origin,int light,bool transformed,ReadAxis read){
        ObjectPose pose{mesh,track_transform(camera,origin),origin,light,{1,0,0,0,1,0,0,0,1}};
        if(transformed)orient_object(pose.transform,pose.axes,read);
        if(resident_count){
            auto end=objects.begin()+resident_count;
            auto found=std::lower_bound(objects.begin(),end,pose,before);
            if(found!=end&&found->mesh==mesh&&found->origin==origin){*found=pose;return;}
        }
        // A visible section can contain objects beyond its own bounds.
        // Matching resident meshes already passed the scaled bounds test.
        if(in_draw_range(camera,origin,scenery_range,0))objects.push_back(pose);
    }

    Perspective projection(int width,int height)const{
        return {2*lens/width,-2*lens/height,2*centre_x/width-1,1-2*centre_y/height,1,32768};
    }

    unsigned palette_count(unsigned count)const{
        for(const auto& o:objects)
            if(o.light>=0)count=std::max(count,unsigned(o.light)+1);
        return count;
    }
};

struct SceneInstance {
    Position origin;
    int light;
    const SceneView::ObjectAxes* axes;
};

}
