#pragma once
#include "runtime.hpp"
namespace nfs4vita {
class Devices final: public Memory::Bus {
public:
    void connect(Memory& m){ram=&m;}
    u32 read(u32 p,unsigned bytes) override;
    void write(u32 p,unsigned bytes,u32 value) override;
private:
    u8 registers[0x200]{};
    u32 sound_cursor=0,dicr=0;
    Memory *ram=nullptr;
    void transfer(unsigned channel,u32 address,u32 size,u32 control);
    void update_dicr();
    u32 gpustat=0x1c802400, gpuinfo=0;
};
extern u32 irq_status,irq_mask;
bool poll_timers();
}
