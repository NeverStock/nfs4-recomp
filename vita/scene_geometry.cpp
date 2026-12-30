#include "scene_geometry.hpp"
#include <algorithm>
#include <utility>

namespace nfs4vita::scene_geometry {
namespace {

constexpr size_t group_header=16;
constexpr size_t track_vertex_bytes=8;
constexpr size_t quad_bytes=6;
constexpr unsigned persistent_chunk=UINT32_MAX;

template<typename T> T read(const u8* address){
    T value;
    std::memcpy(&value,address,sizeof(value));
    return value;
}

struct Bytes {
    const u8* data=nullptr;
    size_t size=0;

    Bytes sub(size_t offset,size_t length) const {
        return offset<=size&&length<=size-offset?Bytes{data+offset,length}:Bytes{};
    }
    explicit operator bool() const {return data!=nullptr;}
};

struct Group {
    u32 type=0,count=0;
    Bytes body;
};

bool next_group(Bytes& remaining,Group& group){
    if(remaining.size<group_header)return false;
    const auto* data=remaining.data;
    const size_t length=read<u32>(data+4);
    if(length<group_header||length>remaining.size)return false;
    group={read<u32>(data),read<u32>(data+12),remaining.sub(group_header,length-group_header)};
    remaining=remaining.sub(length,remaining.size-length);
    return true;
}

// A chunk, terrain group and persistent group each have unique named children.
// The root has one repeated child type, its numbered chunks.
bool children(Group container,std::array<Group,64>& out){
    auto remaining=container.body;
    for(u32 i=0;i<container.count;++i){
        Group group;
        if(!next_group(remaining,group)||group.type>=out.size()||out[group.type].body)return false;
        out[group.type]=group;
    }
    return remaining.size==0;
}

std::array<std::int16_t,3> vector16(const u8* data){
    return {read<std::int16_t>(data),read<std::int16_t>(data+2),read<std::int16_t>(data+4)};
}

Position position32(const u8* data){
    return {read<std::int32_t>(data),read<std::int32_t>(data+4),read<std::int32_t>(data+8)};
}

std::array<std::int16_t,4> rotation(const u8* data){
    return {read<std::int16_t>(data),read<std::int16_t>(data+2),
            read<std::int16_t>(data+4),read<std::int16_t>(data+6)};
}

bool read_vertices(Bytes bytes,size_t count,size_t lights,std::vector<TrackVertex>& dest){
    if(count>256||count*track_vertex_bytes>bytes.size)return false;
    dest.reserve(count);
    for(size_t i=0;i<count;++i){
        const auto* record=bytes.data+i*track_vertex_bytes;
        const auto index=read<u16>(record+6);
        if(index>=lights)return false;
        dest.push_back({vector16(record),index});
    }
    return true;
}

bool add_quad(std::vector<Quad>& dest,size_t vertices,size_t materials,
              u16 material,unsigned a,unsigned b,unsigned c,unsigned d){
    if(material>=materials||std::max({a,b,c,d})>=vertices)return false;
    dest.push_back({{u8(a),u8(b),u8(c),u8(d)},material});
    return true;
}

bool read_quads(Bytes bytes,size_t count,size_t vertices,size_t materials,std::vector<Quad>& dest){
    if(count*quad_bytes>bytes.size)return false;
    dest.reserve(count);
    for(size_t i=0;i<count;++i){
        const auto* record=bytes.data+i*quad_bytes;
        // The first edge is stored in reverse order relative to the emitted face.
        if(!add_quad(dest,vertices,materials,read<u16>(record),record[3],record[2],record[4],record[5]))
            return false;
    }
    return true;
}

bool read_strips(Group source,size_t vertices,size_t materials,std::vector<Quad>& dest){
    auto remaining=source.body;
    for(u32 i=0;i<source.count;++i){
        if(remaining.size<4)return false;
        const auto* record=remaining.data;
        const unsigned top=record[0],bottom=record[1],count=record[2],size=record[3];
        if(size!=4+2*count||size>remaining.size)return false;
        for(unsigned j=0;j<count;++j){
            if(!add_quad(dest,vertices,materials,read<u16>(record+4+2*j),
                         top+j,top+j+1,bottom+j,bottom+j+1))return false;
        }
        remaining=remaining.sub(size,remaining.size-size);
    }
    // Serialized groups are padded to four bytes.
    return remaining.size<4;
}

bool read_terrain(Group container,TrackChunk& chunk,size_t materials,size_t lights){
    std::array<Group,64> groups{};
    if(!children(container,groups)||groups[27].body.size!=24)return false;
    const auto* counts=groups[27].body.data;
    const auto vertex_count=read<u16>(counts+10);
    if(!read_vertices(groups[24].body,vertex_count,lights,chunk.vertices))return false;
    const auto scenery_count=groups[39].body.size/track_vertex_bytes;
    if(!read_vertices(groups[39].body,scenery_count,lights,chunk.scenery_vertices))return false;
    const unsigned offsets[]={12,14,20,22};
    auto records=groups[25].body;
    for(unsigned i=0;i<chunk.quads.size();++i){
        const auto count=read<u16>(counts+offsets[i]);
        if(!read_quads(records,count,vertex_count,materials,chunk.quads[i]))return false;
        records=records.sub(count*quad_bytes,records.size-count*quad_bytes);
    }
    // Some files contain trailing exporter data in 0x19, outside the four live partitions.
    return read_strips(groups[26],vertex_count,materials,chunk.strips)&&
           read_strips(groups[37],vertex_count,materials,chunk.low_strips)&&
           read_quads(groups[40].body,read<u16>(counts+16),scenery_count,materials,chunk.scenery)&&
           read_quads(groups[41].body,read<u16>(counts+18),scenery_count,materials,chunk.scenery_instances);
}

bool read_objects(Group source,TrackGeometry& track){
    auto remaining=source.body;
    for(u32 i=0;i<source.count;++i){
        if(remaining.size<4)return false;
        const auto* record=remaining.data;
        const unsigned vertices=record[2],faces=record[3];
        const size_t vertex_bytes=vertices*track_vertex_bytes,face_bytes=faces*quad_bytes;
        const size_t length=(4+vertex_bytes+face_bytes+3)&~size_t(3);
        if(length>remaining.size)return false;
        ObjectMesh mesh{};
        mesh.id=read<std::int16_t>(record);
        if(!read_vertices(remaining.sub(4,vertex_bytes),vertices,track.colours.size(),mesh.vertices)||
           !read_quads(remaining.sub(4+vertex_bytes,face_bytes),faces,vertices,track.materials.size(),mesh.quads))return false;
        mesh.radius=mesh_radius(mesh.vertices);
        track.objects.push_back(std::move(mesh));
        remaining=remaining.sub(length,remaining.size-length);
    }
    return remaining.size==0;
}

bool read_instances(Group source,unsigned chunk,bool midground,TrackGeometry& track){
    auto remaining=source.body;
    for(u32 i=0;i<source.count;++i){
        if(remaining.size<8)return false;
        const auto* record=remaining.data;
        const unsigned length=read<u16>(record);
        if(length<8||length>remaining.size)return false;
        remaining=remaining.sub(length,remaining.size-length);
        ObjectInstance instance{};
        instance.type=record[2];
        if(!instance.type)continue;
        instance.chunk=chunk;
        instance.record_offset=unsigned(record-source.body.data);
        instance.midground=midground;
        instance.mesh=read<u16>(record+6);
        instance.trigger=record[3];instance.depth_bias=record[4];instance.flags=record[5];
        if(instance.mesh>=track.objects.size())return false;
        switch(instance.type){
        case 1:
            if(length!=20)return false;
            instance.position=position32(record+8);
            break;
        case 2:
        case 5:
        case 9:
            if(length!=(instance.type==9?28u:36u))return false;
            instance.position=position32(record+8);
            instance.rotation=rotation(record+20);
            if(instance.type!=9){
                instance.scale=vector16(record+28);
                instance.simulation_index=record[34];instance.break_group=record[35];
            }
            break;
        case 3:
        case 7:
        case 8:{
            const unsigned header=instance.type==8?16:12;
            if(length<header)return false;
            const auto count=read<u16>(record+8);
            if(length!=header+20u*count||count<2)return false;
            instance.frame_interval=read<u16>(record+10);
            if(instance.type==8){instance.simulation_index=record[12];instance.break_group=record[13];}
            instance.frames.reserve(count);
            for(unsigned j=0;j<count;++j){
                const auto* key=record+header+20*j;
                instance.frames.push_back({position32(key),rotation(key+12)});
            }
            break;
        }
        default:return false;
        }
        track.instances.push_back(std::move(instance));
    }
    return remaining.size<4;
}

}

bool decode_track(const u8* data,size_t bytes,TrackGeometry& result){
    if(!data||bytes<group_header)return false;
    Bytes file{data,bytes};
    Group root;
    if(!next_group(file,root)||root.type!=30||file.size)return false;
    auto remaining=root.body;
    std::vector<Group> chunks;
    Group origins,colours,persistent;
    for(u32 i=0;i<root.count;++i){
        Group group;
        if(!next_group(remaining,group))return false;
        switch(group.type){
        case 29:chunks.push_back(group);break;
        case 32:origins=group;break;
        case 33:persistent=group;break;
        case 35:colours=group;break;
        }
    }
    if(remaining.size||chunks.empty()||chunks.size()>1023||origins.body.size!=12*chunks.size()||
       !colours.body.size||colours.body.size%4||!persistent.body)return false;

    TrackGeometry track;
    for(size_t i=0;i<colours.body.size;i+=4)track.colours.push_back(read<u32>(colours.body.data+i));
    std::array<Group,64> groups{};
    if(!children(persistent,groups)||!groups[2].body)return false;
    auto table=groups[2].body;
    if(table.size%10>=4)return false;
    for(size_t i=0;i+10<=table.size;i+=10){
        const auto* row=table.data+i;
        track.materials.push_back({read<u16>(row),row[2],row[3],{row[4],row[5],row[6]},row[7],row[8]});
    }
    const auto slices=groups[15].body;
    if(!slices.size||slices.size%32)return false;
    track.slices.reserve(slices.size/32);
    for(size_t i=0;i<slices.size;i+=32){
        const auto* record=slices.data+i;
        if(record[28]>=chunks.size())return false;
        track.slices.push_back({position32(record),record[28],
            {int8_t(record[18]),int8_t(record[19]),int8_t(record[20])}});
    }
    if(!read_objects(groups[8],track)||
       !read_instances(groups[7],persistent_chunk,false,track)||
       !read_instances(groups[36],persistent_chunk,true,track))return false;

    track.chunks.resize(chunks.size());
    for(unsigned n=0;n<chunks.size();++n){
        groups={};
        if(!children(chunks[n],groups)||!groups[23].body||groups[28].body.size<48)return false;
        auto& chunk=track.chunks[n];
        chunk.origin=position32(origins.body.data+12*n);
        chunk.first_slice=read<u16>(groups[28].body.data+10);
        if(chunk.first_slice>=track.slices.size()||track.slices[chunk.first_slice].chunk!=n)return false;
        for(unsigned j=0;j<chunk.bounds.size();++j){
            const auto* bounds=groups[28].body.data+16+4*j;
            chunk.bounds[j]={read<std::int16_t>(bounds),read<std::int16_t>(bounds+2)};
        }
        const auto visible=groups[4];
        if(visible.count>36||2*visible.count>visible.body.size)return false;
        chunk.visibility.reserve(visible.count);
        for(unsigned k=0;k<visible.count;++k){
            const auto entry=read<u16>(visible.body.data+2*k);
            if((entry&1023)>=chunks.size())return false;
            chunk.visibility.push_back(entry);
        }
        if(!read_terrain(groups[23],chunk,track.materials.size(),track.colours.size())||
           !read_instances(groups[3],n,false,track)||
           !read_instances(groups[21],n,false,track))return false;
        chunk.radius=std::max(mesh_radius(chunk.vertices),mesh_radius(chunk.scenery_vertices));
        const auto& lines=groups[9];
        if(4ull*lines.count>lines.body.size)return false;
        chunk.lines.reserve(lines.count);
        for(unsigned i=0;i<lines.count;++i){
            const auto* record=lines.body.data+4*i;
            const unsigned slice=chunk.first_slice+record[1];
            if(record[0]>=chunk.vertices.size()||slice>=track.slices.size()||
               track.slices[slice].chunk!=n||(record[2]>=10&&record[2]!=255))return false;
            chunk.lines.push_back({record[0],record[1],record[2]});
        }
    }
    result=std::move(track);
    return true;
}

bool read_car_part(SceneMemory& memory,u32 model,CarPart& result){
    const auto* header=memory.mapped_span(model,28,false);
    if(!header)return false;
    const unsigned vertices=read<u16>(header),faces=read<u16>(header+2);
    if(vertices>256||(!vertices&&faces)||faces>4096)return false;
    const auto vertex_address=read<u32>(header+16);
    const auto normal_address=read<u32>(header+20);
    const auto face_address=read<u32>(header+24);
    const auto* points=vertices&&vertex_address?memory.mapped_span(vertex_address,6*vertices,false):nullptr;
    const auto* normals=vertices&&normal_address?memory.mapped_span(normal_address,6*vertices,false):nullptr;
    const auto* polygons=faces&&face_address?memory.mapped_span(face_address,12*faces,false):nullptr;
    if((vertices&&!points)||(faces&&!polygons)||(vertices&&normal_address&&!normals))return false;
    CarPart part;
    part.translation=position32(header+4);
    part.vertices.reserve(vertices);
    if(normals)part.normals.reserve(vertices);
    for(unsigned i=0;i<vertices;++i){
        part.vertices.push_back(vector16(points+6*i));
        if(normals)part.normals.push_back(vector16(normals+6*i));
    }
    part.faces.reserve(faces);
    for(unsigned i=0;i<faces;++i){
        const auto* face=polygons+12*i;
        if(std::max({face[3],face[4],face[5]})>=vertices)return false;
        part.faces.push_back({{face[3],face[4],face[5]},
                              {read<u16>(face+6),read<u16>(face+8),read<u16>(face+10)},
                              read<u16>(face),face[2]});
    }
    result=std::move(part);
    return true;
}

bool decode_textures(const u8* data,size_t bytes,std::vector<TextureImage>& result){
    if(!data||bytes<16||std::memcmp(data,"SHPP",4)||std::memcmp(data+12,"GIMX",4)||
       read<u32>(data+4)!=bytes)return false;
    const unsigned count=read<u32>(data+8);
    if(count>(bytes-16)/8)return false;
    const Bytes file{data,bytes};
    const size_t directory_end=16+8*count;
    std::vector<TextureImage> images;
    images.reserve(count);
    for(unsigned i=0;i<count;++i){
        const auto* entry=data+16+8*i;
        auto offset=read<u32>(entry+4);
        if(offset<directory_end||offset>bytes-16)return false;
        const auto* block=data+offset;
        const unsigned format=block[0];
        if(format<0x40||format>0x42)return false;
        const unsigned bits=4u<<(format&3);
        TextureImage image{};
        std::memcpy(image.name.data(),entry,4);
        image.width=read<u16>(block+4);
        image.height=read<u16>(block+6);
        image.centre_x=read<std::int16_t>(block+8);
        image.centre_y=read<std::int16_t>(block+10);
        const auto layout=read<u32>(block+12);
        image.texture_x=u16(layout&0xfff);
        image.texture_y=u16((layout>>16)&0xfff);
        image.depth=u8(format&3);
        image.rotated=bool(layout&0x8000);
        image.transposed=bool(layout&0x4000);
        if(!image.width||image.width>1024||!image.height||image.height>512)return false;
        const size_t stride=(size_t(image.width)*bits+15)/16*2;
        const size_t pixels_size=stride*image.height;
        const auto texels=file.sub(offset+16,pixels_size);
        unsigned next=read<u32>(block)>>8;
        if(!texels||(next&&(next<16+pixels_size||next>bytes-offset)))return false;
        const u8* palette=nullptr;
        if(bits<16){
            if(!next||offset+next>bytes-16)return false;
            const auto* pal=data+offset+next;
            const size_t palette_bytes=2u<<bits;
            if((pal[0]&0xf7)!=0x23||!file.sub(offset+next+16,palette_bytes))return false;
            const unsigned pal_next=read<u32>(pal)>>8;
            if(pal_next&&pal_next<16+palette_bytes)return false;
            palette=pal+16;
        }
        while(next){
            if(next<16||next>bytes-offset||offset+next>bytes-16)return false;
            offset+=next;
            const auto* next_block=data+offset;
            if(next_block[0]==0x6b){
                image.blend=(read<u16>(next_block+4)>>5)&3;
                if(image.blend==3)image.blend=2;
            }
            next=read<u32>(next_block)>>8;
        }
        image.texels.resize(size_t(image.width)*image.height);
        for(unsigned y=0;y<image.height;++y){
            const auto* row=texels.data+y*stride;
            auto* output=image.texels.data()+y*image.width;
            if(bits==16)std::memcpy(output,row,2*image.width);
            else for(unsigned x=0;x<image.width;++x){
                const unsigned index=bits==8?row[x]:(row[x/2]>>(4*(x&1)))&15;
                output[x]=read<u16>(palette+2*index);
            }
        }
        images.push_back(std::move(image));
    }
    result=std::move(images);
    return true;
}

bool read_track_view(SceneMemory& memory,u32 address,u32 context,TrackView& result){
    const auto* view=memory.mapped_span(address,0x68,false);
    const auto* visibility=memory.mapped_span(context+0x88,16,false);
    if(!view||!context||!visibility)return false;
    TrackView camera{position32(view+8),{},read<u32>(visibility),
                     read<u32>(visibility+0xc),read<u32>(visibility+4),read<u32>(visibility+8)};
    for(unsigned column=0;column<3;++column){
        auto& axis=camera.axes[column];
        axis=position32(view+0x44+12*column);
        // Camera Y grows upwards in the simulation and downwards on screen.
        if(axis[1]==INT32_MIN)return false;
        axis[1]=-axis[1];
    }
    result=camera;
    return true;
}

}
