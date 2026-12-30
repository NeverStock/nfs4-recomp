// Build with: c++ -std=c++17 tools/check_rumble.cpp -o check-rumble
#include "../vita/rumble.hpp"
#include <array>
#include <cassert>
#include <cstdio>

struct TestRam {
    std::array<uint8_t,64> bytes{};
    uint8_t ReadU8(uint32_t address) const {return bytes.at(address&0x1fffffffu);}
};

int main(){
    using namespace nfs4vita;
    TestRam ram;
    MotorBuffer buffer;
    ram.bytes.fill(255);
    ram.bytes[8]=0;
    ram.bytes[9]=1;
    ram.bytes[16]=ram.bytes[17]=0;
    assert(buffer.bind(0x80000010,2)&&buffer.align(ram,8));
    assert(!buffer.read(ram).active());
    ram.bytes[16]=1;
    ram.bytes[17]=73;
    assert((buffer.read(ram)==Rumble{73,255}));
    ram.bytes[8]=1;
    ram.bytes[9]=0;
    assert(buffer.align(ram,8));
    assert((buffer.read(ram)==Rumble{1,255}));
    ram.bytes[17]=0;
    assert((buffer.read(ram)==Rumble{1,0}));
    assert(buffer.align(ram,24));
    assert(!buffer.read(ram).active());
    assert(buffer.bind(63,1)&&buffer.align(ram,8));
    assert((buffer.read(ram)==Rumble{255,0}));
    assert(!buffer.bind(0x807fffff,2));
    assert(!buffer.bind(16,7));
    assert(!buffer.bind(0x1f801000,2));
    assert(!buffer.read(ram).active());
    assert(!buffer.align(ram,0));
    puts("PASS console rumble buffer updates, motor mapping, stops and bounds");
}
