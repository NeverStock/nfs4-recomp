#pragma once
#include <array>
#include <cstdint>
#include <algorithm>
#include <cmath>
#include "race_options.hpp"

namespace nfs4::graphics {

// The game changes the palette range, the headlight pattern and even the light
// remap tables between views. Sample them while the current camera is active.
struct TrackLighting {
    using u32=std::uint32_t;
    using u16=std::uint16_t;
    using Position=std::array<std::int32_t,3>;
    using ObjectAxes=std::array<float,9>;
    struct Lamp {
        Position position{},right{},forward{};
        bool enabled=false;
        template<class Ram> void setup(Ram& m,u32 car,u32 matrix){
            enabled=car!=0;
            if(!enabled)return;
            for(unsigned i=0;i<3;++i){
                position[i]=std::int32_t(m.ReadU32(car+0xa0+4*i));
                right[i]=std::int32_t(m.ReadU32(matrix+12*i));
                forward[i]=std::int32_t(m.ReadU32(matrix+12*i+8));
            }
        }
        template<class Vertex> int project(const Position& axis,const Position& origin,const Vertex& v) const{
            const float x=float(std::int64_t(origin[0])-position[0])/1024+v.x;
            const float y=float(std::int64_t(origin[1])-position[1])/1024+v.y;
            const float z=float(std::int64_t(origin[2])-position[2])/1024+v.z;
            return int(std::floor((axis[0]*x+axis[1]*y+axis[2]*z)/65536.f));
        }
    } player,cop;
    u32 colors=0,pattern=0,weather=0,headlights=0,flash[2]{};
    bool night=false;
    int start=0,shift_x=0,shift_z=0;
    float near_depth=0,scale=0,lens=0;
    int fog[5]{};

    template<class Ram> void setup(Ram& m,u32 view,float focal_length,const int* registers){
        lens=focal_length;
        std::copy_n(registers,5,fog);
        // AVSZ4 accumulates four Z values, then the track pass halves the result.
        const float depth_unit=std::max(1,registers[5])/2048.f;
        near_depth=std::int16_t(m.ReadU16(0x80124584))/depth_unit;
        scale=16*depth_unit/float(1u<<(m.ReadU16(0x80124588)&31));
        colors=m.ReadU32(0x8013db0c);
        night=m.ReadU32(0x8013ed08)!=0;
        // The palette uses Z, the GTE fog factor uses reciprocal Z.
        if(!night){
            if(race_options.fog){
                const float distance=race_options.fog/100.f;
                near_depth*=distance;
                scale/=distance;
                lens*=distance;
            }else{
                scale=0;
                fog[3]=fog[4]=0;
            }
        }
        if(!night)return;
        const u32 id=m.ReadU32(view+4);
        const u32 car=m.ReadU32(0x80110574+id*0x110);
        player.setup(m,(m.ReadU8(m.ReadU32(0x80110ca0+4*id)+0x447)&6)?car:0,0x80110128);
        cop.setup(m,m.ReadU32(0x8013daa8),0x8011014c);
        pattern=m.ReadU32(0x8013ed20);
        headlights=m.ReadU32(0x8013ed28);
        weather=m.ReadU8(0x8013ecc0)?m.ReadU32(0x8013ecd0+4*m.ReadU8(0x8013ed24)):0;
        flash[0]=m.ReadU32(0x8013ed2c);
        flash[1]=m.ReadU32(0x8013ed30);
        start=std::int16_t(m.ReadU16(0x8013ed10));
        shift_x=std::min<int>(m.ReadU8(0x8013ed18),20);
        shift_z=std::min<int>(m.ReadU8(0x8013ed1c),20);
    }

    template<class Ram,class Vertex> u32 sample(Ram& m,const Position& origin,const Vertex& v,int override_light,float depth,
               const ObjectAxes* axes)const{
        return sample_with_lamps(m,origin,v,override_light,depth,axes,player,cop);
    }

    // Backends shading a whole mesh can reuse lamp coordinates for every
    // vertex in the same local space. Keep the palette and fog rules shared.
    template<class Ram,class Vertex,class Light>
    u32 sample_with_lamps(Ram& m,const Position& origin,const Vertex& v,
               int override_light,float depth,const ObjectAxes* axes,
               const Light& player,const Light& cop)const{
        u32 index=override_light>=0?u32(override_light):u16(v.color);
        if(night){
            // The lamp axes are in world space. Match the moving object's
            // orientation and scale before projecting a local vertex onto them.
            auto offset=v;
            if(axes&&(player.enabled||cop.enabled)){
                const auto& a=*axes;
                offset.x=a[0]*v.x+a[3]*v.y+a[6]*v.z;
                offset.y=a[1]*v.x+a[4]*v.y+a[7]*v.z;
                offset.z=a[2]*v.x+a[5]*v.y+a[8]*v.z;
            }
            if(player.enabled){
                if(weather)index=m.ReadU8(weather+index);
                const int x=player.project(player.right,origin,offset)+(32<<shift_x);
                const int z=player.project(player.forward,origin,offset)-start;
                if(x>0&&x<(64<<shift_x)&&z>0&&z<(64<<shift_z)){
                    const auto amount=m.ReadU8(pattern+64*(z>>shift_z)+(x>>shift_x));
                    index=m.ReadU8(headlights+16*index+amount);
                }
            }
            if(cop.enabled){
                const int x=cop.project(cop.right,origin,offset)+1024;
                const int z=cop.project(cop.forward,origin,offset);
                if(x>0&&x<2048&&z>-2048&&z<2048){
                    const auto amount=m.ReadU8(pattern+64*(std::abs(z)>>5)+(x>>5));
                    index=m.ReadU8(flash[z<0]+8*index+(amount>>1));
                }
            }
        }
        const u32 color=m.ReadU32(colors+4*index);
        if(night)return color;
        return daylight(color,depth);
    }

    float daylight_mix(float depth)const{
        const float div=std::min(131071.f,lens*65536.f/std::max(1.f,depth));
        return std::clamp((div*fog[3]+fog[4])/16777216.f,0.f,1.f);
    }

    u32 daylight(u32 color,float depth)const{
        const float mix=daylight_mix(depth);
        if(mix==0)return color;
        u32 result=0;
        for(unsigned c=0;c<3;++c){
            const float a=float((color>>(8*c))&255);
            result|=u32(std::clamp(a+(fog[c]/16.f-a)*mix,0.f,255.f))<<(8*c);
        }
        return result;
    }
};
}
