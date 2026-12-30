#pragma once
#include "scene_meshes.hpp"
#include "../shared/graphics/vehicle_presentation.hpp"

namespace nfs4vita {
// Both collectors use the game scene reader. It keeps its target-specific
// matrix conversion (including the ARM NEON fast path) outside the policy.
struct VehicleSource {
    using View=scene_geometry::TrackView;
    scene_geometry::SceneMemory& memory;

    bool transform(u32 axes,u32 origin,scene_geometry::CameraSpaceTransform& result) const {
        return scene_geometry::read_car_transform(memory,axes,origin,result);
    }
    static auto camera(const View& view,const scene_geometry::Position& ground) {
        return scene_geometry::track_transform(view,ground);
    }
};
}
