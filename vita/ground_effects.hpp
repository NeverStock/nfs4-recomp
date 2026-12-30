#pragma once
#include "renderer.hpp"
#include <algorithm>
#include <cmath>

namespace nfs4vita {
// The collision mesh and the rendered road may differ by a fraction of a
// screen pixel. Bound the correction in inverse depth at grazing angles.
inline float ground_slope(const Vertex& a,const Vertex& b,const Vertex& c){
    const float x1=b.x-a.x,y1=b.y-a.y,x2=c.x-a.x,y2=c.y-a.y;
    const float area=x1*y2-x2*y1;
    if(std::abs(area)<1.e-6f)return 0;
    const float z1=b.q-a.q,z2=c.q-a.q;
    return .5f*std::max(std::abs(z1*y2-z2*y1),std::abs(x1*z2-x2*z1))/std::abs(area);
}

inline void adjust_ground_depth(Vertex* points,unsigned count){
    if(!points[0].decal)return;
    for(unsigned i=1;i<count;++i)if(!points[i].decal)return;
    float slope=ground_slope(points[0],points[1],points[2]);
    // The GXM strip shares two vertices. Keep its diagonal continuous.
    if(count==4)slope=std::max(slope,ground_slope(points[2],points[1],points[3]));
    for(unsigned i=0;i<count;++i)
        points[i].inv_depth+=std::min(slope,.02f*points[i].inv_depth);
}
}
