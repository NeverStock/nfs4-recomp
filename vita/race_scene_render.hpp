#pragma once
#include "atlas_layout.hpp"
#include "../shared/graphics/scene_atlas.hpp"
#include "../shared/graphics/track_builder.hpp"
#include "disc.hpp"
#include "platform.hpp"
#include "race_scene.hpp"
#include "../shared/graphics/wheel_depth.hpp"
#include "../shared/graphics/scene_scroll.hpp"
#include "../shared/graphics/mesh_batches.hpp"
#include "../shared/graphics/scene_passes.hpp"
#ifndef NFS4_DESKTOP_MESH
#include "resident_lighting.hpp"
#endif
#include "raster.hpp"
#include "texture_decode.hpp"
#ifdef __SWITCH__
#include "../switch/car_glass.hpp"
#endif
#include <algorithm>
#include <cmath>
#include <map>
#include <cstring>
#include <memory>
#include <optional>
#include <tuple>
#include <type_traits>

namespace nfs4vita {
using nfs4::graphics::SceneScroll;
#if defined(NFS4_DIRECT_DRAWS) && defined(NFS4_PROJECTED_PRECISION) && !defined(NFS4_DESKTOP_MESH)
bool start_frame_job(void (*)());
void start_car_surfaces(void (*)());
void finish_car_surfaces();
#endif

// Race meshes, materials and draw order are identical across graphics APIs.
// The backend owns GPU resources and submits the prepared indexed ranges.
template<class Backend>
class RaceSceneRenderer {
    static constexpr int atlas_size=AtlasLayout::size;
    using SceneMemory=scene_geometry::SceneMemory;
#ifdef NFS4_DESKTOP_MESH
    static constexpr std::array<unsigned,16> scene_palette_steps{0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15};
#else
    static constexpr auto scene_palette_steps=depth_palette::levels;
#endif

#ifdef NFS4_DESKTOP_MESH
    using Layout=nfs4::graphics::TrackLayout<true,true>;
#else
    using Layout=nfs4::graphics::TrackLayout<false,true>;
#endif
    using SceneTile=typename Layout::Tile;
    using SceneBinding=typename Layout::Material;
    using SceneBatch=nfs4::graphics::SceneBatch;
    using SceneBuffers=typename Backend::Buffers;
    using Texture=typename Backend::Texture;

    struct SceneModel {
        SceneBuffers buffers;
        std::vector<SceneBatch> draws;
#ifdef NFS4_DIRECT_DRAWS
        struct Normal {std::array<int16_t,3> xyz;bool glass;};
        std::vector<Normal> normals;
        unsigned reflection_first=0,reflection_index=0,reflection_count=0;
        bool has_plate=false,arch_shade=false;
#endif
    };

    struct VramSample {
        unsigned page,clut;
        int pass,blend;
        const std::array<u16,scene_palette_steps.size()>* grades;
        int window=-1;
        unsigned palette(unsigned grade) const{return grades?(*grades)[grade]:clut;}
        u32 operator()(int u,int v,unsigned grade) const{
            // The second environment map repeats a 128 x 64 window. Apply
            // it to texels after interpolation, not to the vertices of a
            // face straddling a wrap. See the game setup at 800C0710.
            if(window>=0){
                u=(u&127)|(window&128);
                v=(v&63)|((window>>8)&192);
            }
            return texture_colour(sample_page(page,palette(grade),u,v),pass,blend);
        }
    };

    struct SceneCodec {
        static void invalid_region(){unavailable("native scene atlas region");}
        template<class Sample>
        static bool same_palette(const Sample& sample,unsigned a,unsigned b){
            if constexpr(std::is_same_v<Sample,VramSample>)return sample.palette(a)==sample.palette(b);
            return false;
        }
        template<class Sample>
        static bool decode(const Sample& sample,int x,int y,int w,int h,unsigned grade,
                           u32* pixels,bool& cutout,bool& visible){
#ifndef NFS4_DESKTOP_MESH
            if constexpr(std::is_same_v<Sample,VramSample>){
#ifdef __SWITCH__
                if(sample.window>=0&&!x&&!y&&w==256&&h==256){
                    decode_reflection_window(vram,sample.page,sample.palette(grade),sample.window,
                                             sample.pass,sample.blend,pixels,cutout,visible);
                    return true;
                }
#endif
                return sample.window<0&&decode_scene_tile(vram,sample.page,sample.palette(grade),x,y,w,h,
                                                    sample.pass,sample.blend,pixels,cutout,visible);
            }
#endif
            return false;
        }
        static void finish(u32* pixels,int w,int h,bool cutout,bool visible,u32* panel){
#if !defined(NFS4_DESKTOP_MESH) && !defined(__SWITCH__)
            if(cutout&&visible)filter_scene_cutout(pixels,w,h);
#endif
            if(panel)expand_panel(pixels,w,h,panel);
#if defined(__SWITCH__) || defined(NFS4_DESKTOP_MESH)
            // Bilinear filtering must weight RGB by coverage. A transparent
            // texel has no unique neighbour colour, especially at corners.
#ifdef NFS4_DESKTOP_MESH
            // The desktop decoder already emits covered non-panel pixels.
            if(!panel)return;
#endif
            if(cutout&&visible){
                auto* image=panel?panel:pixels;
                const int count=panel?(2*w+1)*(2*h+1):(w+2)*(h+2);
                for(int i=0;i<count;++i){
                    const u32 p=image[i],a=p>>24;
                    if(a==255||!p)continue;
                    u32 covered=a<<24;
                    for(int shift=0;shift<24;shift+=8)
                        covered|=((((p>>shift)&255)*a+127)/255)<<shift;
                    image[i]=covered;
                }
            }
#endif
        }
        static void extent(SceneTile& tile,int w,int h){
#ifdef NFS4_DESKTOP_MESH
            tile.width=w;
            tile.height=h;
#endif
        }
    };
#ifdef NFS4_DESKTOP_MESH
    static constexpr unsigned grade_columns=4;
#else
    static constexpr unsigned grade_columns=0;
#endif
    using RaceSceneTextures=nfs4::graphics::SceneAtlas<Backend,SceneCodec,SceneTile,
                                                      scene_palette_steps.size(),grade_columns,AtlasLayout>;

