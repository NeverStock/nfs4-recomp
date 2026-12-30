#pragma once
#if defined(__vita__) && defined(NFS4_DIRECT_DRAWS)
#include "runtime.hpp"
struct SDL_Renderer;
namespace nfs4vita::issues {
void init(Memory& memory);
extern u32 paused_fields;
extern bool self_test;
u32 filter_buttons(u32 buttons);
void overlay(SDL_Renderer*,unsigned scene,bool world,bool movie);
void presented(SDL_Renderer*,unsigned scene,bool world,bool movie);
}
#endif
