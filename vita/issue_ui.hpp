#pragma once
#include "issue_report.hpp"
#include <string_view>
#include <vector>

namespace nfs4vita::issues::ui {
// Small fixed-size Cyrillic and Latin lettering for the in-game overlay.
// Each row fits in five bits. Render the panel once per change, not per frame.
inline uint64_t glyph(uint32_t c){
    if(c>='a'&&c<='z')c-=32;
    // Preserve Cyrillic user input. U+0430 through U+044F map to uppercase by subtracting 32.
    if(c>=0x0430&&c<=0x044F)c-=32;
    switch(c){
    case ' ':return 0;
    case 'A':case 0x0410:return 0x0e11111f111111;
    case 'B':case 0x0412:return 0x1e11111e11111e;
    case 'C':case 0x0421:return 0x0f10101010100f;
    case 'D':return 0x1e11111111111e;
    case 'E':case 0x0415:return 0x1f10101e10101f;
    case 'F':return 0x1f10101e101010;
    case 'G':return 0x0f10101711110f;
    case 'H':case 0x041D:return 0x1111111f111111;
    case 'I':return 0x0e04040404040e;
    case 'J':return 0x0702020212120c;
    case 'K':case 0x041A:return 0x11121418141211;
    case 'L':return 0x1010101010101f;
    case 'M':case 0x041C:return 0x111b1515111111;
    case 'N':return 0x11191915131311;
    case 'O':case 0x041E:return 0x0e11111111110e;
    case 'P':case 0x0420:return 0x1e11111e101010;
    case 'Q':return 0x0e11111115120d;
    case 'R':return 0x1e11111e141211;
    case 'S':return 0x0f10100e01011e;
    case 'T':case 0x0422:return 0x1f040404040404;
    case 'U':return 0x1111111111110e;
    case 'V':return 0x111111110a0a04;
    case 'W':return 0x1111111515150a;
    case 'X':case 0x0425:return 0x11110a040a1111;
    case 'Y':return 0x11110a04040404;
    case 'Z':return 0x1f01020408101f;
    case 0x0411:return 0x1f10101e11111e;
    case 0x0413:return 0x1f101010101010;
    case 0x0414:return 0x07090909091f11;
    case 0x0401:case 0x0451:return 0x0a001f101e101f;
    case 0x0416:return 0x1515150e151515;
    case 0x0417:return 0x1e01010e01011e;
    case 0x0418:return 0x11111315191111;
    case 0x0419:return 0x0a041113151911;
    case 0x041B:return 0x0f090909090911;
    case 0x041F:return 0x1f111111111111;
    case 0x0423:return 0x1111110f01011e;
    case 0x0424:return 0x040e1515150e04;
    case 0x0426:return 0x12121212121f01;
    case 0x0427:return 0x1111110f010101;
    case 0x0428:return 0x1515151515151f;
    case 0x0429:return 0x15151515151f01;
    case 0x042A:return 0x1808080e09090e;
    case 0x042B:return 0x1111111d15151d;
    case 0x042C:return 0x1010101e11111e;
    case 0x042D:return 0x1e01010f01011e;
    case 0x042E:return 0x1215151d151512;
    case 0x042F:return 0x0f11110f050911;
    case '0':return 0x0e11131519110e;
    case '1':return 0x040c040404040e;
    case '2':return 0x0e11010204081f;
    case '3':return 0x1e01010e01011e;
    case '4':return 0x02060a121f0202;
    case '5':return 0x1f10101e01011e;
    case '6':return 0x0e10101e11110e;
    case '7':return 0x1f010204080808;
    case '8':return 0x0e11110e11110e;
    case '9':return 0x0e11110f01010e;
    case '-':case U'—':case U'–':return 0x0000001f000000;
    case '+':return 0x0004041f040400;
    case '/':return 0x01010204081010;
    case '\\':return 0x10100804020101;
    case '(':case '[':return 0x02040808080402;
    case ')':case ']':return 0x08040202020408;
    case ':':return 0x00040000000400;
    case '.':return 0x00000000000004;
    case ',':return 0x00000000000408;
    case '"':case U'«':case U'»':return 0x0a0a0000000000;
    case '!':return 0x04040404040004;
    case '_':return 0x0000000000001f;
    case '#':return 0x0a0a1f0a1f0a0a;
    case U'↓':return 0x04040404150e04;
    case U'↑':return 0x040e1504040404;
    case U'→':return 0x0004021f020400;
    case U'△':return 0x0004040a0a111f;
    case U'□':return 0x001f111111111f;
    case U'○':return 0x0e11111111110e;
    case U'✓':return 0x00010202140800;
    default:return 0x0e110102040004;
    }
}

constexpr uint32_t navy=0xff211710,ink=0xff34281e,selected=0xff53402a,
    paper=0xfffbf8f1,mist=0xffd2bda9,green=0xff98eb53,gold=0xff43caff,red=0xff7375ff;
struct Canvas {
    uint32_t* pixels;
    int w,h;
    void rect(int x,int y,int dx,int dy,uint32_t color){
        if(x<0||y<0||x+dx>w||y+dy>h)return;
        for(int j=y;j<y+dy;++j)std::fill_n(pixels+j*w+x,dx,color);
    }
    void text(int x,int y,std::string_view s,uint32_t color,int size=2,int max=100){
        while(!s.empty()&&max>0){
            uint32_t c=uint8_t(s.front());s.remove_prefix(1);
            if(c>=128){
                int n=c<192?0:c<224?1:c<240?2:3;
                c&=63>>n;
                while(n--&&!s.empty()&&(uint8_t(s.front())&192)==128){
                    c=(c<<6)|(s.front()&63);s.remove_prefix(1);
                }
            }
            if(max==3&&s.size()>2){text(x,y,"...",color,size,4);return;}
            const auto shape=glyph(c<32?' ':c);
            for(int row=0;row<7;++row)for(int col=0;col<5;++col)
                if((shape>>((6-row)*8))&(16>>col))rect(x+col*size,y+row*size,size,size,color);
            x+=6*size;--max;
        }
    }
};

// Read the two single-line JSON strings emitted by save(), including escaped
// quotes, backslashes and control characters. Never use a stored image path.
inline std::string field(const std::string& data,const std::string& key){
    const auto prefix="\n  \""+key+"\":\"";
    auto pos=data.find(prefix);
    if(pos==std::string::npos)return {};
    std::string value;
    for(pos+=prefix.size();pos<data.size();++pos){
        char c=data[pos];
        if(c=='"')return value;
        if(c=='\\'){
            if(++pos==data.size())return {};
            c=data[pos];
            if(c=='u'&&data.size()-pos>=5){pos+=4;c=' ';}
            else if(c!='"'&&c!='\\')c=' ';
        }
        value+=c;
    }
    return {};
}

struct Row {std::string id,title,surface;};
constexpr unsigned rows=6;
inline void panel(Canvas c,const std::vector<Row>& items,unsigned index,bool error,bool bad_image){
    c.rect(0,0,width,height,navy);
    c.rect(36,32,6,27,green);
    c.text(58,35,"GRAPHICS REPORTS",paper,3);
    c.text(734,40,items.empty()?"0":std::to_string(index+1)+" / "+std::to_string(items.size()),mist);
    if(items.empty()){
        c.text(48,229,error?"CANNOT READ REPORT FOLDER":"NO REPORTS YET",paper,3);
        c.text(48,276,"R + ↓   TAKE A SCREENSHOT IN GAME",green);
    }
    const unsigned first=index/rows*rows;
    for(unsigned i=first;i<items.size()&&i<first+rows;++i){
        const Row& item=items[i];
        const auto& id=item.id;
        int y=88+int(i-first)*65;
        c.rect(36,y,888,58,i==index?selected:ink);
        if(i==index)c.rect(36,y,5,58,green);
        c.text(56,y+10,clock_label(id),i==index?green:paper);
        c.text(56,y+33,id.substr(6,2)+"."+id.substr(4,2)+"."+id.substr(0,4),mist);
        c.text(212,y+10,item.surface,gold);
        c.text(212,y+33,item.title.empty()?"NO DESCRIPTION":item.title,paper,2,57);
    }
    if(bad_image)c.text(38,501,"CANNOT OPEN SCREENSHOT",red);
    else if(!items.empty())c.text(38,501,"↑ ↓  SELECT     X  VIEW SCREENSHOT",mist);
    c.text(675,501,"R + →  CLOSE",green);
}

constexpr int badge_w=114,badge_h=28;
inline void badge(Canvas c){
    c.rect(0,0,badge_w,badge_h,navy);
    c.rect(8,9,10,10,green);
    c.text(24,7,"DEBUG",paper);
}

// The report remains a draft until Save or an explicit discard. Coordinates
// correspond to the same buttons drawn below.
enum class Choice {None,Save,Description,Steps,Cancel};
constexpr int field_cols=72;
constexpr int input_h=126;
constexpr int form_h=488,form_y=(height-form_h)/2,buttons_y=406;
inline Choice hit(Point p){
    if(p.y<form_y+buttons_y||p.y>=form_y+buttons_y+58||p.x<24||p.x>=936)return Choice::None;
    int offset=p.x-24;
    if(offset%228>=216)return Choice::None;
    return Choice(1+offset/228);
}

template<class Unit>
void field_lines(Canvas c,const Unit* text,unsigned length,int y,int first=0,int count=7){
    if(!length){c.text(48,y,"EMPTY",mist);return;}
    for(int line=first;line<first+count;++line){
        unsigned from=unsigned(line)*field_cols;
        if(from>=length)break;
        c.text(48,y+(line-first)*18,utf8(text+from,std::min(length-from,unsigned(field_cols))),paper);
    }
}

template<class Unit>
void typing(Canvas c,const Unit* text,unsigned length,unsigned caret,bool steps){
    c.rect(0,0,width,c.h,navy);
    c.text(36,12,steps?"STEPS":"DESCRIPTION",green);
    c.text(287,12,"CLOSE THE KEYBOARD TO REVIEW",mist);
    c.text(823,12,std::to_string(length)+"/500",gold);
    const int line=caret/field_cols,first=std::max(0,line-3);
    c.rect(32,36,896,84,ink);
    if(length)field_lines(c,text,length,44,first,4);
    c.rect(46+(caret%field_cols)*12,43+(line-first)*18,2,16,green);
}

template<class Field>
void review(Canvas c,const Field& description,const Field& steps,const std::string& warning){
    c.rect(0,0,width,form_h,navy);
    c.text(36,14,"REVIEW REPORT",paper,3);
    if(!warning.empty())c.text(353,18,warning,gold,2,47);
    auto row=[&](const Field& field,int y,const char* label){
        c.text(36,y,label,green);
        c.rect(32,y+20,896,134,ink);
        unsigned n=0;while(n<field.size()&&field[n])++n;
        field_lines(c,field.data(),n,y+26);
    };
    row(description,58,"DESCRIPTION");row(steps,228,"STEPS");
    constexpr const char* labels[]={"X  SAVE","△  DESCRIPTION","□  STEPS","○  CANCEL"};
    for(int i=0;i<4;++i){
        int x=24+i*228;
        c.rect(x,buttons_y,216,58,i?selected:green);
        c.text(x+28,buttons_y+22,labels[i],i?paper:navy);
    }
}
}
