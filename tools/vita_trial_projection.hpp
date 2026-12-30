#pragma once
#include "race_scene.hpp"
#include "platform.hpp"
#include <array>
#include <vector>

// A trial in the direct path. Publish only independent data. No worker
// accesses the emulated address space, texture cache or graphics context.
namespace nfs4vita {
void start_car_surfaces(void (*)());
void finish_car_surfaces();
namespace trial {
using namespace scene_geometry;
struct Sample {
    CameraSpaceTransform input;
    ClipBasis output;
    int depth;
};
struct Batch {
    int view=-1;
    int width=0,height=0;
    float lens=0,x=0,y=0;
    bool cars=false;
    std::vector<Sample> entries;
    void project(){
        const float unit=cars?4.f:1.f;
        Perspective p{2*lens/width,-2*lens/height,2*x/width-1,1-2*y/height,unit,32768*unit};
        for(auto& e:entries){
            e.output=clip_basis(e.input,p);
            if(cars){
                const float offset=4.f*e.depth;
                e.output[14]-=2.f*p.near_plane*offset/std::max(512.f,e.output[15]-offset);
            }
        }
    }
};
inline Batch pending[2];
inline unsigned serial=0;
inline int running=-1;
inline std::array<int,64> previous_width{},previous_height{};
inline void join(){
    if(running<0)return;
    finish_car_surfaces();
    running=-1;
}
inline void submit(const RaceSceneFrame& frame){
    if(mode!=1&&mode!=3)return;
    const auto id=unsigned(frame.view);
    if(id>=64)return;
    join();
    // If a view is rebuilt before its previous version was drawn, retire it.
    for(auto& old:pending)if(old.view==int(id))old.view=-1;
    if(!previous_width[id]||!previous_height[id])return;
    const auto index=serial++&1u;
    Batch& b=pending[index];
    b.view=int(id);b.width=previous_width[id];b.height=previous_height[id];
    b.lens=frame.lens;b.x=frame.centre_x;b.y=frame.centre_y;
    b.cars=mode==3;
    b.entries.clear();
    if(b.cars){
        for(const auto& car:frame.cars)b.entries.push_back({car.part.transform,{},car.depth_offset});
    }else{
        for(const auto& object:frame.objects)b.entries.push_back({object.transform,{},0});
    }
    if(b.entries.empty()){b.view=-1;return;}
    running=int(index);
    start_car_surfaces([]{pending[running].project();});
}
inline const Batch* acquire(const RaceSceneFrame& frame,int width,int height){
    if(mode!=1&&mode!=3)return nullptr;
    join();
    unsigned id=unsigned(frame.view);
    if(id>=64)return nullptr;
    previous_width[id]=width;previous_height[id]=height;
    for(auto& b:pending)if(b.view==int(id)){
        b.view=-1;
        if(b.width!=width||b.height!=height||frame.lens!=b.lens||frame.centre_x!=b.x||
           frame.centre_y!=b.y||b.entries.size()!=(b.cars?frame.cars.size():frame.objects.size()))return nullptr;
        hits+=unsigned(b.entries.size());
        return &b;
    }
    return nullptr;
}
}
}