    struct RaceSceneStorage {
        using Chunk=nfs4::graphics::ChunkBatches;
        struct HorizonTile {SceneTile tile;int x,y,w,h,depth;};
        std::string track_name;
        scene_geometry::TrackGeometry track;
        std::vector<Chunk> chunks;
        std::vector<std::vector<SceneBatch>> objects;
        RaceSceneTextures textures;
        std::vector<HorizonTile> horizon_tiles;
        SceneBuffers terrain;
#ifdef NFS4_DIRECT_DRAWS
        using Skin=std::vector<std::pair<u16,u32>>;
        using CarKey=std::tuple<u32,u32,std::array<u8,4>,bool,u32,Skin>;
        using Models=std::map<CarKey,SceneModel>;
        Models cars;
#if defined(__SWITCH__) || defined(NFS4_DIRECT_GXM)
        bool grid_prepared=false;
#endif
        CarKey car_lookup; // Reuse overlay storage between part lookups. Only cache misses copy it.
        struct ModelMaterials {
            std::vector<u16> ids;
            const typename Models::value_type* recent=nullptr;
        };
        std::map<u32,ModelMaterials> material_ids;
        // Node addresses survive insertions. Entries expire with the track
        // and never hold pointers into a transient car snapshot.
        struct MaterialSlot {u32 model=0;ModelMaterials* materials=nullptr;};
        std::array<MaterialSlot,256> material_slots{};
#else
        std::map<std::tuple<u32,u32,std::array<u8,4>>,SceneModel> cars;
#endif
        nfs4::graphics::TileCache<SceneTile> vram_tiles;
        std::vector<SceneScroll> scrolls;
        unsigned frames=0;
    };
    std::unique_ptr<RaceSceneStorage> scene_storage;
    std::string rejected_scene_track;
    static SceneBinding scene_vram_binding(RaceSceneStorage& storage,unsigned page,unsigned clut,
                                    int l,int t,int r,int b,int blend,
                                    const std::array<u16,scene_palette_steps.size()>* grades=nullptr,int window=-1,bool panel=false,
                                    int repeat_rows=0){
        SceneBinding binding;
        binding.blend=blend;
        for(int i=0;i<(blend<0?1:2);++i){
            const int pass=blend<0?0:1+i;
            const int mode=i?blend:-1;
            binding.tiles[i]=storage.vram_tiles.get(page,clut,l,t,r,b,pass,mode,grades!=nullptr,window,panel,repeat_rows,[&]{
                const VramSample sample{page,clut,pass,mode,grades,window};
                return storage.textures.add(l,t,r-l+1,b-t+1,sample,grades!=nullptr,panel,repeat_rows);
            });
        }
        return binding;
    }

    template<class Bind>
    static void publish_scene_mesh(const scene_geometry::IndexedMesh& source,Bind bind,
                            scene_geometry::ResidentMeshData& data,std::vector<SceneBatch>& batches_out){
        const auto previous=batches_out.size();
        nfs4::graphics::publish_mesh<atlas_size>(source,bind,data,batches_out,
#ifdef NFS4_DESKTOP_MESH
            [](mesh::Vertex& vertex,const SceneTile& tile,u16 scroll){
                vertex.left=u16(tile.x);
                vertex.top=u16(tile.y);
                vertex.right=u16(tile.x+tile.width-1);
                vertex.bottom=u16(tile.y+tile.height-1);
                // Low word indexes the light table, high word the live UV offset.
                vertex.color=u16(vertex.color)|(u32(scroll)<<16);
            }
#else
            [](mesh::Vertex&,const SceneTile&,u16){}
#endif
        );
        for(auto i=previous;i<batches_out.size();++i){
            auto& batch=batches_out[i];
            batch.bounds.build(data.vertices,batch.first_vertex,batch.vertex_count);
        }
    }

