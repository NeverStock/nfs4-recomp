#pragma once
#include "lan_effects.hpp"
#include "lan_stats.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace nfs4lan::motion {
using Word=std::uint32_t;
enum Field : unsigned {
    Frame, Input, Pedals, Steering, Position, Velocity=Position+3, Axes=Velocity+3,
    Rotation=Axes+9, Speed=Rotation+3, Effects, Progress=Effects+effects::Words,
    Finish, LapTime, Result=LapTime+4, Impact, Partner, Strength, OtherStrength, Point,
    Stats=Point+3, Words=Stats+stats::Words
};
struct State : std::array<Word,Words> {
    bool valid()const{
        const auto& s=*this;
        if(!s[Frame]||s[Frame]>10000000||s[Impact]>10000000||s[Partner]>=9||
           s[Steering]>255||s[Pedals]>0xffffff||s[Result]>3||
           !stats::valid(&s[Stats])||!effects::valid(&s[Effects]))return false;
        if(s[Finish]&&(s[Finish]>0x7fffffff||s[Result]!=2||s[Progress]>4))return false;
        for(int i=0;i<4;i++)if(s[LapTime+i]>s[Finish])return false;
        for(int i=0;i<3;i++){
            if(std::abs(int64_t(int32_t(s[Velocity+i])))>256*65536||
               std::abs(int64_t(int32_t(s[Rotation+i])))>32*65536)return false;
            for(int j=0;j<=i;j++){
                int64_t dot=0;
                for(int k=0;k<3;k++){
                    int a=int32_t(s[Axes+3*i+k]),b=int32_t(s[Axes+3*j+k]);
                    if(a>70000||a< -70000)return false;
                    dot+=int64_t(a)*b;
                }
                if(std::abs(dot-(i==j?int64_t(1)<<32:0))>(int64_t(1)<<30))return false;
            }
        }
        return std::abs(int64_t(int32_t(s[Speed])))<256*65536;
    }
    template<class Memory>
    void capture(Memory& m,Word car,Word frame){
        auto& s=*this;
        s[Frame]=frame;
        s[Pedals]=m.ReadU32(car+0x43c)&0xffffff;
        s[Steering]=m.ReadU32(car+0x44c)&255;
        for(unsigned i=0;i<6;i++)s[Position+i]=m.ReadU32(car+0xa0+i*4);
        for(unsigned i=0;i<12;i++)s[Axes+i]=m.ReadU32(car+0xf0+i*4);
        s[Speed]=m.ReadU32(car+0x420);
        effects::capture(m,car,&s[Effects]);
        stats::capture(m,car,&s[Stats]);
        s[Progress]=m.ReadU32(car+0x264);
        const Word result=m.ReadU32(car+0x390);
        s[Result]=result==2||result==3?result:0;
        s[Finish]=0;
        for(unsigned i=0;i<4;i++)s[LapTime+i]=0;
        if(result!=2||s[Progress]>4)return;
        const Word time=m.ReadU32(car+0x364);
        if(!time||time>0x7fffffff)return;
        s[Finish]=time;
        Word left=time;
        for(unsigned i=0;i<s[Progress];i++){
            const Word lap=i+1==s[Progress]?left:std::min(left,m.ReadU32(car+0x368+i*4));
            s[LapTime+i]=lap;left-=lap;
        }
    }
    template<class Memory>
    void write(Memory& m,Word car)const{
        const auto& s=*this;
        for(unsigned i=0;i<6;i++)m.WriteU32(car+0xa0+i*4,s[Position+i]);
        for(unsigned i=0;i<12;i++)m.WriteU32(car+0xf0+i*4,s[Axes+i]);
        m.WriteU32(car+0x420,s[Speed]);
    }
};

// Play on the simulation clock, independently of UDP delivery and display
// refresh. Keep individual samples even if poll() drains a whole burst.
// Never blend a reset, a long outage, or a host collision correction.
struct History {
    std::array<State,10> queue{};
    unsigned head=0,size=0;
    double cursor=0;
    const State& at(unsigned i)const{return queue[(head+i)%queue.size()];}
    const State& newest()const{return at(size-1);}
    void clear(){head=size=0;cursor=0;}
    void push(const State& s,bool sameLife=false){
        if(size){
            const auto& last=newest();
            if(s[Frame]<=last[Frame])return;
            const auto gap=s[Frame]-last[Frame];
            bool reset=gap>9||(!sameLife&&s[Impact]!=last[Impact]);
            for(unsigned i=0;i<3;i++){
                const auto dx=int64_t(int32_t(s[Position+i]))-int32_t(last[Position+i]);
                if(std::abs(dx)>int64_t(12*65536)*gap)reset=true;
            }
            if(reset)clear();
        }
        if(!size)cursor=double(s[Frame])-2;
        if(size==queue.size()){head=(head+1)%queue.size();--size;}
        queue[(head+size++)%queue.size()]=s;
    }
    bool sample(State& out){
        if(!size)return false;
        const double lag=newest()[Frame]-cursor;
        // Never catch up by consuming a burst of several frames at once.
        // The dead band also avoids turning ordinary jitter into speed wobble.
        const double rate=lag>3.5?1.08:lag<0.5?0.95:1.;
        const double time=cursor;
        cursor=std::min(cursor+rate,double(newest()[Frame])+3);
        return sampleAt(out,time,2);
    }
    // Sampling a second phase of the same simulation tick must not advance
    // the queue. Civilian cars use the host driver's clock, even when the
    // packet scheduler omitted a car from this particular datagram.
    bool sampleAt(State& out,double time,double prediction)const{
        if(!size||time>newest()[Frame]+prediction)return false;
        if(size==1||time<=at(0)[Frame]){out=at(0);return true;}
        unsigned i=1;
        while(i+1<size&&at(i)[Frame]<time)++i;
        const auto& a=at(i-1);
        const auto& b=at(i);
        const double t=(time-a[Frame])/(b[Frame]-a[Frame]);
        interpolate(out,a,b,t);
        return true;
    }
    static void interpolate(State& out,const State& a,const State& b,double t){
        out=b;
        if(t==1)return;
        // Extrapolate translation only for the bounded prediction window. Leave the
        // current basis and controls intact until a new sample arrives.
        for(unsigned k=Position;k<(t>1?Velocity:Speed+1);++k){
            const double av=int32_t(a[k]),bv=int32_t(b[k]);
            out[k]=Word(int32_t(std::clamp(av+t*(bv-av),-2147483648.,2147483647.)));
        }
        if(t>=1||t<=0)return;
        // Project the interpolated matrix back onto an orthonormal basis.
        double v[9];
        for(int k=0;k<9;++k)v[k]=int32_t(out[Axes+k])/65536.;
        for(int row=0;row<2;++row){
            auto r=v+row*3;
            if(row){
                double d=r[0]*v[0]+r[1]*v[1]+r[2]*v[2];
                for(int k=0;k<3;++k)r[k]-=d*v[k];
            }
            const double len=std::sqrt(r[0]*r[0]+r[1]*r[1]+r[2]*r[2]);
            if(len<0.1){out=b;return;}
            for(int k=0;k<3;++k)r[k]/=len;
        }
        for(int k=0;k<3;++k)v[6+k]=v[(k+1)%3]*v[3+(k+2)%3]-v[(k+2)%3]*v[3+(k+1)%3];
        for(int k=0;k<9;++k)out[Axes+k]=Word(int32_t(std::lround(v[k]*65536.)));
    }
};
}
