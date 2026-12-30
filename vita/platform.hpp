#pragma once
#include "disc.hpp"
namespace nfs4vita {
extern Disc *game_disc;
extern Cpu *game_cpu;
void log_line(const char *format, ...);
[[noreturn]] void unavailable(const char *service, u32 detail=0);
u32 vblank_count();
void wait_vblank();
bool check_trace_track(Disc&);
bool race_test_enabled();
bool save_test_enabled();
bool pause_test_enabled();
bool save_test_confirming();
bool full_race_test();
unsigned full_race_results();
bool race_test_pin_geometry();
unsigned race_test_geometry_workers();
bool race_test_serial_lists();
bool race_test_serial_packets();
bool race_test_resident_indices();
#ifdef __vita__
int draw_list_worker_id();
#endif
void refresh_pad(Memory&);
void present_boot_image();
}
