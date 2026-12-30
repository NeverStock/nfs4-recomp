#pragma once
#include <cstdint>

namespace nfs4::graphics {

// Scalar rules used by both the resident draw path and the face collector.
// Keep arithmetic in the C++ / C# subset. The PC build emits this same
// body into its managed assembly to avoid per-face native calls.
struct SurfaceRules {
    using uint=std::uint32_t;

    static constexpr bool HasOverlays(uint options){return (options&8u)!=0;}
    static constexpr bool HasSkinShift(uint options){return (options&11u)==2u;}

    // The facing bit selects a byte. A mask then selects the first
    // applicable two-bit damage or livery index within that byte.
    static constexpr uint Variant(uint selection,uint face,uint flags){
        selection=(face&0x8000u)!=0 ? selection>>8 : selection&255u;
        if((flags&0x3f0u)!=0){
            selection&=(flags&0xfffu)>>4;
            while(selection!=0 && (selection&3u)==0)selection>>=2;
        }
        return selection&3u;
    }
    static constexpr uint OverlayOffset(uint index,uint variant){
        return (index*3u+variant-1u)*4u;
    }
    static constexpr bool UseSkin(bool shifted,uint flags){
        return shifted && (flags&1u)==0;
    }
    static constexpr bool UsePlate(uint variant,bool skin,uint material){
        return variant==0 && !skin && (material&127u)!=0;
    }
    static constexpr uint PlateOffset(uint material){
        return (material&2u)!=0 ? 0x3feu : 0x3f6u;
    }
    static constexpr bool ArchShade(uint slot,uint material,uint flags){
        return slot==5u && material==32u && (flags&1u)!=0;
    }

    static constexpr int Limit(int value,int low,int high){
        return value<low ? low : value>high ? high : value;
    }
    // Primary reflections stay inside one 128-column half of the page.
    // The resident path passes the original half, the projector its
    // pre-shifted centre. Preserve each input's coordinate convention.
    static constexpr int PrimaryU(int centre,int window,int normal){
        return Limit(centre+normal,window,window+127);
    }
    static constexpr int PrimaryV(int row,int normal){
        return Limit(row+normal,0,255);
    }
    // Keep the second map continuous over a triangle. The sampler applies
    // the 128 x 64 wrap after interpolation.
    static constexpr int SecondaryU(int column,int normal){
        return Limit(64+(column&127)+normal,0,255);
    }
    static constexpr int SecondaryV(int row,int scroll,int normal){
        return Limit(64+((row+scroll)&63)+normal,0,255);
    }

    // Subdivision multiplies the geometry by four before projection.
    static constexpr float ShadowScale(bool divided){return divided ? 0.25f : 1.0f;}
    static constexpr int ShadowLayer(int depth,bool divided){
        return (depth>>(divided ? 3 : 1))+40;
    }
    static constexpr float GroundBias(float depth){
        float bias=depth*0.04f;
        return bias<16.0f ? bias : 16.0f;
    }
    // Contact shadows alone receive a second correction, computed on
    // the depth already adjusted for the collision surface.
    static constexpr float ContactBias(float depth){
        float bias=depth*0.077f;
        return bias<20.0f ? bias : 20.0f;
    }
    static constexpr bool LinerMaterial(uint material){return material==20u||material==22u;}
    static constexpr int LinerX(int x){return x-Limit(x,-14,14);}
};
}
