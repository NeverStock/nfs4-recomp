// Use the generated handheld headers in the include path.
// c++ -std=c++17 -O2 -DNFS4_DIRECT_DRAWS -I<generated> -Ivita \
//     tools/check_tyre_draws.cpp vita/memory.cpp -o check_tyre_draws
#include "../vita/direct_draw.cpp"
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <random>

namespace nfs4vita {
bool Display_RaceActive=true,Display_MenuModelFrame=false;
struct Record {
    Vertex points[4];
    Style state;
};
std::vector<Record> records;
void select_overlay(Overlay){std::abort();}
u32 Gte_Read(int){std::abort();}
void graphics_target(int,int,int,int){}
void log_line(const char*,...){}
[[noreturn]] void unavailable(const char*,u32){std::abort();}
void submit_race_scene(int,Memory&,unsigned,unsigned){}
bool graphics_draw(const Vertex* v,int n,const Style& s,u32,bool){
    assert(n==4);
    records.push_back({{v[0],v[1],v[2],v[3]},s});
    return true;
}
struct Bus final : Memory::Bus {
    u32 read(u32,unsigned)override{std::abort();}
    void write(u32,unsigned,u32)override{std::abort();}
};
namespace direct {
static bool matches(const Record& a,const Record& b){
    const auto& s=a.state;
    const auto& t=b.state;
    if(s.page!=t.page||s.clut!=t.clut||s.semi!=t.semi||s.tex!=t.tex||s.raw!=t.raw||
       s.um!=t.um||s.vm!=t.vm||s.l!=t.l||s.r!=t.r||s.anchor!=t.anchor)return false;
    for(unsigned i=0;i<4;++i){
        const auto& x=a.points[i];
        const auto& y=b.points[i];
        if(x.x!=y.x||x.y!=y.y||x.q!=y.q||x.inv_depth!=y.inv_depth||x.r!=y.r||
           x.g!=y.g||x.b!=y.b||x.u!=y.u||x.v!=y.v||x.decal!=y.decal||x.owner!=y.owner)return false;
    }
    return true;
}
static Draw expand(const TyreQuad& q){
    Draw d;
    d.after=true;
    d.state.semi=true;
    texture(d,q.clut,q.page);
    for(unsigned i=0;i<4;++i){
        d.v[i]=q.point[i].make();
        SetColor(d.v[i],q.color[i/2]);
        d.v[i].u=u8(q.uv[i]);d.v[i].v=u8(q.uv[i]>>8);
    }
    return d;
}
void test(){
    static Bus bus;
    static Memory mem(bus);
    constexpr u32 base=0x12000,group=0x13000;
    std::mt19937 rng(572);
    Style clip{};
    clip.l=320;clip.r=639;clip.t=240;clip.b=479;
    clip.ox=480;clip.oy=360;clip.page=0x800;
    auto check=[&](int n,bool nested){
        std::vector<TyreQuad> segments(n);
        for(auto& q:segments){
            for(auto& c:q.color)c=rng();
            for(auto& uv:q.uv)uv=u16(rng());
            q.page=u16(rng());q.clut=u16(rng());
            for(auto& p:q.point)p={float(int(rng()%290)-145),float(int(rng()%220)-110),
                                    rng()%25?1.f/(2+rng()%1024):1.f,.001f};
        }
        auto render=[&](bool compact){
            records.clear();
            current=clip;
            BeginNativeFrame();
            PrepareNativePass(1,base,64);
            if(nested)PrepareNativeSubpass(group,64);
            mem.WriteU32(0x1f800000,nested?group:base);
            unsigned i=0;
            for(auto& q:segments){
                const u32 z=(i*7)%17;
                if(compact&&i%3)queue_tyre(mem,z,q);
                else queue(mem,expand(q),z,true);
                ++i;
            }
            if(nested)merge_group(group,base+4);
            submit_view(1,mem,false);
            assert(records.size()==segments.size());
        };
        render(false);
        const auto expected=records;
        const auto page=current.page;
        render(true);
        assert(current.page==page);
        for(int i=0;i<n;++i)assert(matches(records[i],expected[i]));
    };
    for(int n:{3,12,95,96,97,230,517,1033})for(bool nested:{false,true})check(n,nested);
    TyreQuad q{};
    q.page=0x1dd;
    for(auto& p:q.point)p={-200,0,.01f,.01f};
    current=clip;
    records.clear();submit_tyre(q,false);
    assert(records.empty()&&current.page==0x9dd);
    q.point[2].x=200;
    submit_tyre(q,false);
    assert(records.size()==1);
    unsigned rejected=0;
    for(int i=0;i<100000;++i){
        bool left=true,right=true,top=true,bottom=true;
        for(auto& p:q.point){
            p.x=float(int(rng()%2001)-1000);p.y=float(int(rng()%2001)-1000);
            left&=p.x<-160;right&=p.x>160;top&=p.y<-120;bottom&=p.y>120;
        }
        if(!outside_ground(q.point,clip))continue;
        ++rejected;
        assert(left||right||top||bottom);
    }
    assert(rejected>5000);
    std::printf("PASS mixed tyre passes, page inheritance and %u conservative rejects. Command bytes %zu -> %zu\n",
                rejected,sizeof(Draw),sizeof(TyreQuad));
}
}
}
int main(){nfs4vita::direct::test();}
