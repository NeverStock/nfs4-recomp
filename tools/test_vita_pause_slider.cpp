#include "../vita/pause_slider.hpp"
#include <cassert>
#include <cstdio>

using namespace nfs4vita;

// Use different phases for input sampling and the pause menu. The game
// can issue several polls in one field, including just after release.
static unsigned presses(unsigned dpad,unsigned duration,unsigned stride,unsigned phase){
    PauseSliderInput input{};
    unsigned count=0;
    for(unsigned t=0;t<duration+24;++t){
        input.sample(t<duration?dpad:0,t);
        if(t%stride!=phase)continue;
        const unsigned key=input.poll(t);
        if(key){
            assert(key==(dpad==0x80?input.left:input.right));
            ++count;
        }
        assert(!input.poll(t));
    }
    return count;
}
int main(){
    PauseInput menu{};
    menu.sample(0x40,10);
    menu.sample(0,11);
    assert(menu.direction(0,false,12)==0);
    assert(menu.direction(0,false,13)==0x400);
    assert(menu.direction(0,false,13)==0);
    menu.sample(0x80,14);
    assert(menu.direction(0,true,14)==0x800);
    assert(menu.direction(0x800,true,15)==0);
    assert(menu.target(85,127,false)==77);
    assert(menu.target(77,127,true)==85);
    assert(menu.direction(0x200,true,16)==0x200);
    menu.sample(0x80,55);
    assert(menu.direction(0,true,55)==0);
    menu.sample(0,56);
    menu.sample(0x20,57);
    assert(menu.direction(0,true,57)==0x1000);
    for(unsigned value=0;value<=127;++value){
        PauseSliderScale scale;
        const unsigned cell=value*15/127;
        const auto down=scale.target(value,127,false);
        const auto up=scale.target(value,127,true);
        assert(down*15/127==(cell?cell-1:0));
        assert(up*15/127==(cell<15?cell+1:15));
        if(cell)assert(scale.target(down,127,true)==value);
        if(cell<15)assert(scale.target(up,127,false)==value);
    }
    PauseSliderScale scale;
    assert(scale.target(85,127,false)==77);
    assert(scale.target(85,127,true)==94);
    assert(!scale.target(0,0,true));
    for(unsigned stride=1;stride<=8;++stride){
        for(unsigned phase=0;phase<stride;++phase){
            for(unsigned duration=1;duration<=144;++duration){
                unsigned expected=1+(duration>20?1+(duration-21)/8:0);
                assert(presses(0x80,duration,stride,phase)==expected);
                assert(presses(0x20,duration,stride,phase)==expected);
            }
        }
    }
    PauseSliderInput input{};
    input.sample(0x80,0);
    input.sample(0x20,1);
    assert(input.poll(1)==input.right);
    input.sample(0xa0,2);
    assert(!input.poll(2));
    input.sample(0x80,3);
    input.cancel();
    input.sample(0x80,50);
    assert(!input.poll(50));
    input.sample(0,51);
    input.sample(0x80,0xfffffff8u);
    assert(input.poll(0xfffffff8u)==input.left);
    input.sample(0x80,12);
    assert(input.poll(12)==input.left);
    input.sample(0x80,120);
    assert(input.poll(120)==input.left);
    assert(!input.poll(120));
    std::puts("Pause slider tests passed");
}
