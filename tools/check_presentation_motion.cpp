// c++ -std=c++17 -O2 tools/check_presentation_motion.cpp -o check-motion
#include "../shared/graphics/presentation_clock.hpp"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>

namespace {
using nfs4::graphics::PoseHistory;
using nfs4::graphics::PresentationClock;
using nfs4::graphics::FrameSchedule;
using nfs4::graphics::FrameTiming;
using Tick=std::uint32_t;
using Word=std::int32_t;
constexpr Tick last=std::numeric_limits<Tick>::max();

void check(bool ok,const char* detail){
    if(!ok){
        std::fprintf(stderr,"Presentation motion failed: %s\n",detail);
        std::exit(1);
    }
}

// Reference each published pose to the absolute tick number. In particular
// 64 -> 60 has a zero-output tick and 64 -> 320 has five poses per tick.
void queuedCadence(){
    FrameSchedule clock;
    float weights[FrameTiming::MaxDisplayFrames]{};
    for(int source:{24,30,50,60,64})for(int target:{10,30,50,60,64,72,90,120,144,165,240,300,320}){
        if(target>source*FrameTiming::MaxDisplayFrames)continue;
        std::int64_t displayed=0;
        for(int tick=1;tick<=source*65;++tick){
            const int count=clock.Advance(source,target,weights);
            check(displayed+count==std::int64_t(tick)*target/source,"wrong queued output count");
            for(int i=0;i<count;++i){
                const auto numerator=++displayed*source-std::int64_t(tick-1)*target;
                check(weights[i]==float(numerator)/target,"queued output time differs from absolute reference");
            }
        }
    }
    check(clock.Advance(0,60,weights)==1&&weights[0]==1,"invalid source fallback");
    check(clock.Advance(64,0,weights)==1&&weights[0]==1,"invalid display fallback");
    check(clock.Advance(24,320,weights)==FrameTiming::MaxDisplayFrames,"pose buffer bound");
    constexpr double slot=1000.0/320;
    for(int i=0;i<5;i++){
        check(FrameTiming::DuePose(i,5,i*slot,slot)==i,"on-time pose");
        check(FrameTiming::DuePose(i,5,(i+1)*slot,slot)==i,"boundary pose");
        check(FrameTiming::DuePose(i,5,(i+1)*slot+.001,slot)==std::min(i+1,4),"expired pose");
        check(FrameTiming::DuePose(i,5,70,slot)==4,"retain endpoint on stall");
    }
    check(FrameTiming::DuePose(0,5,13.5,slot)==4,"late acquisition");
    check(FrameTiming::DuePose(0,2,13.5,1000.0/120)==0,"keep fractional cadence");
    clock.Reset();
    check(clock.Advance(64,60,weights)==0&&!clock.RecoverLateSkip(22,weights)
          &&clock.RecoverLateSkip(14,weights)&&weights[0]==1,"deferred output recovery");
}

void discontinuities(){
    PresentationClock clock;
    auto advance=[&](Tick tick,bool continuous){
        check(clock.advance(tick,64.f/60)==continuous,"unexpected clock continuity");
        check(clock.lag>=0&&clock.lag<=3,"clock outside pose history");
        if(!continuous)check(clock.lag==0,"old phase after a cut");
    };
    advance(last-3,false);
    advance(last-2,true);
    advance(0,true);
    check(clock.lag>1,"lost three-tick burst across wrap");
    advance(0,false);
    advance(2,true);
    advance(6,false);
    advance(9,true);
    advance(7,false);
    advance(8,true);
    clock.reset();
    advance(9,false);
    for(Tick t=12;t<=300;t+=3)advance(t,true);
    for(Tick t=301;t<=500;++t)advance(t,true);

    PoseHistory<1> poses;
    auto pose=[&](Tick tick,float lag,Word raw,Word expected){
        Word out;
        poses.sample(tick,lag,&raw,&out);
        check(out==expected,"wrong pair of snapshots or stale history");
        check(poses.latest()&&*poses.latest()==raw,"interpolated output fed back into history");
    };
    // The four samples are intentionally non-linear. At lag 2.25 the
    // interval starts before the counter wrapped, three frames ago.
    pose(last-1,1,-100,-100);
    pose(last,0,-60,-60);
    pose(0,0,40,40);
    pose(1,2.25f,60,-70);
    pose(4,1.5f,120,90);
    pose(5,1,150,120);
    pose(5,.5f,700,700);
    pose(6,3,710,700);
    pose(4,.5f,-123,-123);
    pose(8,1,900,900);
    poses.reset();
    check(!poses.latest(),"reset retained a pose");
    pose(9,.5f,-80,-80);
}

void precision(){
    constexpr Word hi=std::numeric_limits<Word>::max(),lo=std::numeric_limits<Word>::min();
    PoseHistory<6> poses;
    const Word a[]={hi-3,lo+7,hi-128,lo+128,-3000,1000};
    const Word b[]={hi-3,lo+7,hi-112,lo+112,-1000,-3000};
    const Word mid[]={hi-3,lo+7,hi-120,lo+120,-2000,-1000};
    Word out[6];
    poses.sample(42,0,a,out);
    poses.sample(44,1,b,out);
    check(std::memcmp(out,mid,sizeof(mid))==0,"subpixel precision near signed limits");
    for(Tick t=45;t<200;++t){
        poses.sample(t,.75f,b,out);
        check(std::memcmp(out,b,sizeof(b))==0,"stationary pose moved");
    }
    // A teleport should normally be cut by the caller. Even for an
    // unfiltered input the signed difference may require 33 bits.
    PoseHistory<2> wide;
    const Word left[]={lo+1,hi-511},right[]={hi-511,lo+1};
    wide.sample(0,0,left,out);
    wide.sample(3,1,right,out);
    for(int i=0;i<2;++i){
        const auto expected=right[i]+(std::int64_t(left[i])-right[i])/3;
        check(std::abs(std::int64_t(out[i])-expected)<=1,"large coordinate delta rounded before division");
    }
}

void cadence(unsigned ticks,unsigned refresh){
    constexpr int stride=16384,offset=912345;
    constexpr unsigned frames=4096,warmup=480;
    const double step=double(ticks)/refresh;
    PresentationClock clock;
    PoseHistory<3> camera;
    PoseHistory<1> car;
    Word previous=0;
    double peak=0,squares=0;
    unsigned doubles=0;
    Tick prior=0;
    for(unsigned i=0;i<=frames;++i){
        // Same path sampled at every simulation tick for the car, but
        // only once per displayed frame for the camera. Cross tick zero.
        const Tick tick=(i*ticks+refresh/3)/refresh;
        const Tick id=last-800+tick;
        const Word x=Word(tick)*stride;
        if(tick-prior==2){
            const Word middle=x-stride+offset;
            Word ignored;
            car.sample(id-1,0,&middle,&ignored);
            ++doubles;
        }
        prior=tick;
        check(clock.advance(id,float(step))==(i!=0),"cut during steady driving");
        const Word raw[]={x,-x,123456789},body=x+offset;
        Word view[3],vehicle;
        camera.sample(clock,raw,view);
        car.sample(clock,&body,&vehicle);
        check(view[0]==-view[1]&&view[2]==raw[2],"asymmetric motion or static axis drift");
        check(std::abs(vehicle-view[0]-offset)<=1,"camera and car out of phase");
        if(i>warmup){
            const double error=double(view[0]-previous)/stride-step;
            peak=std::max(peak,std::abs(error));
            squares+=error*error;
        }
        previous=view[0];
    }
    const double rms=std::sqrt(squares/(frames-warmup));
    std::printf("64 -> %.4f Hz: %u double steps, peak %.5f, RMS %.5f ticks\n",
                64/step,doubles,peak,rms);
    check(doubles>250&&peak<.012&&rms<.007,"uneven displacement at fixed speed");
}
void pressure(unsigned fps){
    constexpr int stride=65536;
    constexpr float normal=64.f*1.001f/60.f;
    PresentationClock clock;
    PoseHistory<1> poses;
    Word prev=0;
    float peak=0,normalPeak=0;
    unsigned large=0;
    double t=0;
    for(unsigned i=0;i<2000;++i){
        const bool heavy=i>=300&&i<1300;
        t+=heavy?64./fps:normal;
        const Tick tick=Tick(t);
        const Word raw=Word(tick)*stride;
        Word shown=0;
        clock.advance(tick,normal);
        poses.sample(clock,&raw,&shown);
        const float speed=float(shown-prev)/stride;
        check(shown<=raw&&shown>=prev,"overshoot or backward movement");
        if(i>400&&heavy){
            peak=std::max(peak,std::abs(speed-64.f/fps));
            if(std::abs(speed-64.f/fps)>.30f)++large;
        }
        if(i>1700)normalPeak=std::max(normalPeak,std::abs(speed-normal));
        prev=shown;
    }
    std::printf("60 -> %u -> 60, peak deviation %.4f ticks, large deviations %u, recovered %.4f\n",fps,peak,large,normalPeak);
    check(!large&&normalPeak<.012f,"history saturation or drift after sustained overload");
}
void compareIntervals(){
    PresentationClock clock;
    PoseHistory<4> cached[3],searched[3];
    Tick t=last-90,seed=37;
    for(unsigned i=0;i<50000;i++){
        seed=seed*1664525u+1013904223u;
        const Tick dt=i%473==0?5:i%251==0?0:1+(seed>>30)%3;
        t+=dt;
        clock.advance(t,64.f*1.001f/60.f);
        if(i%373==0)clock.Cut();
        for(unsigned id=0;id<3;id++){
            // A full history, a sporadically visible car and an extra
            // simulation sample between two visible frames.
            if(id==1&&i%11==0)continue;
            Word raw[]={Word(i*413u),Word(seed),Word(seed>>17),-81};
            Word a[4],b[4];
            if(id==2&&dt==2){
                cached[id].sample(t-1,0,raw,a);
                searched[id].sample(t-1,0,raw,b);
            }
            cached[id].sample(clock,raw,a);
            searched[id].sample(t,clock.lag,raw,b);
            check(std::memcmp(a,b,sizeof(a))==0,"cached interval differs from tick search");
        }
    }
}
} // namespace

int main(){
    queuedCadence();
    discontinuities();
    compareIntervals();
    cadence(64,60);
    cadence(6400,5994);
    cadence(64*1001,60000);
    precision();
    for(unsigned fps:{56u,50u,47u,40u,38u,33u})pressure(fps);
    std::puts("Presentation motion checks passed.");
}
