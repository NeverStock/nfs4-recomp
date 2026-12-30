#pragma once
#include <cstdint>

namespace nfs4::graphics {

struct UiRules {
    using int64_t=std::int64_t;
    using uint=std::uint32_t;
    static constexpr int PauseStep(int delta){return -(delta+(delta<0?-3:3))/4;}

    // Logical coordinates stay on the original 11-bit grid until view fitting.
    static constexpr int Coordinate(int n){return (n&1023)-(n&1024);}
    static constexpr int MirrorShift(int mirror){return mirror==2 ? -3 : 0;}
    static constexpr int MirrorU(int u,int mirror){return (u-(mirror==1 ? 1 : 0))&255;}
    static constexpr uint RadarShape(uint variant){return variant==1u ? 0x8011281cu : 0x80112830u;}
    static constexpr uint MapShape(){return 0x801128bcu;}
    static constexpr int Needle(int value,bool tip){
        int scaled=(int)(((int64_t)value*(tip ? 10 : 32)+32768)>>16);
        return tip ? 14+scaled : 14-scaled;
    }
    static constexpr int NeedleBaseAngle(int angle,bool right){return angle+(right ? 512 : -512);}
    static constexpr uint NeedleHighlight(uint tint){return tint+0x484848u;}

    // The signed 12-bit row is relative to the glyph's texture page.
    static constexpr int GlyphRow(uint location,int offset,bool reflection){
        int row=(int)((location>>16)&4095u);
        return (row<2048 ? row : row-4096)+offset-(reflection ? 1 : 0);
    }
    static constexpr int GlyphReflection(int y,int bearing){return y+5-2*bearing;}
    static constexpr uint GlyphPage(uint location,uint format){
        return ((format&3u)<<7)|((location>>20)&16u)|((location>>6)&15u);
    }

    // Subtractive masks on the scrolling menu labels. The text clip includes
    // its last pixel. Extend past it and cover the whole height, including
    // the rows exposed by the old tapered ends. Keep narrow opening frames.
    static constexpr bool ScrollCover(int span,int height,bool racing){
        int width=span<0 ? -span : span;
        return !racing&&width>=4&&width<=32&&height>=8&&height<=22;
    }
    static constexpr int ScrollOuter(int outer,int inner,bool cover){
        return cover ? outer+(outer>inner ? 1 : -1) : outer;
    }
    static constexpr int ScrollInset(bool cover){return cover ? 0 : 2;}
    static constexpr uint ScrollTint(bool cover){return cover ? 0xffffffu : 0x808080u;}

    // Each half of the preview video occupies a different texture page.
    static constexpr int VideoX(int panel){return 153+160*panel;}
    static constexpr int VideoY(bool bottom){return bottom ? 232 : 105;}
    static constexpr int VideoU(int panel,bool right){return 16*panel+(right ? 80 : 0);}
    static constexpr int VideoV(int row,bool bottom){return (row|(bottom ? 127 : 0))&255;}
    static constexpr int VideoPage(int panel){return 0x128+panel;}
    static constexpr uint ReflectionTintOffset(uint flags){return (flags&4u)!=0 ? 0x94u : 0x90u;}
    static constexpr int PreviewUV(int origin,int normal){return origin+normal;}
    static constexpr uint PreviewVariant(uint options){return options&3u;}
};

} // namespace nfs4::graphics
