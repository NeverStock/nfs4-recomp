// Host regression test for the Switch output cadence and ADPCM wrap.
#ifndef __SWITCH__
#define __SWITCH__
#endif
#include "../vita/audio_output.hpp"
#include "../vita/audio_stream.hpp"
#include <cassert>
#include <cstdio>

int main(){
    using namespace nfs4vita::audio;
    static_assert(Output::input==441 && Output::frames==480);
    Output out{};
    int16_t source[2*Output::input];
    int total=0;
    // A continuous ramp makes an off-by-one across periods observable.
    for(int period=0;period<60;++period){
        auto data=out.period(false,source,[&](int16_t* samples,int frames){
            for(int i=0;i<frames;++i){
                samples[i*2]=++total;
                samples[i*2+1]=-total;
            }
        });
        for(int i=0;i<Output::frames;++i){
            int value=(period*Output::frames+i)*147/160;
            assert(data[i].left==value && data[i].right==-value);
        }
    }
    assert(total==26460);
    StreamRing ring{};
    StreamStats stats{};
    constexpr unsigned base=0x1000;
    for(unsigned sectors:{20u,24u}){
        const unsigned bytes=sectors*StreamRing::sector,blocks=bytes/16;
        assert(ring.select(base,bytes));
        for(unsigned i=0;i<blocks*3;++i){
            const unsigned next=base+16*((i+1)%blocks);
            // A backwards timer correction cannot cause a false wrap.
            const unsigned estimate=((i+blocks-2)%blocks)*28;
            assert(ring.playing_position(next,blocks*28,estimate,stats)==(i%blocks)*28);
        }
        assert(ring.playing_position(base,0,42,stats)==42);
        assert(ring.playing_position(base+bytes,blocks*28,42,stats)==42);
    }
    puts("PASS Switch resampling, signed stereo continuity and ring positions");
}