    static const SceneModel* prepare_scene_car(RaceSceneStorage& storage,SceneMemory& m,const RaceSceneCar& part,
                                                const RaceSceneFrame& frame){
#ifdef NFS4_DIRECT_DRAWS
        // Overlays (damage, lights) are per material. Only selected variants
        // participate in the cache key, never the changing light or camera.
        auto& key=storage.car_lookup;
        auto& [model_id,materials,plate,reversed,shift,skin]=key;
        model_id=part.part.model;materials=part.materials;plate=part.plate_offsets;
        reversed=part.reversed;shift=part.shift;skin.clear();
        auto& slot=storage.material_slots[((model_id>>3)^(model_id>>11))&255u];
        if(!slot.materials||slot.model!=model_id){
            auto [ids,first]=storage.material_ids.try_emplace(model_id);
            if(first){
                scene_geometry::CarPart source;
                if(!scene_geometry::read_car_part(m,model_id,source)){
                    storage.material_ids.erase(ids);
                    return nullptr;
                }
                auto& list=ids->second.ids;
                list.reserve(source.faces.size());
                for(const auto& f:source.faces)list.push_back(f.material);
                std::sort(list.begin(),list.end());
                list.erase(std::unique(list.begin(),list.end()),list.end());
            }
            slot={model_id,&ids->second};
        }
        auto& metadata=*slot.materials;
        const auto& variants=frame.variants_for(part);
        for(u16 id:metadata.ids)if(variants[id]){
            const u32 address=part.overlay+12*id;
            if(!m.mapped_span(address,12,false))return nullptr;
            skin.emplace_back(id,variants[id]);
            for(unsigned n=0;n<3;++n)skin.emplace_back(id,m.ReadU32(address+4*n));
        }
        // std::map nodes stay at fixed addresses. Only a failed, unpublished
        // upload can be erased. Revalidate the entire key, including damage.
        const auto* recent=metadata.recent;
        if(recent&&recent->first==key)return &recent->second;
#else
        (void)frame;
        const auto key=std::make_tuple(part.part.model,part.materials,part.plate_offsets);
#endif
        auto found=storage.cars.find(key);
        if(found==storage.cars.end()){
            scene_geometry::CarPart model;
            if(!scene_geometry::read_car_part(m,part.part.model,model))return nullptr;
#ifdef NFS4_DIRECT_DRAWS
            // The inner liner shares edges with the painted side on some
            // models. Recess the liner in model space, including when viewed
            // from an end of the car. Leave the outer silhouette untouched.
            if(part.part.slot==3&&!model.faces.empty()&&std::all_of(model.faces.begin(),model.faces.end(),
                 [](const auto& f){return SurfaceRules::LinerMaterial(f.material);})){
                for(auto& v:model.vertices)v[0]=SurfaceRules::LinerX(v[0]);
            }
            if(part.reversed)for(auto& f:model.faces){
                std::swap(f.vertices[1],f.vertices[2]);
                std::swap(f.uv[1],f.uv[2]);
            }
#endif
            const auto mesh=scene_geometry::build_car_mesh(model);
            scene_geometry::ResidentMeshData resident;
            auto [entry,inserted]=storage.cars.try_emplace(key);
            auto& car=entry->second;
#if defined(NFS4_DIRECT_DRAWS) && !defined(NFS4_DESKTOP_MESH)
            car.arch_shade=!model.faces.empty()&&std::all_of(model.faces.begin(),model.faces.end(),
                [slot=part.part.slot](const auto& f){return SurfaceRules::ArchShade(slot,f.material,f.flags);});
#endif
            bool valid=true;
            publish_scene_mesh(mesh,[&](const scene_geometry::MeshBatch& batch){
                u32 pmx=part.materials+16*batch.material;
                std::array<int,2> offset{};
#ifdef NFS4_DIRECT_DRAWS
                const unsigned mask=car_material_variant(variants[batch.material],batch.flags);
                const bool skin_shift=SurfaceRules::UseSkin(part.shift!=0,batch.flags);
                if(mask){
                    u32 change=part.overlay+SurfaceRules::OverlayOffset(batch.material,mask);
                    pmx+=16*int16_t(m.ReadU16(change));
                    offset={m.ReadU8(change+2),m.ReadU8(change+3)};
                }else if(skin_shift)offset={int(part.shift&255),int((part.shift>>8)&255)};
#endif
                if(!m.mapped_span(pmx,16,false)){
                    valid=false;
                    return SceneBinding{};
                }
                const unsigned page=m.ReadU16(pmx+6)&0x1ff,clut=m.ReadU16(pmx+2);
                const auto flags=m.ReadU16(pmx+14);
                const unsigned plate=(flags&2)?2:0;
#ifdef NFS4_DIRECT_DRAWS
                const bool use_plate=SurfaceRules::UsePlate(mask,skin_shift,flags);
                if(use_plate)car.has_plate=true;
#else
                const bool use_plate=SurfaceRules::UsePlate(0,false,flags);
#endif
                const std::array<int,2> shift=use_plate?
                    std::array<int,2>{part.plate_offsets[plate],part.plate_offsets[plate+1]}:offset;
                int l=255,t=255,r=0,b=0;
                for(unsigned i=0;i<batch.vertex_count;++i){
                    const auto& point=mesh.vertices[batch.first_vertex+i];
                    const int u=(int(point.u)+shift[0])&255,v=(int(point.v)+shift[1])&255;
                    l=std::min(l,u);r=std::max(r,u);t=std::min(t,v);b=std::max(b,v);
                }
                int blend=(batch.flags&1)?int((page>>5)&3):-1;
#ifdef __SWITCH__
                // Classify only resident car materials, after skin and plate
                // offsets. Track tiles and environment maps keep their fades.
                blend=nfs4switch::car_blend(blend,l,t,r,b,[&](int x,int y){
                    return sample_page(page,clut,x,y);
                });
#endif
                auto binding=scene_vram_binding(storage,page,clut,l,t,r,b,blend);
                binding.offset=shift;
                return binding;
            },resident,car.draws);
#ifdef NFS4_DIRECT_DRAWS
            if(!model.normals.empty()){
                // Store each normal once per tint class. Both maps share the
                // same GPU vertex positions and index range.
                if(resident.indices.size()%2)resident.indices.push_back(0);
                car.reflection_index=unsigned(resident.indices.size());
                car.reflection_first=unsigned(resident.vertices.size());
                std::array<u16,512> remap{};
                for(const auto& face:model.faces)for(auto id:face.vertices){
                    const bool glass=(face.flags&4)!=0;
                    auto& slot=remap[id+256*glass];
                    if(!slot){
                        const auto& xyz=model.vertices[id];
                        resident.vertices.push_back({float(xyz[0]),float(xyz[1]),float(xyz[2]),1,0,0,0xffffffff});
                        car.normals.push_back({model.normals[id],glass});
                        slot=u16(car.normals.size());
                    }
                    resident.indices.push_back(slot-1);
                }
                car.reflection_count=unsigned(resident.indices.size())-car.reflection_index;
            }
#endif
            if(!valid||!car.buffers.upload(resident)){
                storage.cars.erase(entry);
                return nullptr;
            }
#if defined(NFS4_DIRECT_GXM) && defined(NFS4_DIRECT_DRAWS)
            if(nfs4::graphics::wheel_depth::is_wheel(part.part.slot))
                car.buffers.retain_wheel(resident);
#endif
            found=entry;
        }
#ifdef NFS4_DIRECT_DRAWS
        metadata.recent=&*found;
#endif
        return &found->second;
    }

#ifdef NFS4_DIRECT_DRAWS
    static u32 modulate(u32 c){return SceneLighting::modulate_light(c);}
    using Surface=std::remove_pointer_t<decltype(Backend::surface(0))>;
    static void fill_surface(const SceneModel& model,const RaceSceneCar& car,unsigned index,
                             const SceneTile& tile,Surface* uv,const SceneTile* other=nullptr,Surface* second=nullptr){
        const auto& map=car.maps[index];
        const u32 colors[]={modulate(car.reflection_tint[0]),modulate(car.reflection_tint[1])};
        for(unsigned i=0;i<model.normals.size();++i){
                const auto& n=model.normals[i];
                const auto transform=[&](unsigned row){
                    const auto* r=car.rotation.data()+row*3;
                    const auto& a=n.xyz;
                    return car.translation[row]+((r[0]*a[0]+r[1]*a[1]+r[2]*a[2])>>12);
                };
                // Keep the entire scrolling mesh in one continuous copy of
                // the 128 x 64 window. Wrapping each corner to a byte before
                // interpolation stretches a triangle when the scroll rolls over.
                const int u=index?SurfaceRules::SecondaryU(map.uv,n.xyz[1]):
                    SurfaceRules::PrimaryU(64+(map.uv&255),map.uv&128,transform(0));
                const int v=index?SurfaceRules::SecondaryV(map.uv>>8,car.scroll,n.xyz[2]):
                    SurfaceRules::PrimaryV(map.uv>>8,std::abs(transform(2)));
                uv[i]={(tile.x+u+.5f)/atlas_size,(tile.y+v+.5f)/atlas_size,colors[n.glass]};
                // Both coverage passes use exactly the same projected normal.
                // Apply each atlas origin separately before rounding to float.
                if(second)second[i]={(other->x+u+.5f)/atlas_size,(other->y+v+.5f)/atlas_size,colors[n.glass]};
        }
    }
    static bool draw_reflection(const RaceSceneStorage& storage,const SceneModel& model,
                    const RaceSceneCar& car,const scene_geometry::ClipBasis& basis,unsigned index,
                    const SceneBinding& binding,Surface* const* prepared){
        bool any=false;
        for(unsigned pass=0;pass<2;++pass){
            const auto& tile=binding.tiles[pass];
            if(!tile.visible)continue;
            const unsigned count=unsigned(model.normals.size());
            auto* uv=prepared[pass];
            if(!uv){
                uv=Backend::surface(count);
                fill_surface(model,car,index,tile,uv);
            }
            Backend::draw(storage.textures.texture(tile.page,0),model.buffers,model.reflection_first,count,
                          model.reflection_index,model.reflection_count,false,true,pass?binding.blend:0,
                          basis,false,true,0xffffffff,uv,&car.arch_clip);
            any=true;
        }
        return any;
    }
#endif
    nfs4::graphics::ScenePasses<SceneBuffers> passes;
public:
    struct HorizonMaterial {
        Texture texture{};
        int x=0,y=0,w=0,h=0;
        bool opaque=false;
        unsigned page=0;
    };

