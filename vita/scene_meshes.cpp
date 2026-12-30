#include "scene_meshes.hpp"
#include "disc.hpp"
#include <algorithm>
#include <cmath>
#include <cctype>
#include <map>
#include <utility>
#if defined(__vita__) && defined(__ARM_NEON) && defined(NFS4_DIRECT_DRAWS)
#include <arm_neon.h>
#include "platform.hpp"
#endif

namespace nfs4vita::scene_geometry {
namespace {

struct Builder {
    IndexedMesh mesh;
    std::map<u32,u16> corners;

    void begin(u16 material,u16 flags){
        corners.clear();
        mesh.batches.push_back({material,flags,unsigned(mesh.vertices.size()),0,
                                unsigned(mesh.indices.size()),0});
    }

    void corner(u8 id,u16 uv,const std::array<std::int16_t,3>& position,u32 colour){
        auto& batch=mesh.batches.back();
        const auto key=(u32(id)<<16)|uv;
        const auto [entry,inserted]=corners.try_emplace(key,u16(batch.vertex_count));
        if(inserted){
            mesh.vertices.push_back({float(position[0]),float(position[1]),float(position[2]),1,
                                     float(uv&255),float(uv>>8),colour});
            ++batch.vertex_count;
        }
        mesh.indices.push_back(entry->second);
        ++batch.index_count;
    }
};

using UV=std::array<u16,4>;

UV track_uv(const TrackMaterial& material,const TextureImage& image){
    const u16 u=std::min<unsigned>(image.width-1,255),v=u16(std::min<unsigned>(image.height-1,255)<<8);
    UV uv=image.rotated?UV{v,0,u16(u|v),u}:UV{0,u,v,u16(u|v)};
    const auto permute=[&](const std::array<unsigned,4>& order){
        uv={uv[order[0]],uv[order[1]],uv[order[2]],uv[order[3]]};
    };
    if(material.uv_flags&0x10)permute({1,0,3,2});
    if(material.uv_flags&0x40)permute({2,3,0,1});
    if(material.uv_flags&0x02)permute({2,0,3,1});
    else if(material.uv_flags&0x04)permute({3,2,1,0});
    else if(material.uv_flags&0x08)permute({1,3,0,2});
    return uv;
}

u32 vertex_colour(const TrackGeometry&,u16 index){
    // Resolve the live light table for each visible instance and camera.
    return index;
}

void append_quads(Builder& builder,const TrackGeometry& track,const std::vector<UV>& uv,
                  const std::vector<TrackVertex>& vertices,const std::vector<Quad>& quads,u16 depth_bias){
    std::map<u16,std::vector<const Quad*>> groups;
    for(const auto& quad:quads)groups[quad.material].push_back(&quad);
    for(const auto& [material,faces]:groups){
        builder.begin(material,depth_bias);
        for(const auto* face:faces)for(const unsigned i:{0,1,2,2,1,3}){
            const u8 id=face->vertices[i];
            const auto& point=vertices[id];
            builder.corner(id,uv[material][i],point.position,vertex_colour(track,point.light));
        }
    }
}

unsigned texture_variant(const TrackMaterial& material,const std::vector<TextureImage>& textures){
    if(!(material.flags&0x02))return material.shape;
    const auto& base=textures[material.shape].name;
    for(unsigned i=0;i<textures.size();++i){
        const auto& name=textures[i].name;
        if(name[0]=='!'&&name[1]==base[1]&&name[2]==base[2]&&
           unsigned(u8(name[3]))==unsigned('0')+material.interval)return i;
    }
    return material.shape;
}

IndexedMesh line_mesh(const TrackGeometry& track,const TrackChunk& chunk,const std::array<TextureImage,10>& textures){
    IndexedMesh mesh;
    std::array<std::vector<unsigned>,10> segments;
    for(unsigned i=0;i+1<chunk.lines.size();++i){
        const auto type=chunk.lines[i].type;
        if(type<segments.size())segments[type].push_back(i);
    }
    for(unsigned type=0;type<segments.size();++type){
        if(segments[type].empty())continue;
        const auto uv=track_uv({},textures[type]);
        MeshBatch batch{u16(type),0,unsigned(mesh.vertices.size()),0,unsigned(mesh.indices.size()),0};
        for(unsigned segment:segments[type]){
            constexpr unsigned ends[]={1,0,1,0};
            for(unsigned corner=0;corner<4;++corner){
                const auto& point=chunk.lines[segment+ends[corner]];
                const auto& vertex=chunk.vertices[point.vertex];
                const auto& right=track.slices[chunk.first_slice+point.slice].right;
                const int sign=corner<2?1:-1;
                const auto coord=[&](unsigned i){return float(vertex.position[i]+sign*(int(right[i])>>3));};
                mesh.vertices.push_back({coord(0),coord(1),coord(2),1,float(uv[corner]&255),
                                         float(uv[corner]>>8),vertex_colour(track,vertex.light)});
            }
            for(unsigned corner:{0,1,2,2,1,3})mesh.indices.push_back(u16(batch.vertex_count+corner));
            batch.vertex_count+=4;batch.index_count+=6;
        }
        mesh.batches.push_back(batch);
    }
    return mesh;
}
}

std::array<u16,4> track_texture_uv(const TrackMaterial& material,const TextureImage& image){
    return track_uv(material,image);
}

void ResidentMeshData::append(const IndexedMesh& mesh){
    const auto base_vertex=unsigned(vertices.size());
    vertices.insert(vertices.end(),mesh.vertices.begin(),mesh.vertices.end());
    for(auto batch:mesh.batches){
        const auto first=mesh.indices.begin()+batch.first_index;
        if(indices.size()%2)indices.push_back(0);
        batch.first_vertex+=base_vertex;
        batch.first_index=unsigned(indices.size());
        indices.insert(indices.end(),first,first+batch.index_count);
        batches.push_back(batch);
    }
}

bool build_track_meshes(const TrackGeometry& track,const std::vector<TextureImage>& textures,TrackMeshes& result){
    TrackMeshes meshes;
    std::vector<UV> uv;
    uv.reserve(track.materials.size());
    meshes.materials.reserve(track.materials.size());
    for(const auto& material:track.materials){
        if(material.shape>=textures.size())return false;
        const unsigned shape=texture_variant(material,textures);
        const unsigned frames=(material.flags&4)?std::max(1u,unsigned(material.frames)):1;
        if(frames>textures.size()-shape)return false;
        meshes.materials.push_back({u16(shape),frames,std::max(1u,unsigned(material.interval)),
                                     bool(material.flags&0x80)});
        uv.push_back(track_uv(material,textures[shape]));
    }

    meshes.chunks.reserve(track.chunks.size());
    for(const auto& chunk:track.chunks){
        Builder near,far,scenery;
        append_quads(near,track,uv,chunk.vertices,chunk.strips,125);
        append_quads(near,track,uv,chunk.vertices,chunk.quads[3],30);
        append_quads(far,track,uv,chunk.vertices,chunk.low_strips,125);
        append_quads(far,track,uv,chunk.vertices,chunk.quads[0],125);
        append_quads(far,track,uv,chunk.vertices,chunk.quads[1],30);
        append_quads(scenery,track,uv,chunk.scenery_vertices,chunk.scenery,125);
        append_quads(scenery,track,uv,chunk.scenery_vertices,chunk.scenery_instances,50);
        meshes.chunks.push_back({std::move(near.mesh),std::move(far.mesh),std::move(scenery.mesh),{}});
    }

    meshes.objects.reserve(track.objects.size());
    for(const auto& object:track.objects){
        Builder builder;
        append_quads(builder,track,uv,object.vertices,object.quads,0);
        meshes.objects.push_back(std::move(builder.mesh));
    }

    result=std::move(meshes);
    return true;
}

bool load_track_scene(const char* geometry_file,ReadSceneFile read,void* source,TrackScene& result){
    const std::string geometry=geometry_file;
    const size_t extension=geometry.find_last_of('.');
    if(extension==std::string::npos)return false;
    const auto textures=geometry.substr(0,extension)+"0.PSH";

    TrackScene scene;
    std::vector<u8> raw;
    const auto read_file=[&](const char* path){return read(source,path,raw);};
    if(!read_file(geometry.c_str())||!decode_track(raw.data(),raw.size(),scene.track)||
       !read_file(textures.c_str())||!decode_textures(raw.data(),raw.size(),scene.textures)||
       !build_track_meshes(scene.track,scene.textures,scene.meshes))return false;
    auto stem=geometry.substr(geometry.find_last_of("/\\")+1);
    for(char& ch:stem)ch=char(std::toupper(u8(ch)));
    const char* line_file="ZSFX.PSH";
    if(stem.compare(0,5,"ZTR04")==0)
        line_file=(stem[5]=='W'||stem[5]=='S')?"ZSFX4W.PSH":"ZSFX4.PSH";
    std::vector<TextureImage> shapes;
    if(!read_file(line_file)||!decode_textures(raw.data(),raw.size(),shapes))return false;
    for(auto& shape:shapes)if(shape.name[0]=='L'&&shape.name[1]=='I'&&shape.name[2]=='N'&&
                            shape.name[3]>='0'&&shape.name[3]<='9')
        scene.line_textures[shape.name[3]-'0']=std::move(shape);
    for(const auto& image:scene.line_textures)if(image.texels.empty())return false;
    for(unsigned i=0;i<scene.meshes.chunks.size();++i)
        scene.meshes.chunks[i].lines=line_mesh(scene.track,scene.track.chunks[i],scene.line_textures);
    result=std::move(scene);
    return true;
}

#ifndef NFS4_DESKTOP_MESH
bool load_track_scene(Disc& disc,const char* geometry_file,TrackScene& result){
    return load_track_scene(geometry_file,[](void* source,const char* path,std::vector<u8>& raw){
        auto& cd=*static_cast<Disc*>(source);
        DiscFile file;
        if(!cd.find(path,file)||!file.bytes)return false;
        raw.resize(file.bytes);
        return cd.read(file,0,raw.data(),file.bytes);
    },&disc,result);
}
#endif

IndexedMesh build_car_mesh(const CarPart& part){
    std::map<std::pair<u8,u16>,std::vector<const CarFace*>> groups;
    for(const auto& face:part.faces)groups[{face.material,face.flags}].push_back(&face);
    Builder builder;
    for(const auto& [key,faces]:groups){
        builder.begin(key.first,key.second);
        for(const auto* face:faces)for(unsigned i=0;i<3;++i){
            const u8 id=face->vertices[i];
            builder.corner(id,face->uv[i],part.vertices[id],0xffffffff);
        }
    }
    return std::move(builder.mesh);
}

bool read_car_transform(SceneMemory& memory,u32 axes,u32 origin,CameraSpaceTransform& result){
    const auto* matrix=memory.mapped_span(axes,36,false);
    const auto* translation=memory.mapped_span(origin,12,false);
    if(!matrix||!translation)return false;
#if defined(__vita__) && defined(__ARM_NEON) && defined(NFS4_DIRECT_DRAWS)
    // The position is not necessarily adjacent to the nine matrix words.
    // Copy exactly the two checked ranges, never the next part.
    alignas(16) int32_t words[12];
    std::memcpy(words,matrix,36);
    std::memcpy(words+9,translation,12);
    const auto v=vld3q_s32(words);
    const float32x4_t scales={1.f/65536,1.f/65536,1.f/65536,1.f/256};
    float32x4x3_t f;
    for(unsigned i=0;i<3;++i)f.val[i]=vmulq_f32(vcvtq_f32_s32(v.val[i]),scales);
    f.val[1]=vnegq_f32(f.val[1]);
    alignas(16) float xyz[12];
    vst3q_f32(xyz,f);
    static_assert(sizeof(result)==sizeof(xyz));
    std::memcpy(result.data(),xyz,sizeof(xyz));
    static unsigned checked=0;
    if(checked==1024||!full_race_test())return true;
    for(unsigned i=0;i<12;++i){
        const float scale=i>=9?1.f/256:1.f/65536;
        const float expected=float(words[i])*(i%3==1?-scale:scale);
        if(std::memcmp(&xyz[i],&expected,4))unavailable("NEON car matrix",i);
    }
    if(++checked==1024)log_line("Car NEON transforms matched %u",checked);
    return true;
#else
    const auto coordinate=[](const u8* source){
        std::int32_t value;
        std::memcpy(&value,source,sizeof(value));
        return float(value);
    };
    for(unsigned column=0;column<4;++column){
        const auto* source=column==3?translation:matrix+12*column;
        const float scale=column==3?1.f/256:1.f/65536;
        result[column]={coordinate(source)*scale,-coordinate(source+4)*scale,coordinate(source+8)*scale};
    }
    return true;
#endif
}

bool read_car_instances(SceneMemory& memory,u32 globals,u32 vehicle,std::vector<CarPartInstance>& result){
    constexpr u32 loaded_scenes=0x80117bc0,visibility_table=0x80117b64;
    constexpr unsigned parts=57,car_types=50;
    if(!memory.mapped_span(vehicle+0x842,1,false)||!memory.mapped_span(vehicle+0x8bc,2,false))return false;
    const unsigned model=memory.ReadU16(vehicle+0x8bc),country=memory.ReadU8(vehicle+0x842)>>7;
    if(model>=car_types)return false;
    const u32 table=memory.ReadU32(loaded_scenes+4*(model+car_types*country));
    const u32 rotation=memory.ReadU32(globals+0xe30),position=memory.ReadU32(globals+0xe34);
    const auto* visible=memory.mapped_span(visibility_table,parts,false);
    if(!table||!rotation||!position||!visible||!memory.mapped_span(table,4*parts,false))return false;
    const auto first=result.size();
    for(unsigned i=0;i<parts;++i){
        if(!visible[i])continue;
        const u32 part=memory.ReadU32(table+4*i);
        if(!part||!memory.mapped_span(part,28,false)){result.resize(first);return false;}
        if(!memory.ReadU16(part+2))continue;
        CarPartInstance instance{part,{},u8(i),visible[i]};
        if(!read_car_transform(memory,rotation+36*i,position+12*i,instance.transform)){
            result.resize(first);
            return false;
        }
        result.push_back(instance);
    }
    return true;
}

}
