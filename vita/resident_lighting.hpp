#pragma once
#include "race_scene.hpp"
#include "light_snapshot.hpp"
#include "depth_palette.hpp"
#include "../shared/graphics/scene_passes.hpp"

namespace nfs4vita {

struct SceneLighting {
    using Instance=nfs4::graphics::SceneInstance;
    static inline Instance instance{};

    // The resident backend selects a prebuilt scroll phase and samples its
    // own set of palette pages. These resources do not enter the draw list.
    template<class Driver,class Storage,class Buffers>
    static void submit_batch(const Storage& storage,const Buffers& buffers,
                             const nfs4::graphics::SceneBatch& batch,const scene_geometry::ClipBasis& basis,
                             bool write,bool palette,u32 color,const std::array<float,4>* clip){
        unsigned first=batch.first_vertex;
        if(batch.window)first+=storage.scrolls[batch.window-1].row*batch.vertex_count;
        depth_palette::Pages<typename Driver::Texture> pages{};
        if(batch.graded&&palette&&lighting.scale!=0.f){
            for(unsigned i=0;i<pages.size();++i)
                pages[i]=storage.textures.texture(batch.page,i);
        }
        Driver::draw(storage.textures.texture(batch.page,0),buffers,
                     first,batch.vertex_count,batch.first_index,batch.index_count,
                     batch.two_sided,batch.cutout,batch.blend,basis,write,
                     &buffers!=&storage.terrain,color,nullptr,clip,pages);
    }

    static inline TrackLighting lighting;
    static inline Memory* memory=nullptr;

    // The GPU buffer lives in uncached memory. Keep only the attributes
    // needed for CPU lighting in cacheable memory, without duplicating UVs.
    struct LightVertex { float x,y,z; u32 color; };
    struct LightingSource {
        std::vector<LightVertex> light_vertices;
        unsigned palette_count=0;
        void cache_lighting(const scene_geometry::ResidentMeshData& data){
            light_vertices.reserve(data.vertices.size());
            for(const auto& v:data.vertices){
                light_vertices.push_back({v.x,v.y,v.z,v.color});
                palette_count=std::max(palette_count,unsigned(u16(v.color))+1);
            }
        }
    };
    struct LocalLamp {
        bool enabled;
        using Axis=std::array<float,3>;
        Axis base,right,forward;
        LocalLamp(const TrackLighting::Lamp& lamp,const TrackLighting::Position& origin)
            :enabled(lamp.enabled){
            if(!enabled)return;
            for(unsigned i=0;i<3;++i){
                // Keep the signed 64-bit difference before conversion. Taking
                // the difference of two floats moves the headlight pattern.
                base[i]=float(int64_t(origin[i])-lamp.position[i])/1024;
                right[i]=float(lamp.right[i]);
                forward[i]=float(lamp.forward[i]);
            }
        }
        int project(const Axis& axis,const TrackLighting::Position&,const mesh::Vertex& v)const{
            const float x=base[0]+v.x,y=base[1]+v.y,z=base[2]+v.z;
            const float value=(axis[0]*x+axis[1]*y+axis[2]*z)/65536.f;
            const int whole=int(value);
            return whole-int(float(whole)>value);
        }
    };

#ifdef NFS4_DIRECT_DRAWS
    static constexpr u32 unlit_car=0xff808080;
#else
    static constexpr u32 unlit_car=0xffffffff;
#endif
    static u32 modulate_light(u32 rgb){
        // Keep all eight bits through interpolation. The fragment program
        // applies the 128-neutral multiplier to RGB only, before blending.
        return 0xff000000u|rgb;
    }

