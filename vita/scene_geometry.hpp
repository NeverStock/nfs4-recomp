#pragma once
#include "runtime.hpp"
#include "../shared/graphics/track_geometry.hpp"
#include <array>
#include <vector>

namespace nfs4vita::scene_geometry {

#ifdef NFS4_DESKTOP_MESH
class SceneMemory {
public:
    SceneMemory(const u8* ram,unsigned size):ram(ram),size(size){}
    const u8* mapped_span(u32 address,u32 bytes,bool) const{
        const u32 physical=address&0x1fffffffu;
        if(!size||physical>=0x800000u)return nullptr;
        const u32 offset=physical&(size-1);
        return bytes<=size-offset?ram+offset:nullptr;
    }
    template<class T> T read(u32 address) const{
        T value{};
        if(const auto* bytes=mapped_span(address,sizeof(T),false))
            std::memcpy(&value,bytes,sizeof(T));
        return value;
    }
    u8 ReadU8(u32 address) const{return read<u8>(address);}
    u16 ReadU16(u32 address) const{return read<u16>(address);}
    u32 ReadU32(u32 address) const{return read<u32>(address);}
private:
    const u8* ram;
    unsigned size;
};
#else
using SceneMemory=Memory;
#endif

using nfs4::graphics::Position;
using nfs4::graphics::TrackVertex;
using nfs4::graphics::Quad;
using nfs4::graphics::TrackSlice;
using nfs4::graphics::TrackLinePoint;
using nfs4::graphics::TrackChunk;
using nfs4::graphics::TrackMaterial;
using nfs4::graphics::ObjectMesh;
using nfs4::graphics::ObjectFrame;
using nfs4::graphics::ObjectInstance;
using nfs4::graphics::TrackGeometry;
using nfs4::graphics::VisibleChunk;
using nfs4::graphics::TrackView;

// Mirror DrawW_BuildChunkObjectFacets and Object_GetAnim without invoking
// simulation callbacks from the renderer. All reads belong to this camera.
inline bool displaced(SceneMemory& memory,const ObjectInstance& object){
    const u32 table=memory.ReadU32(0x8013e79c);
    if(!table||object.chunk==UINT32_MAX)return false;
    const u32 chunk=table+112*object.chunk;
    const u32 objects=memory.ReadU32(chunk+0x40);
    if(objects&&(memory.ReadU8(objects+4+object.record_offset+2)&0x80))return true;
    const u32 simulation=memory.ReadU32(chunk+0x50);
    if(!simulation)return false;
    const u32 record=simulation+4+20*object.simulation_index;
    const int index=std::int16_t(memory.ReadU16(record+14));
    return memory.ReadU32(0x80117018+4*index)!=0;
}

struct CarFace {
    std::array<u8,3> vertices;
    std::array<u16,3> uv;
    u16 flags;
    u8 material;
};

struct CarPart {
    Position translation{};
    std::vector<std::array<std::int16_t,3>> vertices,normals;
    std::vector<CarFace> faces;
};

struct TextureImage {
    std::array<char,4> name;
    u16 width,height;
    u16 texture_x,texture_y;
    std::int16_t centre_x,centre_y;
    u8 blend,depth;
    bool rotated,transposed;
    // The PSH alpha bit is retained for independent opaque and translucent passes.
    std::vector<u16> texels;
};

bool decode_track(const u8* data,size_t bytes,TrackGeometry& result);
bool read_car_part(SceneMemory& memory,u32 model,CarPart& result);
bool decode_textures(const u8* data,size_t bytes,std::vector<TextureImage>& result);

bool read_track_view(SceneMemory& memory,u32 address,u32 context,TrackView& result);
using nfs4::graphics::select_chunks;

}
