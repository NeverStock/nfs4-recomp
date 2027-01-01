#pragma once
#include "frame_timing.hpp"
#include <cstddef>
#include <cstring>

namespace nfs4::graphics {
// Look up the adjacent ticks once per displayed scene. Reuse that pair for
// cameras, chassis, contacts and motion of every other car in the view.
struct PresentationClock : FramePhase {
    std::uint32_t last=0;
    bool valid=false;
    struct Interval {
        unsigned back=0;
        std::uint32_t newer=0,older=0;
        float distance=0,weight=0;
    } interval;
    std::uint32_t prior=0,previous=0;

    void reset(){valid=false;Cut();}
    bool advance(std::uint32_t tick,float ticksPerFrame){
        const auto elapsed=tick-last;
        const bool continuous=valid&&elapsed>=1&&elapsed<=3;
        valid=true;
        if(!continuous){
            last=prior=previous=tick;
            Cut();
            return false;
        }
        Follow(float(elapsed),ticksPerFrame);
        // lag is bounded by three ticks. Subtract actual spans, not frame
        // numbers. The unsigned differences also work across clock wrap.
        const std::uint32_t ticks[]={tick,last,prior,previous};
        previous=prior;
        prior=last;
        last=tick;
        float distance=lag;
        for(unsigned i=0;i<3;++i){
            const auto span=ticks[i]-ticks[i+1];
            if(distance<float(span)){
                interval={i,ticks[i],ticks[i+1],distance,FrameTiming::Fraction(distance,float(span))};
                return true;
            }
            distance-=float(span);
        }
        interval={3,ticks[3],ticks[3],0,0};
        return true;
    }
};

template<std::size_t N> struct PoseHistory {
    struct Sample {std::uint32_t tick; std::int32_t values[N];};
    Sample samples[4]{};
    unsigned head=0,count=0;

    void reset(){count=0;}
    const std::int32_t* latest() const{return count?samples[head].values:nullptr;}

    void sample(const PresentationClock& clock,const std::int32_t* raw,std::int32_t* out){
        sample(clock.last,clock.lag,raw,out,&clock.interval);
    }
    void sample(std::uint32_t tick,float lag,const std::int32_t* raw,std::int32_t* out,
                const PresentationClock::Interval* interval=nullptr){
        const auto dt=tick-samples[head].tick;
        if(!dt||dt>3)reset();
        head=(head+1)&3;
        auto& now=samples[head];
        now.tick=tick;
        std::memcpy(now.values,raw,sizeof(now.values));
        if(count<4)++count;
        if(lag<=0||count==1){
            std::memcpy(out,now.values,sizeof(now.values));
            return;
        }
        if(interval&&interval->back+1<count){
            const unsigned index=head-interval->back;
            const Sample& newer=samples[index&3];
            const Sample& older=samples[(index-1)&3];
            if(newer.tick==interval->newer&&older.tick==interval->older){
                blend(newer,older,interval->distance,interval->weight,out);
                return;
            }
        }

        // A newly spawned vehicle, secondary view or more densely sampled
        // track may have different endpoints. Use the same display instant.
        const Sample* right=&now;
        for(unsigned back=1;back<count&&lag>0;++back){
            const Sample& left=samples[(head-back)&3];
            const auto span=right->tick-left.tick;
            if(lag<float(span)){
                blend(*right,left,lag,FrameTiming::Fraction(lag,float(span)),out);
                return;
            }
            lag-=float(span);
            right=&left;
        }
        std::memcpy(out,right->values,sizeof(now.values));
    }
private:
    static void blend(const Sample& right,const Sample& left,float distance,float weight,std::int32_t* out){
        for(std::size_t i=0;i<N;++i){
            const auto v=right.values[i];
            const auto delta=std::int64_t(left.values[i])-v;
            // Interpolate the difference, never the absolute 16.16
            // coordinates. This preserves low bits far from origin.
            if(delta>=-16777216&&delta<=16777216)
                out[i]=v+std::int32_t(float(std::int32_t(delta))*weight);
            else
                out[i]=std::int32_t(v+std::int64_t(double(delta)*distance/(right.tick-left.tick)));
        }
    }
};
} // namespace nfs4::graphics
