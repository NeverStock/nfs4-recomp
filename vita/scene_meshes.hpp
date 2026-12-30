#pragma once
#include "scene_geometry.hpp"
#include "../shared/graphics/scene_view.hpp"
#include "gxm/mesh.hpp"
#ifdef __SWITCH__
#include <deque>
#endif

namespace nfs4vita { class Disc; }

namespace nfs4vita::scene_geometry {

struct MeshBatch {
    u16 material,flags;
    unsigned first_vertex,vertex_count,first_index,index_count;
};

// The indices in each batch are relative to its first vertex. Both streams
// can be uploaded once and reused with a different transform every frame.
struct IndexedMesh {
    std::vector<mesh::Vertex> vertices;
    std::vector<u16> indices;
    std::vector<MeshBatch> batches;
};

// sceGxmDraw requires a word-aligned index address. Padding is outside each
// batch's index_count so odd-length triangle batches keep their original count.
struct ResidentMeshData {
#ifdef __SWITCH__
    // GLES streams visible triangles from CPU memory. Growing one contiguous
    // track here can require two multi-megabyte blocks in the applet heap.
    std::deque<mesh::Vertex> vertices;
#else
    std::vector<mesh::Vertex> vertices;
#endif
    std::vector<u16> indices;
    std::vector<MeshBatch> batches;

    void append(const IndexedMesh& mesh);
};

struct TrackMeshes {
    struct Chunk {
        IndexedMesh near_terrain,far_terrain,scenery,lines;
    };
    struct Material {
        u16 shape;
        unsigned frames,interval;
        bool scroll;
    };
    std::vector<Chunk> chunks;
    std::vector<IndexedMesh> objects;
    std::vector<Material> materials;
};

struct TrackScene {
    TrackGeometry track;
    TrackMeshes meshes;
    std::vector<TextureImage> textures;
    std::array<TextureImage,10> line_textures;
};

bool build_track_meshes(const TrackGeometry& track,const std::vector<TextureImage>& textures,TrackMeshes& result);
using ReadSceneFile=bool(*)(void*,const char*,std::vector<u8>&);
bool load_track_scene(const char* geometry_file,ReadSceneFile read,void* source,TrackScene& result);
bool load_track_scene(Disc& disc,const char* geometry_file,TrackScene& result);
IndexedMesh build_car_mesh(const CarPart& part);
std::array<u16,4> track_texture_uv(const TrackMaterial& material,const TextureImage& image);

using nfs4::graphics::CameraSpaceTransform;
using nfs4::graphics::ClipBasis;
using nfs4::graphics::Perspective;
using nfs4::graphics::clip_basis;

struct CarPartInstance {
    u32 model;
    CameraSpaceTransform transform;
    u8 slot,visibility;
};

using nfs4::graphics::track_transform;
using nfs4::graphics::object_transform;
bool read_car_transform(SceneMemory& memory,u32 axes,u32 origin,CameraSpaceTransform& result);
bool read_car_instances(SceneMemory& memory,u32 globals,u32 vehicle,std::vector<CarPartInstance>& result);

}
