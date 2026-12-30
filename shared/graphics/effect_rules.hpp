#pragma once
#include <cstdint>

namespace nfs4::graphics {

// Both compilers consume these expressions. The adapters retain the game's
// register writes and their own vertex formats, including reciprocal depth.
struct EffectRules {
    using uint=std::uint32_t;

    // Weather tracks the previous position on the signed integer pixel grid.
    static constexpr int RainX(int x,int previous){return (3*x+previous)/4;}
    static constexpr int RainY(int y,int previous){return (y+previous)/2;}
    static constexpr bool DrawRain(float dx,float dy){
        return dx>=-1023 && dx<=1023 && dy>=-511 && dy<=511;
    }
    static constexpr uint RainColor(){return 0x402020u;}
    static constexpr uint SnowColor(){return 0x202020u;}
    static constexpr int SplashSize(int x){return (x&1)==0 ? 18 : 12;}
    static constexpr int SplashSpread(int age){return age>>3;}
    static constexpr uint Intensity(uint value){return 0x010101u*(value&255u);}
    static constexpr uint SplashColor(uint age){return Intensity(128u-4u*age);}

    // All vertices of a lamp, including its halo and beams, share a plane.
    static constexpr float LampDepth(double dot){
        float z=(float)(dot/(65536.0*1024));
        return z<1.0f ? 1.0f : z;
    }
    static constexpr float LampBias(float z){
        float bias=z*0.005f;
        return bias<2.0f ? bias : 2.0f;
    }
    static constexpr int HaloPage(bool restore,uint flags){
        return restore && (flags&64u)!=0 ? 0x320 : 0x120;
    }
    static constexpr bool AfterSky(bool horizon){return !horizon;}
    // The sky builder uses the same textured quad for two distinct passes.
    // Sun and moon use the background layer. Lens ghosts use layer zero
    // and must still overlay the scene when the sun is visible.
    static constexpr bool FlareTextureAfterScene(bool horizon,uint layer){
        return !horizon||layer==0u;
    }
    static constexpr uint RingColor(uint color,int corner){return (corner&1)!=0 ? 0u : color;}
    static constexpr bool ShadeSky(bool textured,uint flags){return !textured || (flags&32u)!=0;}
    static constexpr uint HorizonPoint(int corner,bool right,uint ring,uint other,uint clip){
        if(corner==0)return right ? ring+0x9cu : clip;
        if(corner==1)return right ? clip : other+0x9cu;
        if(corner==2)return right ? ring+0x58u : other+0x5cu;
        return right ? ring+0x5cu : other+0x58u;
    }

    // The dome repeats its first projected point in column 16. Its
    // material table has just 16 entries per row and can change palette.
    static constexpr uint DomeNeighbour(uint point,bool right){
        return ((point%17u)+(right?1u:15u))%16u;
    }
    static constexpr uint DomeEdgeTag(){return 0x8000u;}
    // A tagged source changes palette on the current page. An untagged
    // source changes page while keeping the palette (e.g. Celtic Ruins).
    static constexpr uint DomeEdge(uint page,uint clut,uint otherPage,uint otherClut,uint u,uint v){
        if(((page|otherPage)&0x180u)!=0u)return 0u;
        uint uv=(v<<8)|u;
        if(((page^otherPage)&31u)==0u)
            return ((DomeEdgeTag()|(otherClut&0x7fffu))<<16)|uv;
        if(((clut^otherClut)&0x7fffu)!=0u)return 0u;
        return ((otherPage&31u)<<16)|uv;
    }
    // Four rows, each with 17 projected points and 16 materials. The
    // shared upper edge of one row is the lower edge of the next.
    static constexpr int DomeRowOffset(uint point,bool top){
        uint row=point/17u;
        if(row>=4u||row==(top?3u:0u))return 0;
        return top?16:-16;
    }
    // Rows carry their page separately. Bit 31 selects decreasing U.
    static constexpr uint DomeRowEdge(uint clut,uint startU,uint endU,uint v){
        return (startU>endU?0x80000000u:0u)|((clut&0x7fffu)<<16)|(v<<8)|startU;
    }
    // The landscape ring can be mirrored independently of atlas order.
    static constexpr uint HorizonNeighbour(uint panel,bool next){
        return (panel+(next?1u:15u))&15u;
    }
    static constexpr uint HorizonSide(uint direction,bool next){
        return (next==(direction>=8u))?1u:0u;
    }
    static constexpr uint HorizonEdge(uint page,uint uv){
        return ((page&0x19fu)<<16)|uv;
    }
    // The sampler walks up from the bottom of each strip. At V=0 it
    // stops automatically. For stacked tiles require matching spans so
    // that neither side can walk into the unrelated tile above it.
    static constexpr bool HorizonJoin(float top,float bottom,uint otherTop,uint otherBottom){
        return bottom>top&&otherBottom>otherTop&&
            ((top==0.0f&&otherTop==0u)||bottom-top==(float)(otherBottom-otherTop));
    }

