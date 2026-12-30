#pragma once
#include "runtime.hpp"
namespace nfs4vita {
extern u16 vram[512][1024];
extern u32 current_packet_word;
extern u32 gpu_draw_env[7];
unsigned upload_vram_words(const u8 *bytes,unsigned available);
void submit_gpu_words(Memory& m,u32 address,unsigned words);
void submit_gpu_ordering_table(Memory&,u32 address,bool require_end);
u16 sample_page(unsigned page,unsigned clut,int u,int v);
unsigned primitive_size(unsigned op);
void draw_packed_words(const u8* words,u32 address,u32 *env);
void draw_packet(const u32 *words,const u32 *addresses,u32 *env);
}
