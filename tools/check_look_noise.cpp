// c++ -std=c++17 -O2 -Ivita tools/check_look_noise.cpp -o check-look
// All possible pad positions, interleaved to expose any angular easing.
#include "look_input.hpp"
#include <cmath>
#include <cstdio>
#include <cstdlib>

int main(){
    using namespace nfs4vita::look;
    Input pad{};
    unsigned frame=0;
    for(bool mirror:{false,true}){
        for(unsigned i=0;i<65536;++i){
            const unsigned raw=(i*40503u+16383u)&65535u;
            const int x=int(raw&255)-128,y=128-int(raw>>8);
            const float offset=i%2?.47f:-.86f;
            const bool active=x*x+y*y>21*21;
            const double expected=active?std::atan2(mirror?-double(x):double(x),double(y)):0.;
            pad.update(++frame,1,3,mirror,float(x),float(y),offset);
            const auto actual=pad.angle+pad.correction;
            if(std::abs(std::remainder(actual-expected-(active?offset:0),double(turn)))>1.e-6||
               !std::isfinite(actual)){
                std::fprintf(stderr,"LookYaw differs at %d,%d mirror=%d\n",x,y,mirror);
                return 1;
            }
            pad.update(frame,1,3,mirror,0,0,0);
            if(pad.angle+pad.correction!=actual)return 2;
        }
        for(int y:{-127,0,-22,0,-21,128,0}){
            pad.update(++frame,2,1,mirror,0,y,0);
            if(std::abs(std::abs(pad.angle)-(y < -21 ? turn*.5f : 0.f))>1.e-6)return 3;
        }
    }
    std::puts("PASS all 131072 normal and mirrored pad samples, frame reuse, immediate rear view and release");
}
