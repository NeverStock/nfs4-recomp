// Run with an output path to also produce a known full-size RGB test fixture.
#include "issue_ui.hpp"
#include <cassert>
#include <vector>
using namespace nfs4vita::issues;

int main(int argc,char** argv){
    Touch t;
    Point corners[]={{23,45},{940,7}},center{444,235};
    auto release=[&]{return t.update(nullptr,0,0);};
    assert(t.update(&center,1,0)==Event::None);
    assert(release()==Event::None);
    assert(t.update(corners,1,0)==Event::None);
    assert(t.update(corners,2,1)==Event::None);
    assert(t.update(corners,2,1000000)==Event::None);
    assert(t.update(corners,2,1000001)==Event::Enable);
    assert(t.update(corners,2,3000000)==Event::None);
    assert(t.update(corners,1,3010000)==Event::None);
    assert(release()==Event::None);
    assert(t.update(&center,1,3200000)==Event::None);
    assert(t.update(&center,1,3400000)==Event::None);
    assert(release()==Event::None);
    assert(t.update(corners,1,4000000)==Event::None);
    assert(release()==Event::None);
    // Interrupted two-finger gesture must not create a report.
    assert(t.update(corners+1,1,4000000)==Event::None);
    assert(t.update(corners,2,4500000)==Event::None);
    assert(t.update(corners,1,4600000)==Event::None);
    assert(release()==Event::None&&t.enabled);
    assert(t.update(corners,2,0xffff0000u)==Event::None);
    assert(t.update(corners,2,0xffff0000u+1000000u)==Event::Disable);
    assert(release()==Event::None&&!t.enabled);
    using ui::Choice;
    const int y=ui::form_y+ui::buttons_y;
    assert(ui::hit({24,y})==Choice::Save);
    assert(ui::hit({252,y+57})==Choice::Description);
    assert(ui::hit({490,y+20})==Choice::Steps);
    assert(ui::hit({710,y+16})==Choice::Cancel);
    assert(ui::hit({48,y+58})==Choice::None);
    assert(ui::hit({48,y-1})==Choice::None);
    assert(ui::hit({241,y})==Choice::None);
    assert(ui::hit({930,y})==Choice::None);
    Hotkeys k;
    constexpr auto r=k.r,right=k.right,down=k.down;
    assert(k.sample(r|right,false)==(r|right)&&k.take()==Event::None);
    assert(k.sample(0,true)==0);
    assert(k.sample(r,true)==r&&k.sample(down,true)==down&&k.take()==Event::None);
    assert(k.sample(1|r|down,true)==1&&k.sample(r|down,true)==0);
    assert(k.take()==Event::Capture&&k.take()==Event::None);
    assert(k.sample(r|down,true)==0&&k.take()==Event::None);
    assert(k.sample(down,true)==0&&k.sample(0,true)==0);
    assert(k.sample(r|right,true)==0&&k.take()==Event::List);
    assert(k.sample(r|right,true)==0&&k.take()==Event::None);
    assert(k.sample(r,true)==0&&k.sample(r|right,true)==0&&k.take()==Event::List);
    assert(k.sample(right,true)==0&&k.sample(0,true)==0&&k.sample(right,true)==right);
    assert(k.sample(down|right|r,true)==0&&k.take()==Event::None);
    std::string id="20261225-173103-987116-0";
    assert(valid_id(id)&&valid_id(id+"1")&&!valid_id(id+".part")&&!valid_id("../"+id));
    assert(clock_label(id)=="17:31:03");
    assert(ui::field("\n  \"description\":"+quote("Shadow \"inside\"\nthe car"),"description")
           =="Shadow \"inside\" the car");
    assert(utf8(u"Rain 🌧",7)=="Rain 🌧");
    assert(utf8(u"90° 🏁",6)=="90° 🏁");
    assert(ui::glyph(0x0430)==ui::glyph('A'));
    assert(ui::glyph(0x0451)==ui::glyph(0x0401));
    const uint16_t broken[]={0xdc00,0xd800,65,0xd800};
    assert(utf8(broken,4)=="��A�");
    assert(quote("\n\"\t\\")=="\"\\u000a\\\"\\u0009\\\\\"");
    History h;
    assert(h.json()=="[]");
    uint32_t now=0xfffffff0;
    h.record(now);
    std::string expected="[";
    for(int i=1;i<=65;++i){
        h.record(now+=i);
        if(i>5)expected+=(i==6?"":",")+std::to_string(i);
    }
    assert(h.json()==expected+"]");
    if(argc<2)return 0;
    std::vector<uint32_t> pixels;
    for(int y=0;y<height;++y)for(int x=0;x<width;++x)
        pixels.push_back((x&255)|((y&255)<<8)|(((x^y)&255)<<16)|0x77000000);
    const std::string json="{\"description\":"+quote(utf8(u"Vita tires\n\"Shadow\" 🏁",50))+"}\n";
    auto* f=std::fopen(argv[1],"wb");
    assert(f&&write_png(f,pixels.data(),json));
    assert(std::fclose(f)==0);
    std::vector<uint32_t> decoded(width*height);
    f=std::fopen(argv[1],"rb");
    assert(f&&read_preview(f,decoded.data()));
    std::fclose(f);
    for(size_t i=0;i<pixels.size();++i)assert(decoded[i]==(pixels[i]|0xff000000));
    if(argc==3){
        std::vector<ui::Row> rows={{id,"Car shadow flickers in turns","RACE"},
                                   {"20261224-160157-235344-0","Black outlines around buttons","MENU"},
                                   {"20261223-120123-987116-0","Glare shows through the car body","RACE"}};
        ui::panel({pixels.data(),width,height},rows,0,false,false);
        f=std::fopen(argv[2],"wb");
        assert(f&&write_png(f,pixels.data(),"{}"));
        std::fclose(f);
    }
}
