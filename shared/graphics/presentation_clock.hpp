#pragma once
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace nfs4::graphics {
// The game advances in 1/64 s ticks. A display sample may span several
// ticks, including camera-only updates. Track time relative to the newest
// snapshot so that long races and unsigned counter wrap retain precision.
struct PresentationClock {
    float lag=0;
    std::uint32_t last=0;
    bool valid=false;
    void reset(){valid=false;lag=0;}
    bool advance(std::uint32_t tick,float ticksPerFrame){
        const auto elapsed=tick-last;
        last=tick;
        const bool continuous=valid&&elapsed>=1&&elapsed<=3;
        valid=true;
        if(!continuous){lag=0;return false;}
        // Follow the display cadence. Correct drift slowly instead of
        // snapping the display to each new burst of simulation updates.
        const float correction=std::clamp((lag-.85f)/64.f,-.025f,.025f);
        lag=std::clamp(lag+float(elapsed)-ticksPerFrame-correction,0.f,3.f);
        return true;
    }
};

template<std::size_t N> struct PoseHistory {
    struct Sample {std::uint32_t tick; std::int32_t values[N];};
    Sample samples[4]{};
    unsigned head=0,count=0;

    void reset(){count=0;}
    const std::int32_t* latest() const{return count?samples[head].values:nullptr;}
    void sample(std::uint32_t tick,float lag,const std::int32_t* raw,std::int32_t* out){
        const auto dt=tick-samples[head].tick;
        if(!dt||dt>3)reset();
        head=(head+1)&3;
        auto& now=samples[head];
        now.tick=tick;
        std::memcpy(now.values,raw,sizeof(now.values));
        if(count<4)++count;

        // Find the two *actual* captured ticks bracketing the display time.
        // Lag can exceed a tick after two bursts close together.
        const Sample* right=&now;
        for(unsigned back=1;back<count&&lag>0;++back){
            const Sample& left=samples[(head-back)&3];
            const auto span=right->tick-left.tick;
            if(lag<float(span)){
                const float weight=lag/float(span);
                for(std::size_t i=0;i<N;++i){
                    const auto v=right->values[i];
                    const auto delta=std::int64_t(left.values[i])-v;
                    // Interpolate the difference, never the absolute 16.16
                    // coordinates. This preserves low bits far from origin.
                    if(delta>=-16777216&&delta<=16777216)
                        out[i]=v+std::int32_t(float(std::int32_t(delta))*weight);
                    else
                        out[i]=std::int32_t(v+std::int64_t(double(delta)*lag/span));
                }
                return;
            }
            lag-=float(span);
            right=&left;
        }
        std::memcpy(out,right->values,sizeof(now.values));
    }
};
} // namespace nfs4::graphics
