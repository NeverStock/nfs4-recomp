// c++ -std=c++17 -O2 tools/check_grid_detail.cpp -o grid-check
#include "../vita/grid_detail.hpp"
#include <cassert>
#include <cstdio>

int main(){
    nfs4vita::GridDetail grid;
    auto observe=[&](float distance,unsigned count,unsigned owner=100){
        grid.begin();
        grid.observe(0,owner,0,distance*64);
        for(unsigned i=1;i<count;++i)grid.observe(i,100+i,15,23*64);
        grid.finish();
    };
    observe(22,3);
    assert(!grid.active()&&grid.detail(100,0)==0);
    observe(7,4);
    assert(grid.active()&&grid.detail(100,0)==0);
    assert(grid.detail(101,1)==3&&grid.detail(102,2)==3);
    assert(grid.detail(103,3)==3&&grid.detail(103,65535)==65535);
    assert(grid.detail(999,1)==1);
    observe(12,3);
    assert(grid.active()&&grid.detail(100,0)==2);
    observe(10,3);
    assert(grid.detail(100,0)==2);
    observe(8,3);
    assert(grid.detail(100,0)==0);
    observe(21,4);
    assert(grid.detail(100,0)==3);
    observe(19,4);
    assert(grid.detail(100,1)==3);
    observe(19,4,200);
    assert(grid.detail(100,0)==0&&grid.detail(200,1)==2);
    observe(23,2);
    assert(!grid.active()&&grid.detail(101,1)==1);
    grid.begin();
    for(unsigned i=0;i<16;++i)grid.observe(i,100+i,i&1?0:8000,i&1?-170:1600);
    grid.finish();
    assert(!grid.active()&&!grid.nearby);
    for(unsigned i=0;i<100000;++i){
        observe(0.01f*(i%6500),i%17);
        const unsigned level=i%5;
        const auto result=grid.detail(100,level);
        assert(result>=level&&(result==level||result<=3));
        if(!grid.active()||i%6500<900)assert(result==level);
    }
    puts("PASS grid density, distance hysteresis, vehicle replacement and visibility guards");
}
