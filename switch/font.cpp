#include "portable_atlas.hpp"
#include <zlib.h>

namespace nfs4vita::direct::ui {
bool font_pixels(unsigned char* mask){
    static constexpr char data[]=
#include "font_data.hpp"
    ;
    uLongf size=font_width*font_height;
    return uncompress(mask,&size,reinterpret_cast<const Bytef*>(data),sizeof(data)-1)==Z_OK&&
           size==font_width*font_height;
}
}
