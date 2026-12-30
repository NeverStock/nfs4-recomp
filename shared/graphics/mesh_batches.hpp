#pragma once
#include <algorithm>
#include <cstdint>
#include <map>
#include <set>
#include <tuple>
#include <vector>

namespace nfs4::graphics {

// Duplicate solid faces with different indices double the additive share
// of a distance palette. Compare complete corners within one material on
// upload. Winding, UV seams, lighting and intentional blends must survive.
template<class Mesh,class Batch,class Indices>
void append_solid_indices(const Mesh& source,const Batch& batch,unsigned first,Indices& out){
    const auto corner=[&](unsigned index){
        const auto& v=source.vertices[batch.first_vertex+source.indices[index]];
        return std::tie(v.x,v.y,v.z,v.w,v.u,v.v,v.color);
    };
    const auto less=[&](unsigned a,unsigned b){
        for(unsigned k=0;k<3;++k){
            const auto x=corner(a+k),y=corner(b+k);
            if(x!=y)return x<y;
        }
        return false;
    };
    std::set<unsigned,decltype(less)> faces(less);
    for(unsigned j=0;j<batch.index_count;j+=3){
        const auto offset=batch.first_index+j;
        if(!faces.insert(offset).second)continue;
        for(unsigned k=0;k<3;++k)out.push_back(std::uint16_t(first+source.indices[offset+k]));
    }
}

// Batch ordering, index alignment and atlas UVs must agree across targets.
// Pack adds backend-only vertex attributes, without a virtual call or copy.
template<unsigned atlas_size,class Mesh,class Bind,class Resident,class Batches,class Pack>
void publish_mesh(const Mesh& source,Bind bind,Resident& data,Batches& batches_out,Pack pack){
    using Vertex=typename decltype(source.vertices)::value_type;
    // Geometry uses a common atlas and depth convention. Merge solid groups
    // by atlas page so a chunk or a car part rarely needs several draw calls.
    struct Group {
        std::vector<Vertex> vertices;
        std::vector<std::uint16_t> indices;
        unsigned phases=1;
    };
    std::map<std::tuple<int,bool,bool,bool,unsigned,std::uint16_t>,Group> groups;
    for(const auto& batch:source.batches){
        const auto binding=bind(batch);
        for(unsigned i=0;i<binding.tiles.size();++i){
            const auto& tile=binding.tiles[i];
            if(!tile.visible)continue;
            // The desktop shader handles offsets within one batch. On
            // Vita only moving surfaces need a separate vertex range.
            const std::uint16_t window=binding.phases>1?binding.scroll:0;
            auto& group=groups[{i?binding.blend:-1,tile.cutout,binding.two_sided,tile.graded,tile.page,window}];
            group.phases=binding.phases;
            const unsigned first=unsigned(group.vertices.size());
            for(unsigned v=0;v<batch.vertex_count;++v){
                auto vertex=source.vertices[batch.first_vertex+v];
                int u=int(vertex.u)+binding.offset[0],t=int(vertex.v)+binding.offset[1];
                if(binding.remap){
                    const std::uint16_t uv=std::uint16_t(u|(t<<8));
                    const auto corner=std::find(binding.input_uv.begin(),binding.input_uv.end(),uv);
                    if(corner!=binding.input_uv.end()){
                        const std::uint16_t mapped=binding.output_uv[corner-binding.input_uv.begin()];
                        u=mapped&255;t=mapped>>8;
                    }
                }
                const int step=tile.panel?2:1;
                vertex.u=(tile.x+step*((u&255)-tile.u)+.5f)/atlas_size;
                vertex.v=(tile.y+step*((t&255)-tile.v)+.5f)/atlas_size;
                pack(vertex,tile,binding.scroll);
                group.vertices.push_back(vertex);
            }
            if(tile.graded&&!tile.cutout&&binding.blend<0&&batch.index_count>=6&&batch.index_count%3==0)
                append_solid_indices(source,batch,first,group.indices);
            else for(unsigned j=0;j<batch.index_count;++j)
                group.indices.push_back(std::uint16_t(first+source.indices[batch.first_index+j]));
        }
    }
    for(auto& [key,group]:groups){
        const auto [blend,cutout,two_sided,graded,page,window]=key;
        if(data.indices.size()%2)data.indices.push_back(0);
        batches_out.push_back({page,unsigned(data.vertices.size()),unsigned(group.vertices.size()),
                               unsigned(data.indices.size()),unsigned(group.indices.size()),cutout,two_sided,graded,blend,window});
        data.vertices.insert(data.vertices.end(),group.vertices.begin(),group.vertices.end());
        // Reuse indices and texels. Never overwrite a buffer sampled
        // by an earlier submission.
        for(unsigned row=1;row<group.phases;++row)for(auto point:group.vertices){
            point.v+=float(row)/atlas_size;
            data.vertices.push_back(point);
        }
        data.indices.insert(data.indices.end(),group.indices.begin(),group.indices.end());
    }
}
}
