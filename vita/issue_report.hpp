#pragma once
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <new>
#include <string>

namespace nfs4vita::issues {
constexpr int width=960,height=544;
struct Point {int x=0,y=0;};
enum class Event {None,Enable,Disable,Capture,List};

struct Touch {
    bool enabled=false,blocked=false,holding=false;
    uint32_t began=0;
    Event update(const Point* p,unsigned count,uint32_t us){
        if(!count)blocked=false;
        bool left=false,right=false;
        for(unsigned i=0;i<count;++i){
            left|=p[i].x<150&&p[i].y<110;
            right|=p[i].x>=width-150&&p[i].y<110;
        }
        if(blocked||!left||!right){holding=false;return Event::None;}
        if(!holding){holding=true;began=us;}
        if(us-began<1000000)return Event::None;
        enabled=!enabled;blocked=true;
        return enabled?Event::Enable:Event::Disable;
    }
};

// Both the pad poll and the display loop can see a press. Keep it latched
// until the display loop consumes it. Retain the mask through staggered release.
struct Hotkeys {
    static constexpr uint32_t r=0x200,down=0x40,right=0x20;
    Event pending=Event::None;
    uint32_t consumed=0;
    bool held=false;
    uint32_t sample(uint32_t bits,bool enabled){
        consumed&=bits;
        const auto dir=bits&(down|right);
        const bool chord=enabled&&(bits&r)&&dir;
        if(chord){
            consumed|=r|dir;
            if(!held&&pending==Event::None&&dir!=(down|right))
                pending=dir==right?Event::List:Event::Capture;
        }
        held=chord;
        return bits&~consumed;
    }
    Event take(){auto e=pending;pending=Event::None;return e;}
};

inline bool valid_id(const std::string& id){
    if(id.size()!=24&&id.size()!=25)return false;
    for(unsigned i=0;i<id.size();++i){
        if(i==8||i==15||i==22){if(id[i]!='-')return false;}
        else if(id[i]<'0'||id[i]>'9')return false;
    }
    return true;
}

inline std::string clock_label(const std::string& id){
    return id.substr(9,2)+":"+id.substr(11,2)+":"+id.substr(13,2);
}

template<class Unit> std::string utf8(const Unit* text,size_t length){
    std::string out;
    for(size_t i=0;i<length&&text[i];++i){
        uint32_t c=uint16_t(text[i]);
        if(c>=0xd800&&c<=0xdfff){
            uint32_t low=i+1<length?uint16_t(text[i+1]):0;
            if(c<0xdc00&&low>=0xdc00&&low<=0xdfff){
                c=0x10000+((c-0xd800)<<10)+(low-0xdc00);++i;
            }else c=0xfffd;
        }
        auto tail=[&](unsigned x){out+=char(128|(x&63));};
        if(c<128)out+=char(c);
        else if(c<2048){out+=char(192|(c>>6));tail(c);}
        else if(c<65536){out+=char(224|(c>>12));tail(c>>6);tail(c);}
        else{out+=char(240|(c>>18));tail(c>>12);tail(c>>6);tail(c);}
    }
    return out;
}

inline std::string quote(const std::string& text){
    std::string result="\"";
    for(unsigned char c:text){
        if(c<32){
            constexpr char digits[]="0123456789abcdef";
            result+="\\u00";result+=digits[c>>4];result+=digits[c&15];
        }else{
            if(c=='"'||c=='\\')result+='\\';
            result+=char(c);
        }
    }
    return result+'"';
}

struct History {
    std::array<uint32_t,60> gaps{};
    unsigned count=0,next=0;
    uint32_t previous=0;
    void record(uint32_t now){
        if(previous){
            gaps[next]=now-previous;
            next=(next+1)%gaps.size();
            if(count<gaps.size())++count;
        }
        previous=now;
    }
    std::string json()const{
        std::string s="[";
        for(unsigned i=0;i<count;++i){
            if(i)s+=",";
            s+=std::to_string(gaps[(next+gaps.size()-count+i)%gaps.size()]);
        }
        return s+"]";
    }
};

inline uint32_t png_crc(const char* name,const uint8_t* data,size_t size){
    static const auto table=[](){
        std::array<uint32_t,256> t{};
        for(unsigned i=0;i<256;++i){
            uint32_t v=i;
            for(int j=0;j<8;++j)v=(v>>1)^((v&1)?0xedb88320u:0);
            t[i]=v;
        }
        return t;
    }();
    uint32_t crc=~0u;
    auto add=[&](uint8_t v){crc=(crc>>8)^table[(v^crc)&255];};
    for(int i=0;i<4;++i)add(name[i]);
    for(size_t i=0;i<size;++i)add(data[i]);
    return ~crc;
}

// RGB PNG with standard zlib stored blocks. Keep the report as uncompressed
// UTF-8 iTXt so the original image alone carries all the diagnostic data.
inline bool write_png(FILE* file,const uint32_t* abgr,const std::string& json){
    auto write=[&](const void* bytes,size_t size){return !size||std::fwrite(bytes,1,size,file)==size;};
    auto be=[](uint8_t* p,uint32_t v){p[0]=v>>24;p[1]=v>>16;p[2]=v>>8;p[3]=v;};
    auto chunk=[&](const char* name,const uint8_t* data,size_t size){
        uint8_t n[4],check[4];be(n,size);be(check,png_crc(name,data,size));
        return write(n,4)&&write(name,4)&&write(data,size)&&write(check,4);
    };
    uint8_t header[13]={};be(header,width);be(header+4,height);
    header[8]=8;header[9]=2;
    std::string text="Description";text.append(5,'\0');text+=json;
    if(!write("\x89PNG\r\n\x1a\n",8)||!chunk("IHDR",header,13)||
       !chunk("iTXt",reinterpret_cast<const uint8_t*>(text.data()),text.size()))return false;
    uint32_t a=1,b=0;
    constexpr unsigned row=width*3+1;
    // Eight rows per block, without allocating a second full framebuffer.
    std::array<uint8_t,row*8+11> buf;
    for(unsigned y=0;y<height;y+=8){
        uint8_t* p=buf.data();
        if(!y){*p++=0x78;*p++=1;}
        const unsigned rows=std::min(8u,height-y),n=rows*row;
        const bool last=y+rows==height;
        *p++=last;*p++=uint8_t(n);*p++=uint8_t(n>>8);
        *p++=uint8_t(~n);*p++=uint8_t(~n>>8);
        for(unsigned j=0;j<rows;++j){
            auto* start=p;*p++=0;
            for(unsigned i=0;i<width;++i){
                auto v=*abgr++;
                *p++=uint8_t(v);*p++=uint8_t(v>>8);*p++=uint8_t(v>>16);
            }
            for(;start<p;++start){a+=*start;b+=a;}
            a%=65521;b%=65521;
        }
        if(last){be(p,(b<<16)|a);p+=4;}
        if(!chunk("IDAT",buf.data(),p-buf.data()))return false;
    }
    return chunk("IEND",nullptr,0);
}

// Preview only the exact lossless RGB format written above. Never let a
// corrupt header determine allocation sizes, block counts or pixel offsets.
inline bool read_preview(FILE* fp,uint32_t* out){
    std::unique_ptr<uint8_t[]> data(new(std::nothrow) uint8_t[32768]);
    if(!data)return false;
    auto read=[&](void* dst,size_t n){return std::fread(dst,1,n,fp)==n;};
    auto be=[](const uint8_t* p){return uint32_t(p[0])<<24|uint32_t(p[1])<<16|p[2]<<8|p[3];};
    auto fetch=[&](const char* tag,int expected){
        uint8_t header[8],crc[4];
        if(!read(header,8)||std::memcmp(header+4,tag,4))return false;
        auto n=be(header);
        return n<=32768&&(expected<0||n==unsigned(expected))&&read(data.get(),n)&&read(crc,4)&&
               png_crc(tag,data.get(),n)==be(crc);
    };
    uint8_t sig[8];
    if(!read(sig,8)||std::memcmp(sig,"\x89PNG\r\n\x1a\n",8)||!fetch("IHDR",13)||
       be(data.get())!=width||be(data.get()+4)!=height||data[8]!=8||data[9]!=2||
       !fetch("iTXt",-1))return false;
    constexpr int bytes=(width*3+1)*8;
    for(int y=0;y<height;y+=8){
        const bool last=y+8==height;
        if(!fetch("IDAT",bytes+5+(y?0:2)+(last?4:0)))return false;
        auto p=data.get()+(y?0:2);
        if(p[0]!=last||(p[1]|p[2]<<8)!=bytes||(p[3]|p[4]<<8)!=(65535-bytes))return false;
        p+=5;
        for(int row=0;row<8;++row){
            if(*p++)return false;
            for(int x=0;x<width;++x,p+=3)*out++=0xff000000u|p[0]|p[1]<<8|p[2]<<16;
        }
    }
    return fetch("IEND",0);
}
}
