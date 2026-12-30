#pragma once
#include "runtime.hpp"

namespace nfs4vita {
struct PadSample {
    u8 lx=128, ly=128, rx=128, ry=128;
    u16 buttons=0xffff; // Active-low DualShock buttons, in PS1 serial order.
};
void poll_vita_pad();
#ifdef __SWITCH__
void poll_switch_pad(bool menu);
bool switch_exit_requested();
#endif
void set_pad_sample(unsigned player,PadSample pad);
PadSample pad_sample(unsigned player);
}