    // Before the cars are processed only the resident vertices are immutable.
    // Copy the live palette and the four coefficients affecting camera Z.
    // No RAM, view pointers or SDL state are accessed by this worker.
    struct LightPreview {
        struct Range {
            const LightVertex* vertices;
            unsigned count;
            int override_light;
            std::array<float,4> depth;
            scene_geometry::Position origin{};
            RaceSceneFrame::ObjectAxes axes{};
            bool transformed=false;
            bool same_pose(const Instance& pose)const{
                return origin==pose.origin&&transformed==bool(pose.axes)&&(!transformed||axes==*pose.axes);
            }
            bool matches(const LightVertex* src,unsigned n,int light,const scene_geometry::ClipBasis& b)const{
                return vertices==src&&count==n&&override_light==light&&
                       depth[0]==b[3]&&depth[1]==b[7]&&depth[2]==b[11]&&depth[3]==b[15];
            }
        };
        TrackLighting settings{};
        LampTables lamps;
        std::vector<u32> palette;
        u8 ReadU8(u32 offset)const{return lamps.ReadU8(offset);}
        u32 ReadU32(u32 address)const{return palette[(address-settings.colors)/4];}
        std::vector<Range> ranges;
        unsigned total=0;
        bool begin(Memory& m,const RaceSceneFrame& frame,unsigned count){
            TrackLighting view{};
            view.setup(m,frame.view_address,frame.lens,frame.fog.data());
            return capture(m,view,count);
        }
        bool capture(Memory& m,const TrackLighting& view,unsigned count){
            ranges.clear();
            total=0;
            settings=view;
            if(!count||count>65536||!settings.colors)return false;
            if(settings.night){
                if(!lamps.capture(m,settings,count))return false;
                // Remapping can introduce any byte-sized palette index.
                count=std::max(count,256u);
            }
            auto* src=m.mapped_span(settings.colors,4*count,false);
            if(!src)return false;
            palette.resize(count);
            std::memcpy(palette.data(),src,4*count);
            return true;
        }
        bool matches(Memory& m,const TrackLighting& live)const{
            if(live.night!=settings.night||live.lens!=settings.lens||live.colors!=settings.colors||
               std::memcmp(live.fog,settings.fog,sizeof(settings.fog)))return false;
            const unsigned bytes=4*unsigned(palette.size());
            const auto* src=m.mapped_span(live.colors,bytes,false);
            return src&&!std::memcmp(src,palette.data(),bytes)&&(!live.night||lamps.matches(m,live));
        }
        void run(u32* dst)const{
            for(const auto& range:ranges){
                if(settings.night){
                    LocalLamp player(settings.player,range.origin),cop(settings.cop,range.origin);
                    for(unsigned i=0;i<range.count;++i){
                        const auto& v=range.vertices[i];
                        const mesh::Vertex point{v.x,v.y,v.z,1.f,0.f,0.f,v.color};
                        const u32 rgb=settings.sample_with_lamps(*this,range.origin,point,range.override_light,0.f,
                                                    range.transformed?&range.axes:nullptr,player,cop);
                        *dst++=modulate_light(rgb);
                    }
                    continue;
                }
                const auto& z=range.depth;
                for(unsigned i=0;i<range.count;++i){
                    const auto& v=range.vertices[i];
                    const float depth=z[0]*v.x+z[1]*v.y+z[2]*v.z+z[3];
                    const unsigned index=range.override_light<0?unsigned(u16(v.color)):unsigned(range.override_light);
                    *dst++=modulate_light(settings.daylight(palette[index],depth));
                }
            }
        }
    };

#ifdef NFS4_INDEPENDENT_SIM
    static inline const LightPreview* sealed_light=nullptr;
    static inline bool sealed_match=false;
#endif
    template<class Iterator>
    static void shade(Iterator vertices,unsigned count,const scene_geometry::ClipBasis& basis,u32* colors,
                      const Instance& source=instance){
        const auto& light=lighting;
        const auto shade_batch=[&](const auto& player,const auto& cop,bool night){
            for(unsigned i=0;i<count;++i){
                const auto& p=vertices[i];
                const mesh::Vertex v{p.x,p.y,p.z,1.f,0.f,0.f,p.color};
                const float z=night?0.f:basis[3]*v.x+basis[7]*v.y+basis[11]*v.z+basis[15];
                const auto rgb=
#ifdef NFS4_INDEPENDENT_SIM
                    sealed_light?light.sample_with_lamps(*sealed_light,source.origin,v,source.light,z,source.axes,player,cop):
#endif
                    light.sample_with_lamps(*memory,source.origin,v,source.light,z,source.axes,player,cop);
                colors[i]=modulate_light(rgb);
            }
        };
        if(light.night){
            const LocalLamp player(light.player,source.origin),cop(light.cop,source.origin);
            shade_batch(player,cop,true);
        }else shade_batch(light.player,light.cop,false);
    }
};

} // namespace nfs4vita
