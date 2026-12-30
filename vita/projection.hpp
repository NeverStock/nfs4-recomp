#pragma once
#include "runtime.hpp"
namespace nfs4vita::geometry {
struct Vec3 { float X,Y,Z; };
extern Vec3 ProjectedCamera;
extern double ProjectedCameraY;
void model_vertices(Cpu&,Memory&,u32& remaining,u32 sentinel,unsigned count_register,bool normals);
struct ModelFace { u32 record,limit,vertex[3]; };
bool project_model_face(Memory&,u32 model,u32 offset,ModelFace&);
bool project_menu_face(Memory&,u32 model,u32 offset,ModelFace&);
bool project_model_face(Memory&,u32 model,u32 offset,ModelFace&,unsigned remaining);
bool load_car_triangle(Memory&,u32,u32,u32);
void TrackRtps(float scale);
void project_subdivision_midpoint();
#ifdef NFS4_INDEPENDENT_SIM
void project_lamp_vertex();
#endif
void ProjectRoadPoint(u32 xy,u32 z,float scale,u32 mac[3]);
bool Snapshot(int serial,int16_t *rotation,int *translation,int *view);
}
