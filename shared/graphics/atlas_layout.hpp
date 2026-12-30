#pragma once
#include <vector>

namespace nfs4::graphics {

template<int Side>
struct SquareAtlasLayout {
    static constexpr int size=Side;
    struct Shelf {int top,height,end;};
    std::vector<Shelf> shelves;
    int bottom=0;

    template<class Rect>
    bool reserve(int width,int height,Rect& region){
        if(width<=0||height<=0||width>size||height>size)return false;
        int line_height=(height+7)&~7;
        Shelf *line=nullptr;
        for(auto& row:shelves){
            if(row.height>=height && row.height<=line_height+8 && row.end+width<=size &&
               (!line||row.height<line->height))line=&row;
        }
        if(!line){
            if(bottom+line_height>size)return false;
            shelves.push_back({bottom,line_height,0});line=&shelves.back();
            bottom+=line_height;
        }
        region={line->end,line->top,width,height};
        line->end+=width;
        return true;
    }
};

using AtlasLayout=SquareAtlasLayout<1024>;

}
