#include "../macos/MetalPass.hpp"
#include "../shared/graphics/command_rules.hpp"
#include <cassert>
#include <cstdio>
#include <vector>

struct Uniforms { int filter,blend,window[4],depth; };

int main(){
    using nfs4::graphics::CommandRules;
    static_assert(!CommandRules::Fits(32766,3,32767));
    static_assert(CommandRules::Fits(262141,3,262144));
    static_assert(!CommandRules::Fits(0xffffffffu,3,32767));
    static_assert(!CommandRules::SameScope(1,2,true,true,false,false,true));
    static_assert(!CommandRules::SameScope(1,1,true,true,false,false,false));
    Uniforms base{1,-1,{255,255,0,0},1};
    int single=0;
    encodePrimRanges(base,12,1,nullptr,0,[&](const auto& state,int first,int count,int wheel){
        assert(state.filter==1 && state.blend==-1 && first==0 && count==12 && wheel==1);
        ++single;
    });
    assert(single==1);
    std::vector<CarPass> passes;
    int end=0;
    for(int i=0;i<4096;i++){
        end+=3*(1+i%7);
        passes.push_back({end,i%2,(i>>1)&1,(i>>2)&1,(i>>3)&3,{255-i%32,63,i%128,i%64}});
    }
    int done=0,index=0;
    encodePrimRanges(base,end,0,passes.data(),int(passes.size()),[&](const auto& u,int first,int count,int wheel){
        const auto& p=passes[index++];
        assert(first==done && first+count==p.end && count>0 && count%3==0);
        assert(u.depth==1 && u.filter==p.filter && wheel==p.wheel);
        assert(u.blend==(p.transparent?p.blend:-1));
        for(int j=0;j<4;j++)assert(u.window[j]==p.window[j]);
        done+=count;
    });
    assert(done==end && index==4096 && base.window[0]==255 && base.blend==-1);
    std::puts("Single draw and 4096 ordered Metal ranges passed");
}
