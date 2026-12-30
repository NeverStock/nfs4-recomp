#pragma once
#include "scene_scroll.hpp"
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <optional>
#include <type_traits>
#include <vector>

namespace nfs4::graphics {

// Select capabilities at compile time. A window tile supplies clamp bounds
// to a shader. A phased tile stores the current offset in the draw range.
template<bool ShaderScroll,bool ExpandPanels>
struct TrackLayout {
    static constexpr bool shader_scroll=ShaderScroll;
    static constexpr bool expand_panels=ExpandPanels;
    using u16=std::uint16_t;
    using u8=std::uint8_t;
    struct SceneTile {
        unsigned page=0;
        int x=0,y=0,u=0,v=0;
        bool cutout=false,visible=false,graded=false;
        bool panel=false;
    };
    struct WindowTile : SceneTile {
        int width=0,height=0;
    };

    template<class Tile> struct Binding {
        std::array<Tile,2> tiles;
        std::array<int,2> offset{};
        std::array<u16,4> input_uv{},output_uv{};
        int blend=-1;
        bool remap=false,two_sided=false;
        u16 scroll=0;
        u8 phases=1;
    };

    using Tile=std::conditional_t<ShaderScroll,WindowTile,SceneTile>;
    using Material=Binding<Tile>;
};

struct TrackBuildStats {
    unsigned linked,materials,graded,translucent,animations;
};

template<class Image>
bool train_panel(const Image& image){
    // TRN1/2 are terrain. Only expand the small rotated train panels.
    return image.width<=64&&image.height<=64&&image.name[0]=='T'&&image.name[1]=='R'&&
           image.name[2]=='N'&&image.name[3]&&std::strchr("IJKLMNXYZ",image.name[3]);
}

// Load game-linked materials, falling back to the decoded track when no
// mapped pixmap is available. The supplied policies are inline callables.
// No GPU handles, SDK types or platform macros belong in this pass.
template<class Layout,class Source,class Storage,class Memory,class Levels,
         class Resident,class Decode,class Bind,class UV,class Publish>
TrackBuildStats build_track(const Source& input,Storage& storage,Memory& memory,AnimationTable source,
                            const Levels& scene_palette_steps,Resident& data,Decode decode,
                            Bind bind_vram,UV texture_uv,Publish publish){
    using SceneTile=typename Layout::Tile;
    using SceneBinding=typename Layout::Material;
    using u32=std::uint32_t;
    using u16=std::uint16_t;
    using u8=std::uint8_t;
    std::vector<std::optional<SceneTile>> tiles(input.textures.size());
    const auto raw_tile=[&](unsigned shape){
        auto& tile=tiles[shape];
        const auto& image=input.textures[shape];
        if(!tile)tile=storage.textures.add(0,0,image.width,image.height,[&](int x,int y,unsigned){
            return decode(image.texels[y*image.width+x]);
        });
        return *tile;
    };
    for(unsigned i=0;i<input.textures.size();++i){
        const auto& image=input.textures[i];
        // Track PSH coordinates are relative to the track's VRAM upload origin.
        if(image.name[0]=='H'&&image.name[1]=='Z')
            storage.horizon_tiles.push_back({raw_tile(i),256+image.texture_x,image.texture_y,image.width,image.height,image.depth});
    }
    std::array<SceneTile,10> lines;
    for(unsigned i=0;i<lines.size();++i){
        const auto& image=input.line_textures[i];
        lines[i]=storage.textures.add(0,0,image.width,image.height,[&](int x,int y,unsigned){
            return decode(image.texels[y*image.width+x]);
        });
    }
    const u32 linked=memory.ReadU32(0x8013e7b4),pixmaps=memory.ReadU32(0x8011f454);
    const auto animations=source.index(memory);
    std::vector<SceneBinding> materials(input.meshes.materials.size());
    unsigned linked_count=0,translucent_count=0,graded_count=0;
    for(unsigned i=0;i<materials.size();++i){
        auto& binding=materials[i];
        const auto shape=input.meshes.materials[i].shape;
        const auto& material=storage.track.materials[i];
        binding.two_sided=(material.flags&0x10)!=0;
        const auto fallback=[&]{binding.tiles[0]=raw_tile(shape);};
        if(!linked||!pixmaps||!memory.mapped_span(linked+4*i,4,false)){
            fallback();
            continue;
        }
        const u32 pmx=pixmaps+16*memory.ReadU16(linked+4*i+2);
        if(!memory.mapped_span(pmx,16,false)){
            fallback();
            continue;
        }
        unsigned clut=memory.ReadU16(pmx+2);
        const unsigned page=memory.ReadU16(pmx+6)&0x19f;
        std::array<u16,std::tuple_size<Levels>::value> grades{};
        const bool graded=clut==0xffff;
        if(graded){
            const unsigned row=memory.ReadU16(pmx+10);
            const u32 palettes=0x8012236c+32*row;
            if(!memory.mapped_span(palettes,32,false)){
                fallback();
                continue;
            }
            for(unsigned level=0;level<grades.size();++level)
                grades[level]=memory.ReadU16(palettes+2*scene_palette_steps[level]);
            clut=0x8000|row;
        }
        const int blend=(memory.ReadU8(pmx+14)&2)?int((memory.ReadU16(pmx+6)>>5)&3):-1;
        int l=255,t=255,r=0,b=0;
        std::array<u16,4> uv;
        for(unsigned corner=0;corner<4;++corner){
            uv[corner]=memory.ReadU16(pmx+4*corner);
            const int u=uv[corner]&255,v=uv[corner]>>8;
            l=std::min(l,u);r=std::max(r,u);t=std::min(t,v);b=std::max(b,v);
        }
        const auto& image=input.textures[shape];
        if(r-l+1!=image.width||b-t+1!=image.height){
            fallback();
            continue;
        }
        const u16 scroll=input.meshes.materials[i].scroll
            ? nfs4::graphics::bind_scroll(memory,animations,linked+4*i,pmx,uv,t,b,storage.scrolls) : 0;
        const int phases=scroll?storage.scrolls[scroll-1].period:1;
        // Referencing the layout here avoids expanding a second set of
        // vertices on hardware that can animate offsets in the shader.
        const bool panel=Layout::expand_panels&&!scroll&&blend<0&&train_panel(image);
        binding=bind_vram(storage,page,clut,l,t,r,b,blend,graded?&grades:nullptr,-1,panel,phases-1);
        if constexpr(!Layout::shader_scroll)binding.phases=u8(phases);
        binding.scroll=scroll;
        binding.two_sided=(material.flags&0x10)!=0;
        binding.remap=true;
        binding.input_uv=texture_uv(material,image);
        binding.output_uv=uv;
        ++linked_count;
        graded_count+=graded;
        translucent_count+=binding.tiles[1].visible;
    }
    const auto bind=[&](const auto& batch){return materials[batch.material];};
    const auto bind_line=[&](const auto& batch){
        SceneBinding binding;
        binding.tiles[0]=lines[batch.material];
        return binding;
    };
    storage.chunks.reserve(input.meshes.chunks.size());
    storage.objects.reserve(input.meshes.objects.size());
    for(const auto& chunk:input.meshes.chunks){
        auto& ready=storage.chunks.emplace_back();
        publish(chunk.near_terrain,bind,data,ready.near);
        publish(chunk.far_terrain,bind,data,ready.far);
        publish(chunk.scenery,bind,data,ready.scenery);
        publish(chunk.lines,bind_line,data,ready.lines);
    }
    for(const auto& object:input.meshes.objects)publish(object,bind,data,storage.objects.emplace_back());
    return {linked_count,unsigned(materials.size()),graded_count,translucent_count,unsigned(animations.size())};
}

} // namespace nfs4::graphics
