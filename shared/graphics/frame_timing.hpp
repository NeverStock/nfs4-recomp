#pragma once
#include <algorithm>
#include <cstdint>

namespace nfs4::graphics {
// Compiled as C++ and emitted as value types in the .NET renderer. This
// file never reads a timer, sleeps, allocates, or touches a scene object.
// An output time is a distance through a pair of simulation snapshots.
// Select it once for the entire view, including its vehicle transforms.
struct FrameTiming {
    static constexpr int RaceHz=64;
    static constexpr int MaxDisplayFrames=8;
    static constexpr double ComposeReserveMs=5.5;

    // Distance is measured from the supplied base endpoint. A queued scene
    // blends forward from the old pose. Fixed-point histories blend back
    // from the new pose to retain their low bits at large world coordinates.
    static float Fraction(float distance,float span){
        return distance<=0.f?0.f:distance>=span?1.f:distance/span;
    }

    static double FirstBudget(double interval,double elapsed,double requested){
        return interval>0 && elapsed>=0
            ? std::min(requested,std::max(0.0,interval-elapsed)) : requested;
    }

    // Apply the same bounded phase correction in the caller's units.
    // Keep the float specialization on ARM, without widening to double.
    template<class Real>
    static Real PhaseStep(Real error,Real response,Real bound){
        return std::clamp(error*response,-bound,bound);
    }

    static double AlignFirstPose(double deadline,double period,double debt,double age,double weight){
        double error=weight*(1000.0/RaceHz)+.5-(age-debt);
        return deadline+PhaseStep(error,1.0/32,period/32);
    }

    static int DuePose(int index,int count,double elapsed,double period){
        if(index<0 || index>=count-1 || count<3 || period<=0)return index;
        // At high ratios a blocked swap can consume several output slots.
        // Retire only fully expired slots. Always keep the last sample for
        // the source frame and never predict a future simulation tick.
        if(count>=4){
            if(elapsed<=(index+1)*period)return index;
            if(elapsed>=(count-1)*period)return count-1;
            return (int)(elapsed/period);
        }
        if(index==0 || elapsed<=(index+.75)*period)return index;
        return std::min(count-1,(int)(elapsed/period+.25));
    }

    // Repay at most 1/16 period per swap. Discard the old time base after
    // a real discontinuity instead of presenting several frames at once.
    static double NextDeadline(double deadline,double actual,double period,double& debt){
        double late=std::max(0.0,actual-deadline);
        if(late>1.75*period){
            debt=0;
            return actual+period;
        }
        double correction=std::min(period/16,debt+late);
        debt=std::min(1.75*period,debt+late-correction);
        return deadline+period+late-correction;
    }
};

// When all ticks are published, one source interval can produce zero or
// several outputs. Keep only the unconsumed portion in integer rate units.
// This is exact across long runs, including non-integer refresh ratios.
struct FrameSchedule {
    std::int64_t pending=0;
    int source=0,target=0,deferred=0;
    double firstLead=0;

    void Reset(){
        pending=0;
        source=target=deferred=0;
        firstLead=0;
    }
    int Advance(int sourceRate,int targetRate,float* weights){
        if(sourceRate<=0 || targetRate<=0){
            Reset();
            weights[0]=1.f;
            return 1;
        }
        if(source!=sourceRate || target!=targetRate){
            pending=deferred=0;
            source=sourceRate;
            target=targetRate;
        }
        // At most eight subtractions. The common zero/one-output cases
        // need no 64-bit integer divide or per-pose state writes.
        std::int64_t remaining=pending+targetRate;
        int count=0;
        while(remaining>=sourceRate && count<FrameTiming::MaxDisplayFrames){
            remaining-=sourceRate;
            weights[count++]=FrameTiming::Fraction((float)(targetRate-remaining),(float)targetRate);
        }
        pending=remaining;
        return count;
    }

    // Only defer skipping a tick if the producer is actually catching up.
    bool RecoverLateSkip(double lead,float* weights){
        if(target<=0 || target>=source)return false;
        double period=1000.0/source;
        double gain=1000.0/target-period;
        if(deferred==0)firstLead=lead;
        double expected=deferred*gain;
        if(lead>=period+FrameTiming::ComposeReserveMs || expected>=period ||
           (expected>=period*.5 && lead-firstLead<expected*.5)){
            deferred=0;
            return false;
        }
        ++deferred;
        pending=0;
        weights[0]=1.f;
        return true;
    }
};

// When a display callback drives sampling, several ticks can have passed
// without an intermediate snapshot. Never fabricate or replay those ticks.
// Follow the observed phase and leave room in the four-pose history.
struct FramePhase {
    float lag=0.f,catchup=0.f;
    void Cut(){lag=catchup=0.f;}
    void Follow(float elapsed,float ticksPerFrame){
        float correction=FrameTiming::PhaseStep(lag-.85f,1.f/64.f,.025f);
        float pressure=lag-1.5f;
        float next=lag+elapsed-ticksPerFrame-correction;
        if(pressure>0 || catchup>0){
            next-=catchup+.24f*std::max(pressure,0.f);
            catchup=std::clamp(catchup+.047f*pressure,0.f,.95f);
            if(next>2.5f)next-=.4f*(next-2.5f);
        }
        lag=std::clamp(next,0.f,3.f);
        if(lag==0)catchup=0.f;
    }
};
} // namespace nfs4::graphics
