// Compile with a C++17 compiler. No game, network or wall clock required.
#include "../vita/lan_motion.hpp"
#include <cassert>
#include <cstdio>

using namespace nfs4lan::motion;

static State car(unsigned frame){
    State s{};
    s[Frame]=frame;s[Position]=frame*16384;s[Speed]=65536;
    for(unsigned k=0;k<3;k++)s[Axes+4*k]=65536;
    return s;
}

int main(){
    History h;
    State p{};
    assert(!h.sample(p));
    // 120 physics samples in triplets. One sample in each triplet is
    // dropped, followed by an out-of-order duplicate of the oldest.
    unsigned previous=0;
    for(unsigned tick=1;tick<=120;++tick){
        if(tick%3==1){
            h.push(car(tick));h.push(car(tick+2));h.push(car(tick));
        }
        assert(h.sample(p)&&p.valid());
        if(tick>6){
            const int distance=int(p[Position])-int(previous);
            assert(distance>14500&&distance<18100);
        }
        previous=p[Position];
    }
    for(unsigned i=0;i<8;++i)h.sample(p);
    assert(!h.sample(p));
    // Resume after a long pause and handle a teleport or contact
    // immediately rather than animating a car through the scenery.
    h.push(car(310));
    assert(h.sample(p)&&p[Position]==310*16384);
    State next=car(311);
    next[Position]=200*65536;
    h.push(next);
    assert(h.sample(p)&&p[Position]==next[Position]);
    next[Impact]=1;next[Frame]++;next[Position]+=777;
    h.push(next);
    assert(h.sample(p)&&p[Position]==next[Position]);
    // Turn by 90 degrees over two ticks. Midpoint should be 45 degrees,
    // with unit length and an orthogonal basis after reconstruction.
    h.clear();h.push(car(1));
    State turn=car(3);
    turn[Axes]=turn[Axes+4]=0;
    turn[Axes+1]=65536;turn[Axes+3]=Word(-65536);
    assert(h.sample(p));
    h.push(turn);
    for(int i=0;i<3;++i)assert(h.sample(p)&&p.valid());
    assert(std::abs(int(p[Axes])-46341)<2);
    turn[Axes]=0x7fffffff;
    assert(!turn.valid());
    std::puts("PASS packet bursts, dropouts, reordering, clocked interpolation, contact and reset");
}
