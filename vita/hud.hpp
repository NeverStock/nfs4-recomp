#pragma once
#include "runtime.hpp"
namespace nfs4vita {
bool drawing_hud();
int hud_side(u32 address);
struct Cutout {u32 address=0;int l=0,t=0,r=0,b=0;};
extern Cutout hud_inset;
}