    HorizonMaterial horizon_material(unsigned page,int l,int t,int r,int b) const{
        if(!scene_storage)return {};
        const int depth=int((page>>7)&3);
        const int origin_x=64*int(page&15),origin_y=(page&16)?256:0;
        for(const auto& image:scene_storage->horizon_tiles){
            if(image.depth!=depth)continue;
            const int u=(image.x-origin_x)*(4>>depth),v=image.y-origin_y;
            if(l<u||t<v||r>=u+image.w||b>=v+image.h)continue;
            const auto& tile=image.tile;
            return {scene_storage->textures.texture(tile.page,0),
                    tile.x+l-u-1,tile.y+t-v-1,r-l+3,b-t+3,!tile.cutout,tile.page};
        }
        return {};
    }

    const std::vector<SceneScroll>& scrolls()const{return scene_storage->scrolls;}

#if defined(__SWITCH__) || (defined(NFS4_DIRECT_GXM) && defined(NFS4_DIRECT_DRAWS))
    void prepare_grid(SceneMemory& m,u32 gp){
        // Sim_StartUp has populated the grid before the first frame. The
        // title camera often shows no cars yet. Prepare only unmodified
        // parts, using the same cache keys as the live car renderer.
        if(!scene_storage||scene_storage->grid_prepared||!m.mapped_span(gp+0xe48,1,false))return;
        const auto count=m.ReadU32(0x8013dae8);
        const auto materials=m.ReadU32(0x8013ea04);
        if(!count||count>16||!materials)return;
        // A full high-detail grid crosses multiple atlas boundaries.
        // Stopping at a page boundary can leave half a body and several
        // whole cars for the first camera cut. The grid and part tables
        // already bound this work. Use the regular atlas allocator.
        const bool alternate=m.ReadU8(gp+0xe48)!=0;
        const RaceSceneFrame base{};
        unsigned checked=0,prepared=0;
        for(unsigned i=0;i<count;++i){
            const auto car=m.ReadU32(0x80110ca0+4*i);
            // +0x8c2 is camera visibility, usually -1 on the starting grid.
            // The loaded model and its material references are already valid.
            if(!car||!m.mapped_span(car,0x8d0,false))continue;
            const unsigned model=m.ReadU16(car+0x8bc),country=m.ReadU8(car+0x842)>>7;
            if(model>=50)continue;
            const auto table=m.ReadU32(0x80117bc0+4*(model+50*country));
            if(!table||!m.mapped_span(table,57*4,false))continue;
            RaceSceneCar part{};
            const auto offset=m.ReadU32(car+0x844);
            if(offset>(~0u-materials)/16)continue;
            part.materials=materials+16*offset;
            if(!m.mapped_span(part.materials,16,false))continue;
            part.plate_offsets={m.ReadU8(car+0x8cc),m.ReadU8(car+0x8ce),
                                m.ReadU8(car+0x8cd),m.ReadU8(car+0x8cf)};
            const auto skin=0x10000u|m.ReadU8(car+0x8c8)|(m.ReadU8(car+0x8ca)<<8);
            const unsigned before=checked;
            std::array<u32,57> ids{};
            for(unsigned n=0;n<ids.size();++n)ids[n]=m.ReadU32(table+4*n);
            for(unsigned n=0;n<ids.size();++n){
                const auto id=ids[n];
                // Aliased parts can use different arch rules depending
                // on the slot. Preserve the original first-use order.
                if(!id||std::count(ids.begin(),ids.end(),id)!=1||
                   !m.mapped_span(id,28,false)||!m.ReadU16(id+2))continue;
                const auto rules=model>=28?0x22:m.ReadU8(0x80117899+6*n)&(alternate?0xff:0xfe);
                part.shift=car_has_skin_shift(rules)?skin:0;
                part.part={id,{},u8(n),0};
                if(prepare_scene_car(*scene_storage,m,part,base))++checked;
            }
            if(checked!=before)++prepared;
        }
        scene_storage->grid_prepared=checked!=0;
#ifdef __SWITCH__
        log_line("Switch grid %u cars, %u parts, %u resident models, %u atlas pages, warmed %u",
#else
        log_line("Vita grid %u cars, %u parts, %u resident models, %u atlas pages, warmed %u",
#endif
                 count,checked,unsigned(scene_storage->cars.size()),scene_storage->textures.page_count(),prepared);
    }
#endif

#ifdef __SWITCH__
    void prepare_maps(SceneMemory& m,u32 gp,u32 base,u32 end){
        // The environment loader advances its output by one 16-byte PMX
        // per successful read. Only warm maps referenced by this track's
        // lighting tables. Leave special overrides on the lazy path.
        if(!scene_storage||!m.mapped_span(gp+0x129c,16,false)||end<=base||
           end-base>16*32||(end-base)%16||!m.mapped_span(base,end-base,false))return;
        unsigned warmed=0;
        for(unsigned layer=0;layer<2;++layer){
            const auto table=m.ReadU32(gp+0x129c+4*layer);
            const auto count=m.ReadU32(gp+0x12a4+4*layer);
            if(!table||!count||count>4096||!m.mapped_span(table,count*6,false))continue;
            unsigned seen=0;
            auto warm=[&](int id){
                if(layer&&id<0)id=-id;
                if(id<=0||id>20||(seen&(1u<<id)))return;
                seen|=1u<<id;
                const auto index=unsigned(id>10?id-11:id-1);
                if(index>=(end-base)/16)return;
                const u32 map=base+index*16;
                if(!m.ReadU32(map))return;
                const auto page=m.ReadU16(map+6)&0x19f;
                const int window=layer?(m.ReadU16(map)&0xc080):-1;
                scene_vram_binding(*scene_storage,page,m.ReadU16(map+2),0,0,255,255,
                                   !layer||id>10?1:2,nullptr,window);
                ++warmed;
            };
            for(unsigned i=0;i<count;++i){
                warm(int16_t(m.ReadU16(table+i*6+2)));
                warm(int8_t(m.ReadU8(table+i*6+5)));
            }
        }
        log_line("Switch environment maps prepared %u, atlas pages %u",warmed,
                 scene_storage->textures.page_count());
    }
#endif

#if defined(__vita__) && defined(NFS4_INDEPENDENT_SIM)
    // The resident mesh and its name are immutable until scene retirement.
    const scene_geometry::TrackGeometry* resident_track(const std::string& name)const{
        if(!scene_storage||scene_storage->track_name!=name||name==rejected_scene_track)return nullptr;
        return &scene_storage->track;
    }
#endif
    template<class ReadTrack>
    const scene_geometry::TrackGeometry* load(const std::string& name,SceneMemory& memory,ReadTrack read_track,nfs4::graphics::AnimationTable source){
        if(name==rejected_scene_track)return nullptr;
        if(scene_storage&&scene_storage->track_name==name)return &scene_storage->track;
        scene_geometry::TrackScene input;
        if(!read_track(name.c_str(),input)){
            rejected_scene_track=name;
            log_line("Native race scene rejected %s",name.c_str());
            return nullptr;
        }
        auto loaded=std::make_unique<RaceSceneStorage>();
        loaded->track_name=name;
        loaded->track=std::move(input.track);
        scene_geometry::ResidentMeshData data;
        const auto stats=nfs4::graphics::build_track<Layout>(input,*loaded,memory,source,scene_palette_steps,data,
            [](auto pixel){return texture_colour(pixel,0,-1);},scene_vram_binding,
            [](const auto& material,const auto& image){return scene_geometry::track_texture_uv(material,image);},
            [](const auto& mesh,auto bind,auto& resident,auto& batches){
                publish_scene_mesh(mesh,bind,resident,batches);
            });
        const auto vertices=unsigned(data.vertices.size()),indices=unsigned(data.indices.size());
#if !defined(NFS4_DESKTOP_MESH) && !defined(__SWITCH__)
        loaded->terrain.cache_lighting(data);
#if defined(NFS4_DIRECT_GXM) && defined(NFS4_INDEPENDENT_SIM)
        if(mesh::daylight_available())
            loaded->terrain.daylight.bake(memory,data.vertices,loaded->terrain.palette_count);
#endif
#endif
        if(!loaded->terrain.upload(data)){
            rejected_scene_track=name;
            log_line("Native race scene allocation failed for %s",name.c_str());
            return nullptr;
        }
        if(scene_storage)Backend::retire();
        scene_storage=std::move(loaded);
        log_line("Native race scene loaded %s: %u vertices, %u indices, %u atlas pages",
                 name.c_str(),vertices,indices,
                 unsigned(scene_storage->textures.page_count()));
        log_line("Native race track materials: %u/%u game-linked, %u depth palettes, %u with translucent texels",
                 stats.linked,stats.materials,stats.graded,stats.translucent);
        if(stats.animations)log_line("Native scrolling materials: %u/%u linked",
            unsigned(scene_storage->scrolls.size()),stats.animations);
        return &scene_storage->track;
    }

#ifndef NFS4_DESKTOP_MESH
    const scene_geometry::TrackGeometry* load(const std::string& name,SceneMemory& memory){
        nfs4::graphics::AnimationTable source{};
        if(game_cpu)source={memory.ReadU32(game_cpu->GP+0xf94),memory.ReadU32(game_cpu->GP+0xf90)};
        return game_disc?load(name,memory,[](const char* path,scene_geometry::TrackScene& result){
            return scene_geometry::load_track_scene(*game_disc,path,result);
        },source):nullptr;
    }
#endif

#ifdef NFS4_SCENE_JOBS
private:
    using WorldPlan=nfs4::graphics::WorldPlan;
    std::array<WorldPlan,64> plans;
    struct WorldJob {
        const RaceSceneWorld* world;
        const RaceSceneStorage* resident;
        WorldPlan* plan;
    };
    static inline WorldJob job;
    static void encode_world(){
        auto& p=*job.plan;
        p.encode(*job.world,*job.resident,p.width,p.height);
    }
public:
    bool plan_world(const RaceSceneWorld& world){
        if(!scene_storage||unsigned(world.view)>=plans.size())return false;
        auto& plan=plans[world.view];
        if(plan.width<=0||plan.height<=0)return false;
        job={&world,scene_storage.get(),&plan};
        return start_frame_job(encode_world);
    }
#endif
#ifdef NFS4_INDEPENDENT_SIM
private:
    struct ViewData {
        typename Backend::LightPreview light;
        std::vector<const SceneModel*> parts;
        std::vector<SceneBinding> maps;
        std::vector<u8> rows;
        bool valid=false,preview_matches=false;
    };
    std::array<std::unique_ptr<ViewData>,64> published;
public:
    // Resolve each game-memory dependency before the next simulation step.
    // The model map has stable nodes. A change of track requires retirement.
    bool freeze(Memory& m,const RaceSceneFrame& frame){
        if(!scene_storage||unsigned(frame.view)>=published.size())return false;
        auto& dest=published[frame.view];
        if(!dest)dest=std::make_unique<ViewData>();
        auto& view=*dest;
        view.valid=false;
        auto& loaded=*scene_storage;
        const unsigned count=frame.palette_count(loaded.terrain.palette_count);
        TrackLighting live{};
        live.setup(m,frame.view_address,frame.lens,frame.fog.data());
        if(!view.light.capture(m,live,count))return false;
#ifdef NFS4_DIRECT_GXM
        view.preview_matches=Backend::preview_pending&&Backend::preview.matches(m,live);
#endif
        view.rows.clear();
        for(auto window:loaded.scrolls){
            window.update(m);
            view.rows.push_back(window.row);
        }
        view.parts.clear();
        view.maps.clear();
        // Each car's environment maps share its atlas. Allocate them before
        // the next model, retaining the original texel positions and rounding.
        uint64_t prior[2]={~uint64_t(0),~uint64_t(0)};
        for(const auto& car:frame.cars){
            if(car.part.visibility>=0x11)continue;
            const auto* part=prepare_scene_car(loaded,m,car,frame);
            if(!part)return false;
            view.parts.push_back(part);
            if(part->reflection_count)for(unsigned i=0;i<2;++i){
                const auto& map=car.maps[i];
                const int window=i?(map.uv&0xc080):-1;
                const uint64_t key=uint64_t(u32(window))<<32|u32(map.page)<<16|map.clut;
                if((map.uv||map.clut)&&key!=prior[i]){
                    view.maps.push_back(scene_vram_binding(loaded,map.page&0x19f,map.clut,0,0,255,255,
                                                               (map.page>>5)&3,nullptr,window));
                    prior[i]=key;
                }
            }
        }
        view.valid=true;
        return true;
    }
#endif
    template<class Begin>
    void draw(SceneMemory& m,const RaceSceneFrame& frame,int width,int height,unsigned scene,
              size_t effects,Begin begin,unsigned material_triangles=0){
        auto& loaded=*scene_storage;
#ifdef __SWITCH__
        if(!loaded.frames&&!loaded.grid_prepared&&game_cpu)prepare_grid(m,game_cpu->GP);
        const auto saved_models=loaded.cars.size();
#endif
#ifndef NFS4_DESKTOP_MESH
#ifdef NFS4_INDEPENDENT_SIM
        ViewData* view=unsigned(frame.view)<published.size()?published[frame.view].get():nullptr;
        if(view&&!view->valid)view=nullptr;
        Backend::sealed_light=view?&view->light:nullptr;
        Backend::sealed_match=view&&view->preview_matches;
        if(view){
            view->valid=false;
            Backend::memory=nullptr;
            Backend::lighting=view->light.settings;
            for(unsigned i=0;i<view->rows.size();++i)loaded.scrolls[i].row=view->rows[i];
        }else
#endif
        {
            Backend::memory=&m;
            Backend::lighting.setup(m,frame.view_address,frame.lens,frame.fog.data());
            for(auto& window:loaded.scrolls)window.update(m);
        }
        if(!loaded.scrolls.empty()&&loaded.frames%120==0)
            log_line("Native scrolling materials %u, row %u of %u",unsigned(loaded.scrolls.size()),
                     loaded.scrolls[0].row,loaded.scrolls[0].period);
#endif
        struct CarDraw {
            const SceneModel* model;
            const RaceSceneCar* car;
#ifdef NFS4_DIRECT_DRAWS
            SceneBinding maps[2]{};
            Surface* surfaces[2][2]{};
            scene_geometry::ClipBasis basis{};
#endif
        };
        static std::vector<CarDraw> car_draws;
        car_draws.clear();
#ifdef NFS4_DIRECT_DRAWS
        // Parts of a car normally use the same two environment maps.
        // The cache lives for one view only. Preserve blend bits in the key.
        struct LastMap {unsigned page,clut;SceneBinding binding;int window=-1;};
        LastMap reflection[2]{{~0u,~0u,{}},{~0u,~0u,{}}};
#endif
        const auto prepare_cars=[&]{
#ifdef NFS4_INDEPENDENT_SIM
            unsigned map_index=0;
#endif
            for(const auto& car:frame.cars){
                if(car.part.visibility>=0x11)continue; // The glow billboards are not part of the car shell.
                if(const auto* geometry=
#ifdef NFS4_INDEPENDENT_SIM
                    view?view->parts[car_draws.size()]:
#endif
                    prepare_scene_car(loaded,m,car,frame)){
                    car_draws.push_back({geometry,&car});
#ifdef NFS4_DIRECT_DRAWS
                    for(unsigned i=0;i<2;++i){
                        const auto& map=car.maps[i];
                        if((map.uv||map.clut)&&geometry->reflection_count){
                            auto& cached=reflection[i];
                            const int window=i?(map.uv&0xc080):-1;
                            if(cached.page!=map.page||cached.clut!=map.clut||cached.window!=window){
                                cached.window=window;
                                cached.page=map.page;cached.clut=map.clut;
                                cached.binding=
#ifdef NFS4_INDEPENDENT_SIM
                                    view?view->maps[map_index++]:
#endif
                                    scene_vram_binding(loaded,map.page&0x19f,map.clut,0,0,255,255,(map.page>>5)&3,nullptr,window);
                            }
                            car_draws.back().maps[i]=cached.binding;
                        }
                    }
                }else unavailable("resident car geometry",car.part.model);
#else
                }
#endif
            }
        };
        auto projection=frame.projection(width,height);
#ifndef NFS4_DIRECT_GXM
        prepare_cars();
        begin();
#endif
        unsigned car_triangles=material_triangles;
#ifdef NFS4_DIRECT_GXM
        Backend::begin_terrain(loaded.terrain);
#endif
        const auto emit=[&](const SceneBuffers& buffers,const SceneBatch& batch,
                            const scene_geometry::ClipBasis& basis,bool write,bool palette,u32 color,
                            const std::array<float,4>* clip){
            if(batch.bounds.outside(basis)){
#ifdef NFS4_DIRECT_GXM
                Backend::skip_batch();
#endif
                return;
            }
            Backend::template submit_batch<Backend>(loaded,buffers,batch,basis,write,palette,color,clip);
        };
#ifdef NFS4_SCENE_JOBS
        if(unsigned(frame.view)>=plans.size())unavailable("World plan view",frame.view);
        auto& plan=plans[frame.view];
        if(!frame.generation||frame.generation!=plan.generation||width!=plan.width||height!=plan.height)
            plan.encode(frame,loaded,width,height);
        const auto counts=passes.consume(plan,loaded.terrain,Backend::instance,emit);
#else
        const auto counts=nfs4::graphics::prepare_world(frame,loaded,projection,
            [&](const auto& basis,const auto& pose,bool depth,const auto& batches){
                Backend::instance=pose;
                return passes.submit(loaded.terrain,batches,basis,pose,depth,depth,emit);
            });
#endif
#ifdef NFS4_DIRECT_GXM
        // All opaque terrain references are stable. The worker reads only
        // resident light vertices and the immutable view while car buffers,
        // reflection bindings and the background are prepared on the CPU.
        Backend::launch_terrain();
        prepare_cars();
        begin();
#endif
#if defined(NFS4_DIRECT_DRAWS) && defined(NFS4_PROJECTED_PRECISION) && !defined(NFS4_DESKTOP_MESH)
        // Reserve one contiguous stream on the render thread. The list worker
        // uses only frozen camera data and writes UVs while opaque draws run.
        // GLES keeps a single scratch vector, so allocate exactly once per view.
        size_t samples=0;
        for(const auto& draw:car_draws)if(draw.model->reflection_count)
            for(const auto& map:draw.maps)for(const auto& tile:map.tiles)
                if(tile.visible)samples+=draw.model->normals.size();
        const bool parallel=samples>=128&&samples<=65535;
        if(parallel){
            auto* next=Backend::surface(unsigned(samples));
            for(auto& draw:car_draws)if(draw.model->reflection_count)
                for(unsigned i=0;i<2;++i)for(unsigned pass=0;pass<2;++pass)
                    if(draw.maps[i].tiles[pass].visible){
                        draw.surfaces[i][pass]=next;
                        next+=draw.model->normals.size();
                    }
            start_car_surfaces([]{
                for(const auto& draw:car_draws)for(unsigned i=0;i<2;++i){
                    const auto& tiles=draw.maps[i].tiles;
                    const auto& dst=draw.surfaces[i];
                    if(dst[0])fill_surface(*draw.model,*draw.car,i,tiles[0],dst[0],&tiles[1],dst[1]);
                    else if(dst[1])fill_surface(*draw.model,*draw.car,i,tiles[1],dst[1]);
                }
            });
        }
#endif
#ifdef NFS4_DIRECT_GXM
        Backend::finish_terrain();
#endif
        // Car model coordinates and translations are both four times the scale of
        // track vertices. A corresponding near plane preserves a common depth.
        projection.near_plane*=4;
        projection.far_plane*=4;
        const auto car_basis=[&](const RaceSceneCar& car,const SceneModel& model){
            auto basis=scene_geometry::clip_basis(car.part.transform,projection);
#ifdef NFS4_DIRECT_DRAWS
            // Contacts have already been resolved on the simulation side.
            // Only the comparison depth changes for the disc and its shade.
            const bool wheel=nfs4::graphics::wheel_depth::is_wheel(car.part.slot);
            const float offset=(wheel||model.arch_shade||car.depth_offset<0)?car.depth_offset:
                model.has_plate?24.f:car.part.slot==5?0.f:car.depth_offset*.125f;
            const float factor=2.f*projection.near_plane/std::max(projection.near_plane,basis[15]-offset);
            basis[14]-=factor*offset;
            if(wheel)for(unsigned i=0;i<3;++i)basis[4*i+2]-=factor*car.depth_gradient[i];
#endif
            return basis;
        };
        unsigned reflected=0;
        for(auto& car:car_draws){
            const auto basis=car_basis(*car.car,*car.model);
            u32 tint=0xffffffff;
#ifdef NFS4_DIRECT_DRAWS
            if(car.model->reflection_count)car.basis=basis;
            tint=modulate(car.car->tint);
#ifndef NFS4_DESKTOP_MESH
            // A full material subtraction clips the dark spokes to black.
            if(car.model->arch_shade)tint=(tint&0xff000000u)|((tint&0xfefefeu)>>1);
#endif
#endif
            car_triangles+=passes.submit(car.model->buffers,car.model->draws,basis,Backend::instance,true,false,emit,.25f,tint
#ifdef NFS4_DIRECT_DRAWS
                ,&car.car->arch_clip
#endif
                );
        }
#ifdef NFS4_DIRECT_DRAWS
#if defined(NFS4_PROJECTED_PRECISION) && !defined(NFS4_DESKTOP_MESH)
        if(parallel)finish_car_surfaces();
#endif
        for(const auto& car:car_draws){
            if(!car.model->reflection_count)continue;
            for(unsigned i=0;i<2;++i)if(draw_reflection(loaded,*car.model,*car.car,car.basis,i,car.maps[i],car.surfaces[i]))++reflected;
        }
#endif
        passes.flush(Backend::instance,emit);
#ifdef __SWITCH__
        if(loaded.cars.size()>saved_models&&loaded.frames<2100)
            log_line("Switch cache scene %u new %u models %u pages %u",scene,
                     unsigned(loaded.cars.size()-saved_models),unsigned(loaded.cars.size()),loaded.textures.page_count());
#endif
        if(++loaded.frames==1||loaded.frames%120==0)
            log_line("Native race scene frame %u: %u ground, %u objects, %u car triangles, %u part poses, %u effects, %u reflection layers",
                     scene,counts.ground,counts.objects,car_triangles,unsigned(car_draws.size()),unsigned(effects),reflected);
        if(loaded.frames==1&&!frame.distant_chunks.empty())
            log_line("Extended track view: %u local, %u distant sections",
                     unsigned(frame.chunks.size()),unsigned(frame.distant_chunks.size()));
    }

#if defined(__vita__) && defined(NFS4_DIRECT_GXM) && defined(NFS4_DIRECT_DRAWS)
    void preview_lighting(Memory& m,const RaceSceneFrame& frame){
        if(!scene_storage||!Backend::can_preview())return;
        const auto& loaded=*scene_storage;
        auto& work=Backend::preview;
        const unsigned count=frame.palette_count(loaded.terrain.palette_count);
        if(!work.begin(m,frame,count))return;
#ifdef NFS4_INDEPENDENT_SIM
        if(loaded.terrain.daylight.matches(work))return;
#endif
        const auto append=[&](const auto& batches,const auto& transform,int light,
                              const scene_geometry::Position& origin,const RaceSceneFrame::ObjectAxes* axes=nullptr){
            for(const auto& b:batches){
                if(b.blend>=0)continue;
                // A scrolling tile may change between collection and submission.
                // Use the current row as a guess and require an exact match later.
                unsigned start=b.first_vertex;
                if(b.window)start+=loaded.scrolls[b.window-1].row*b.vertex_count;
                work.ranges.push_back({loaded.terrain.light_vertices.data()+start,b.vertex_count,light,
                                      {transform[0][2],transform[1][2],transform[2][2],transform[3][2]}});
                if(work.settings.night){
                    auto& r=work.ranges.back();
                    r.origin=origin;
                    if(axes){r.transformed=true;r.axes=*axes;}
                }
                work.total+=b.vertex_count;
            }
        };
        using nfs4::graphics::BatchList;
        nfs4::graphics::visit_world(frame,loaded,[&](const auto& transform,const auto& pose,
                    const BatchList& primary,const BatchList* scenery,const BatchList* lines){
            append(primary,transform,pose.light,pose.origin,pose.axes);
            if(scenery)append(*scenery,transform,pose.light,pose.origin);
            if(lines)append(*lines,transform,pose.light,pose.origin);
        });
        Backend::launch_preview();
    }
#endif
    bool loaded() const{return bool(scene_storage);}

    void reset(){
#ifdef NFS4_SCENE_JOBS
        for(auto& plan:plans)plan={};
#endif
        if(scene_storage)Backend::retire();
        scene_storage.reset();
        rejected_scene_track.clear();
    }
};

}
