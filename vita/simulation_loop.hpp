#pragma once
#ifdef NFS4_INDEPENDENT_SIM
#include "runtime.hpp"
namespace nfs4vita { struct RaceSceneFrame; }
namespace nfs4vita::pipeline {
using Consume=void(*)();
void publish(Consume consume);
void begin_scene();
void seal_passes();
#ifdef __vita__
void start_probe();
bool can_stage_camera();
void prepare();
bool prepare_materials(Consume consume);
#endif
void acquire();
bool pending();
bool model_frame();
unsigned displayed();
void reset();
void flush_views();
void finish_views();
bool freeze_camera(unsigned id,Memory&);
bool freeze_render_view(Memory&,const RaceSceneFrame&);
}
#endif
