#include "precision.hpp"
#include "platform.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace nfs4vita::PgxpGpu {
// Reuse storage for projected vertices across frames. A projection pass often
// revisits the same screen cell before the game consumes its ordering table.
struct Cell {
    PgxpValue first;
    unsigned key,next,count,extra;
    bool ambiguous;
};
struct Bucket {unsigned epoch=0,first=0;};
static std::array<Bucket,8192> buckets{};
static std::vector<Cell> cells;
static std::vector<std::array<PgxpValue,3>> alternates;
constexpr unsigned max_cells=32768;
static unsigned epoch=1,used=0,extra_used=0;
static bool reported_full=false;
static bool reading=false;
// Most race polygons carry precise vertices at their packet addresses. Record
// the ordered fallback history sequentially, then index it only if a draw needs it.
constexpr unsigned history_size=12288;
static std::array<unsigned,history_size> history_keys;
static std::array<PgxpValue,history_size> history_values;
static std::array<unsigned,8> queried_keys;
static unsigned query_count=0;
static unsigned history_count=0;
static bool indexed=false;
void Reset(){
    used=extra_used=history_count=query_count=0;reading=indexed=false;
    if(!++epoch){buckets.fill({});epoch=1;}
}
static Cell *cell_for(unsigned key,bool create){
    unsigned hash=key*0x9e3779b9u;
    auto& bucket=buckets[(hash^(hash>>16))&(buckets.size()-1)];
    unsigned first=bucket.epoch==epoch?bucket.first:0;
    for(unsigned i=first;i;i=cells[i-1].next)if(cells[i-1].key==key)return &cells[i-1];
    if(!create)return nullptr;
    if(used==max_cells){
        if(!reported_full){log_line("Projection pass exceeded %u distinct screen cells",max_cells);reported_full=true;}
        return nullptr;
    }
    if(used==cells.size())cells.emplace_back();
    auto& cell=cells[used++];
    cell.key=key;cell.next=first;cell.count=0;cell.ambiguous=false;
    bucket={epoch,used};
    return &cell;
}
static bool same(const PgxpValue& a,const PgxpValue& b) {
    return a.X==b.X&&a.Y==b.Y&&a.Z==b.Z&&a.DepthOwner==b.DepthOwner&&
           a.WorldDepthScale==b.WorldDepthScale&&a.WorldDepthBias==b.WorldDepthBias&&a.SurfaceDecal==b.SurfaceDecal;
}
static void insert(unsigned key,const PgxpValue& v){
    auto* cell=cell_for(key,true);
    if(!cell)return;
    auto& c=*cell;
    if(!c.count){c.first=v;c.count=1;return;}
    if(c.ambiguous||same(c.first,v))return;
    if(c.count==1){
        if(extra_used==alternates.size())alternates.emplace_back();
        c.extra=extra_used++;
    }
    auto& other=alternates[c.extra];
    for(unsigned i=0;i<c.count-1;++i)if(same(other[i],v))return;
    if(c.count==4)c.ambiguous=true;
    else{other[c.count-1]=v;++c.count;}
}
static void index_history(){
    if(indexed)return;
    for(unsigned i=0;i<history_count;++i)insert(history_keys[i],history_values[i]);
    history_count=0;indexed=true;
}
static void index_key(unsigned key){
    if(indexed||!history_count)return;
    for(unsigned i=0;i<query_count;++i)if(queried_keys[i]==key)return;
    if(query_count==queried_keys.size()){index_history();return;}
    queried_keys[query_count++]=key;
    for(unsigned i=0;i<history_count;++i)if(history_keys[i]==key)insert(key,history_values[i]);
}
void CacheVertex(int x,int y,const PgxpValue& v){
    if(!Display_RaceActive&&!Display_MenuModelFrame)return;
    if(reading)Reset();
    if(x< -1024||y< -1024||x>=1024||y>=1024)return;
    const auto key=(u32(u16(y))<<16)|u16(x);
    if(!indexed&&history_count<history_size){
        history_keys[history_count]=key;history_values[history_count++]=v;return;
    }
    index_history();insert(key,v);
}
static u32 distance(u32 a,u32 b){return std::min(a-b,b-a);}
bool TryGetVertex(u32 packed,u32 hint,bool has_hint,PgxpValue& out) {
    u32 best=0xffffffffu;bool tied=false,found=false;
    auto consider=[&](const PgxpValue& v){
        u32 d=has_hint?distance(v.Count,hint):0;
        if(!found || d<best){out=v;found=true;tied=false;best=d;}
        else if(d==best && (!same(out,v)||out.Transform!=v.Transform))tied=true;
    };
    for(auto p:{&PgxpGte::screen(2),&PgxpGte::screen(1),&PgxpGte::screen(0)})
        if(p->Value==packed && (p->Flags&0x101)==0x101 && std::isfinite(p->X) && std::isfinite(p->Y))consider(*p);
    if(found&&!tied&&best<=1024)return true;
    reading=true;index_key(packed);
    const auto *cell=cell_for(packed,false);
    if(!cell||cell->ambiguous)return false;
    const auto& c=*cell;
    if(c.count==1){out=c.first;return true;}
    if(!has_hint)return false;
    found=tied=false;
    consider(c.first);
    for(unsigned i=0;i<c.count-1;++i)consider(alternates[c.extra][i]);
    return found&&!tied&&best<=1024;
}
}

namespace nfs4vita { void ResetProjectionPass(){PgxpGpu::Reset();} }
