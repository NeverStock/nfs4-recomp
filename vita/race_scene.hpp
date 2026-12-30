#pragma once
#include "scene_meshes.hpp"
#include "../shared/graphics/surface_rules.hpp"
#include <string>

namespace nfs4vita {

// Race parts use a different dispatch from the rotating menu preview.
// Plain traffic panels select an atlas cell, even with active damage bits
// for another part of the same car (DrawC_Prim, 800C0D74).
using nfs4::graphics::SurfaceRules;
inline constexpr bool car_has_overlays(u32 options){return SurfaceRules::HasOverlays(options);}
inline constexpr bool car_has_skin_shift(u32 options){return SurfaceRules::HasSkinShift(options);}
inline constexpr unsigned car_material_variant(unsigned selection,unsigned flags){
    return SurfaceRules::Variant(selection,flags,flags);
}

struct RaceSceneCar {
    scene_geometry::CarPartInstance part;
    u32 materials;
    std::array<u8,4> plate_offsets;
#ifdef NFS4_DIRECT_DRAWS
    // Material state belongs to the part currently in scratchpad. It is
    // overwritten by the time a second car or a mirror is submitted.
    u32 tint=0x808080,reflection_tint[2]{},overlay=0;
    // A zero offset is a valid selected livery, distinct from the plate path.
    u32 shift=0;
    struct Map {u16 uv,clut,page;};
    Map maps[2]{};
    u8 scroll=0;
    bool reversed=false;
    float depth_offset=0;
    std::array<float,3> depth_gradient{};
    std::array<float,4> arch_clip{};
    std::array<int16_t,10> rotation{};
    std::array<int32_t,3> translation{};
    unsigned variants=0; // One-based snapshot index, zero means no overlay.
#endif
};

struct RaceSceneWorld : nfs4::graphics::SceneView {
#ifndef NFS4_DESKTOP_MESH
    u32 view_address=0;
    bool reverse_winding=false;
    unsigned direct_effects=0,material_triangles=0;
    std::array<int,6> fog{};
#endif
#ifdef NFS4_SCENE_JOBS
    u32 generation=0;
#endif
};

// Capturing car materials never mutates the published world subobject.
struct RaceSceneFrame : RaceSceneWorld {
    std::vector<RaceSceneCar> cars;
#ifdef NFS4_DIRECT_DRAWS
    using Variants=std::array<u16,256>;
    std::vector<Variants> car_variants;
    const Variants& variants_for(const RaceSceneCar& car)const{
        static constexpr Variants empty{};
        return car.variants?car_variants[car.variants-1]:empty;
    }
#endif
};

extern std::string race_scene_track;
extern bool race_scene_enabled;
bool prepare_race_scene(Cpu& cpu,Memory& memory);
void prepare_race_scene_cars(Cpu& cpu,Memory& memory);
const scene_geometry::TrackGeometry* load_race_scene(const std::string& track,Memory& memory);
void draw_race_scene(int view,Memory& memory,const RaceSceneFrame& frame);
void submit_race_scene(int view,Memory& memory,unsigned effects=0,unsigned triangles=0);
void reset_race_scene_frame();
void release_race_scene();
bool race_scene_horizon_packet(u32 address);
bool race_scene_effect_packet(u32 address);

}
