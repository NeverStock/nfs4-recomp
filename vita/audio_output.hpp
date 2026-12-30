#pragma once
#include <algorithm>
#include <cstdint>
#include <cstring>

namespace nfs4vita::audio {
// A period contains an integer number of frames at both rates. Each
// interpolation starts with the final source frame of the previous period.
struct Output {
#ifdef __SWITCH__
    // Two 5 ms audio quanta, with no fractional source samples.
    static constexpr int input=441, frames=480, rate=48000;
#else
    static constexpr int input=294, frames=320, rate=48000;
#endif
    static_assert(input*rate==frames*44100);
    struct Stereo { int16_t left,right; };
    static_assert(sizeof(Stereo)==4);
    Stereo prior{};
    alignas(64) Stereo buffers[2][frames]{};
    unsigned next=0;
    bool held=false;
    // The hardware port must keep receiving buffers while a modal editor
    // owns the game thread. Never move a voice, ADPCM predictor or XA read
    // pointer while its producer is stopped. Keep the resampler phase too.
    template<class Mix>
    const Stereo* period(bool pause,int16_t* source,Mix mix){
        constexpr int ramp=frames/2;
        auto* dest=buffers[next];
        if(pause){
            next^=1;
            std::memset(dest,0,sizeof(buffers[0]));
            if(!held){
                const auto last=buffers[next][frames-1];
                for(int i=0;i<ramp;++i){
                    dest[i]={int16_t(last.left*(ramp-i-1)/ramp),
                             int16_t(last.right*(ramp-i-1)/ramp)};
                }
            }
            held=true;
        }else{
            mix(source,input);
            prepare(source);
            if(held)for(int i=0;i<ramp;++i){
                dest[i].left=int16_t(dest[i].left*(i+1)/ramp);
                dest[i].right=int16_t(dest[i].right*(i+1)/ramp);
            }
            held=false;
        }
        return dest;
    }
    const Stereo* prepare(const int16_t* source){
        auto* dest=buffers[next];
        next^=1;
        for(int i=0;i<frames;++i){
            const int position=i*147,index=position/160,fraction=position%160;
            auto interpolate=[&](int channel,int previous){
                const int a=index?source[(index-1)*2+channel]:previous;
                const int b=source[index*2+channel];
                return int16_t(a+((b-a)*fraction)/160);
            };
            dest[i]={interpolate(0,prior.left),interpolate(1,prior.right)};
        }
        prior={source[2*input-2],source[2*input-1]};
        return dest;
    }
};

struct VoiceEvents {
    unsigned starts=0,stops=0,restarts=0,stopWhileStarting=0;
    // The high register only addresses voices 16..23. Count requests
    // immediately before WriteReg applies the SPU's pending-key rules.
    void write(unsigned offset,unsigned value,unsigned pending){
        if(offset<0x188||offset>0x18e||(offset&1))return;
        const unsigned mask=(offset&2)?((value&255)<<16):(value&65535);
        (offset&4?stops:starts)+=__builtin_popcount(mask);
        (offset&4?stopWhileStarting:restarts)+=__builtin_popcount(mask&pending);
    }
};

struct OutputWindow {
    unsigned periods=0,elapsed=0,maxGap=0,maxMix=0,late=0,overruns=0,empty=0,errors=0;
    unsigned silent=0,repeated=0,paused=0;
    void inspect(const Output::Stereo* data,const Output::Stereo* preceding){
        for(int i=0;i<Output::frames;++i){
            if(data[i].left||data[i].right){
                repeated+=std::memcmp(data,preceding,sizeof(Output::Stereo)*Output::frames)==0;
                return;
            }
        }
        ++silent;
    }
    static constexpr unsigned window=750; // 5 s at 150 submissions/s
    // Subtract adjacent unsigned us timestamps so clock wrap is harmless.
    void record(unsigned gap,unsigned mix,int remaining){
        ++periods;
        elapsed+=gap;
        maxGap=std::max(maxGap,gap);
        maxMix=std::max(maxMix,mix);
        late+=gap>10000;
        overruns+=mix>6667;
        empty+=remaining==0;
        errors+=remaining<0;
    }
};
}