    // The game's 16.16 cuts are screen-space coefficients. Keep them
    // independent of camera depth until HorizonFraction recovers the row
    // count. HorizonProject applies perspective exactly once, per column.
    static constexpr float HorizonCoordinate(float a,float b,int weight){
        double t=weight/65536.0;
        return (float)(a+t*(b-a));
    }
    static constexpr float HorizonDepth(float a,float b,int weight){
        if(!(a>0.0f&&b>0.0f))return 0.0f;
        double t=weight/65536.0;
        double inv=(1.0-t)/a+t/b;
        return inv>0.0?(float)(1.0/inv):0.0f;
    }
    // Infer the uncut row count from the end on its original vertical.
    // Use that same texture-space fraction and each end's own depth.
    static constexpr float HorizonFraction(float bottom,float top,float cut,float rows){
        float dy=top-bottom;
        if(rows<=0.0f||(-1.0f<dy&&dy<1.0f))return 0.0f;
        float f=(cut-bottom)/dy;
        if(!(f>0.0f&&f<=1.001f))return 0.0f;
        float total=rows/f;
        if(!(total<256.0f))return 0.0f;
        float nearest=(float)(int)(total+0.5f);
        if(nearest<rows||nearest>255.0f||total-nearest>0.05f||nearest-total>0.05f)return 0.0f;
        return rows/nearest;
    }
    static constexpr float HorizonProject(float fraction,float bottomQ,float topQ){
        float a=fraction*bottomQ;
        return a/(a+(1.0f-fraction)*topQ);
    }
    // Only unequal crop heights form a T-junction. Cover the rasterizer's
    // subpixel rounding gap using the common edge colour.
    static constexpr float HorizonMargin(uint neighbourRows,float rows,float x,float opposite){
        if(neighbourRows==0u||(float)neighbourRows==rows||x==opposite)return 0.0f;
        return x<opposite?-0.0625f:0.0625f;
    }

    // Sorting layers must never replace the projected per-vertex Z.
    static constexpr bool InRange(int layer,int count){return layer>=0 && layer<=count-3;}
    static constexpr int ParticleLayer(int depth,int bias){return (depth>>1)+bias;}
    static constexpr uint ParticleColor(uint flags,bool dim){
        return (flags&2u)!=0 ? 0x5898b8u : dim ? 0x080808u : 0x181818u;
    }
    static constexpr int ParticleBlend(uint flags){return (flags&1u)!=0 ? 2 : 1;}
    static constexpr int BlendPage(int page,int blend){return (page&0xff9f)|(blend<<5);}
    static constexpr int SkidLayer(int raw){return raw+50;}
    // The original variable shift uses only the low five bits. For a
    // multiplier of 16 this depends on parity, even for negative differences.
    static constexpr uint Palette(uint row,int depth,int baseDepth,int shades){
        int shade=shades>>(((depth^baseDepth)&1)*16);
        return 0x8012236cu+32u*row+2u*(uint)(shade<0 ? 0 : shade>15 ? 15 : shade);
    }
};

} // namespace nfs4::graphics
