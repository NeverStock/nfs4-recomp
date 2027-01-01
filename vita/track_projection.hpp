// Included inside the generated geometry namespace, next to the GTE registers.
#if defined(NFS4_DIRECT_DRAWS) && defined(NFS4_INDEPENDENT_SIM)
// Three consecutive MVMVAs form a rotation for the halo. Only the final
// column's IR, MAC, FLAG and scalar provenance survive this straight line.
bool flare_basis(Cpu& c,Memory& m,u32 src,u32 dst,unsigned input,unsigned output){
    if((c.SP&3)||src!=c.SP+input||dst!=c.SP+output||
       (projection_tags::regs.general&0x20007004u))return false;
    auto* from=m.mapped_span(src,18,false);
    auto* to=m.mapped_span(dst,18,true);
    if(!from||!to)return false;
    for(unsigned off=0;off<20;off+=4)
        if(projection_tags::word(src+off)||projection_tags::word(dst+off))return false;
    int16_t x[9],y[9];
    std::memcpy(x,from,sizeof(x));
    for(unsigned i=0;i<3;i++){
        const auto* r=RT+3*i;
        for(unsigned j=0;j<2;j++){
            const auto sum=int64_t(r[0])*x[j]+int64_t(r[1])*x[3+j]+int64_t(r[2])*x[6+j];
            y[3*i+j]=int16_t(std::clamp(int(sum>>12),-32768,32767));
        }
        projection_tags::clear_coprocessor(9+i,u16(x[3*i+2]));
    }
    FLAG=0;
    MatVec(RT,0,0,0,x[2],x[5],x[8],12,false);
    EndFlag();
    y[2]=IR1;y[5]=IR2;y[8]=IR3;
    c.T4=u32(IR1);c.T5=u32(IR2);c.T6=u32(IR3);c.V0=dst+4;
    std::memcpy(to,y,sizeof(y));
    return true;
}
#endif

// Adjacent road quads reference the same world vertices. Only reuse results of
// RTPS(12,false) with the same transform and depth cue controls. FIFO contents,
// projection ownership and the per-vertex sequence still advance for each call.
#ifdef NFS4_PROFILE_FUNCTIONS
static unsigned track_hits=0,track_misses=0;
void report_track_cache(){
    log_line("Road vertex projections reused %u, computed %u",track_hits,track_misses);
    track_hits=track_misses=0;
}
#endif
// The game temporarily changes the GTE matrix for subdivision and restores
// it before the next road face. Reuse the arithmetic for identical matrices
// while always emitting the current PC-port transform serial to the renderer.
static uint64_t projection_key(int serial){
    struct Transform {
        int16_t rotation[9];int translation[3],h,ox,oy;
        uint64_t id=0;
    };
    static Transform recent[8]{};
    static int previous_serial=-1;
    static uint64_t next=0,current=0;
    if(serial==previous_serial)return current;
    previous_serial=serial;
    for(const auto& e:recent){
        if(e.id&&e.h==H&&e.ox==OFX&&e.oy==OFY&&
           std::memcmp(e.translation,TR,sizeof(e.translation))==0&&
           std::memcmp(e.rotation,RT,sizeof(e.rotation))==0)return current=e.id;
    }
    auto& e=recent[next%8];
    std::memcpy(e.translation,TR,sizeof(e.translation));
    std::memcpy(e.rotation,RT,sizeof(e.rotation));
    e.h=H;e.ox=OFX;e.oy=OFY;e.id=++next;
    return current=e.id;
}
// The original triangle instruction shares its flags across three projections.
RoadTransform road_transform(){
    const int serial=TransformSerial();
    return {serial,projection_key(serial)};
}
#include "road_list_preview.hpp"
template<bool Skid=false,bool Menu=false>
static inline const ProjectionPreview& cached_point(RoadTransform pose,const int16_t* xyz,bool last,float scale,unsigned model_slot=256,unsigned road_slot=256){
    static std::array<ProjectionPreview,1024> cache{};
    const auto serial=pose.serial;
    const auto matrix=pose.matrix;
    // The car draw cache indexes at most 256 model vertices. Index these
    // directly so that neighbouring faces reuse one transform per mesh vertex.
    // The matrix and original XYZ still validate every hit, including damage.
    static std::array<ProjectionPreview,256> model_cache{};
    auto slot=[&]() -> ProjectionPreview& {
        if constexpr(Skid){
            // Adjacent tyre segments share a pair of endpoints. Index by
            // the actual word address (28-byte stride) to keep the working
            // set local. Check the pose and all coordinates on every hit.
            static std::array<ProjectionPreview,64> endpoints{};
            return endpoints[(road_slot>>2)&63];
        }
        if(model_slot<256)return model_cache[model_slot];
        const u32 key=u32(u16(xyz[0]))*0x9e3779b9u^u32(u16(xyz[1]))*0x85ebca6bu^u32(u16(xyz[2]))*0xc2b2ae35u;
        return cache[key>>(32-10)];
    };
    auto& r=slot();
    bool cached=r.transform==matrix&&r.x==xyz[0]&&r.y==xyz[1]&&r.z==xyz[2];
    const ProjectionPreview* preview=nullptr;
    if(!cached && !Menu){
#ifdef NFS4_DIRECT_DRAWS
        if constexpr(Skid)preview=skid_preview_for(road_slot,matrix,xyz);
        else
#endif
            preview=road_preview_for(model_slot<256?model_slot:road_slot,matrix,xyz,model_slot<256);
    }
#ifndef NFS4_CAR_LIST_VERIFY
    if(preview){
        r=*preview;
        r.transform=matrix;
        cached=true;
    }
#endif
    if(cached){
#ifdef NFS4_PROFILE_FUNCTIONS
        ++track_hits;
#endif
        // No instruction consumes intermediate IR, FLAG or MAC values in
        // the native strip loop. It copies the scratch MACs from r below.
        if(!Skid||last){
            MAC0=r.mac[0];
            MAC1=r.mac[1];MAC2=r.mac[2];MAC3=r.mac[3];
            IR1=r.ir[1];IR2=r.ir[2];IR3=r.ir[3];FLAG|=r.flags;
            if constexpr(!Menu)ProjectedCamera=r.camera;
            ProjectedCameraY=r.camera_y;
        }
        SX[0]=SX[1];SX[1]=SX[2];SX[2]=r.sx;
        SY[0]=SY[1];SY[1]=SY[2];SY[2]=r.sy;
        SZ[0]=SZ[1];SZ[1]=SZ[2];SZ[2]=SZ[3];SZ[3]=r.sz;
        PgxpGte::PushVertex(r.px,r.py,r.w,PgxpGte::PackXy(r.sx,r.sy),serial,scale);
    }else{
#ifdef NFS4_PROFILE_FUNCTIONS
        ++track_misses;
#endif
        const u32 previous=FLAG;
        FLAG=0;
        Rtp(xyz[0],xyz[1],xyz[2],12,false,false,scale);
        const auto& p=PgxpGte::screen(2);
        r={matrix,projection_divisor,xyz[0],xyz[1],xyz[2],SX[2],SY[2],SZ[3],FLAG,
           {MAC0,MAC1,MAC2,MAC3},{0,IR1,IR2,IR3},p.X,p.Y,p.Z,ProjectedCamera,ProjectedCameraY};
#ifdef NFS4_CAR_LIST_VERIFY
        if(preview&&(r.divisor!=preview->divisor||r.sz!=preview->sz||r.sx!=preview->sx||
           r.sy!=preview->sy||r.flags!=preview->flags||r.px!=preview->px||r.py!=preview->py||r.w!=preview->w||
           r.camera.X!=preview->camera.X||r.camera.Y!=preview->camera.Y||r.camera.Z!=preview->camera.Z||
           r.camera_y!=preview->camera_y||std::memcmp(r.mac,preview->mac,sizeof(r.mac))||
           std::memcmp(r.ir,preview->ir,sizeof(r.ir))))unavailable("parallel road projection mismatch",road_slot);
#endif
        FLAG|=previous;
    }
    // The last vertex alone writes depth cue IR0. Its screen transform, FIFO
    // and saturation flags are shared with earlier occurrences at any triangle index.
    if(last){
        const auto dp=CheckMac0(int64_t(r.divisor)*DQA+DQB);
        MAC0=int(dp);IR0=SatIR0(int(dp>>12));
    }
    return r;
}
void TrackRtps(float scale){
    if(!(scale>0)){Rtps(12,false,scale);return;}
    FLAG=0;cached_point(road_transform(),V,true,scale);EndFlag();
}
// Road subdivision has already transformed its midpoint into camera space.
void project_subdivision_midpoint(){
    static constexpr int16_t identity[9]={4096,0,0,0,4096,0,0,0,4096};
    if(TR[0]||TR[1]||TR[2]||std::memcmp(RT,identity,sizeof(identity))){
        Rtps(12,false,0);return;
    }
    const int x=V[0],y=V[1],z=V[2];
    struct Depth {
        int z=0,h=-1;u32 divisor=0,flags=0;float w=0;double factor=0;
    };
    static std::array<Depth,1024> depths{};
    auto& depth=depths[u16(z)&(depths.size()-1)];
    if(depth.z!=z||depth.h!=int(H)){
        FLAG=0;
        const double w=std::max({1.e-6,double(z),H*.5});
        const u32 div=Divide(H,SatSZ(z));
        depth={z,int(H),div,FLAG,float(w),std::min(0x1ffff/65536.,H/w)};
    }
    FLAG=depth.flags;
    MAC1=IR1=x;MAC2=IR2=y;MAC3=IR3=z;
    SZ[0]=SZ[1];SZ[1]=SZ[2];SZ[2]=SZ[3];SZ[3]=u16(std::max(0,z));
    projection_divisor=depth.divisor;
    const int nx=SatX(int(CheckMac0(int64_t(depth.divisor)*x+OFX)>>16));
    const int ny=SatY(int(CheckMac0(int64_t(depth.divisor)*y+OFY)>>16));
    SX[0]=SX[1];SX[1]=SX[2];SX[2]=int16_t(nx);
    SY[0]=SY[1];SY[1]=SY[2];SY[2]=int16_t(ny);
    ProjectedCameraY=y;
    const float px=std::clamp(float(OFX/65536.+x*depth.factor),-1024.f,1023.f);
    const float py=std::clamp(float(OFY/65536.+y*depth.factor),-1024.f,1023.f);
    PgxpGte::PushVertex(px,py,depth.w,PgxpGte::PackXy(nx,ny),TransformSerial(),0);
    const auto cue=CheckMac0(int64_t(depth.divisor)*DQA+DQB);
    MAC0=int(cue);IR0=SatIR0(int(cue>>12));EndFlag();
}
#ifdef NFS4_INDEPENDENT_SIM
// Consecutive vertices of a headlamp halo usually lie on a plane parallel
// to the screen. Reuse only the Z arithmetic. Each vertex still writes the
// complete integer FIFO, saturation flags and its own precise PGXP sample.
void project_lamp_vertex(){
    const int x=V[0],y=V[1],z=V[2];
    if(!Pgxp_Enabled||RT[6]||RT[7]||z){
        Rtps(12,false,0);return;
    }
    struct Plane {
        int h=-1,z=0,ir=0;
        u32 flags=0,divisor=0;
        u16 sz=0;
        float w=0;
        double scale=0;
    };
    static Plane plane;
    if(plane.h!=int(H)||plane.z!=TR[2]){
        FLAG=0;
        plane.z=TR[2];plane.h=H;
        plane.ir=SatIR(3,plane.z,false);
        plane.sz=u16(SatSZ(plane.z));
        plane.divisor=Divide(H,plane.sz);
        plane.flags=FLAG;
        const double w=std::max({1.e-6,double(plane.z),H*.5});
        plane.w=float(w);
        plane.scale=std::min(0x1ffff/65536.,H/w);
    }
    FLAG=plane.flags;
    const int64_t a=int64_t(TR[0])*4096+int64_t(RT[0])*x+int64_t(RT[1])*y;
    const int64_t b=int64_t(TR[1])*4096+int64_t(RT[3])*x+int64_t(RT[4])*y;
    CheckMac(1,a);CheckMac(2,b);
    MAC1=int(a>>12);MAC2=int(b>>12);MAC3=plane.z;
    IR1=SatIR(1,MAC1,false);IR2=SatIR(2,MAC2,false);IR3=plane.ir;
    SZ[0]=SZ[1];SZ[1]=SZ[2];SZ[2]=SZ[3];SZ[3]=plane.sz;
    const int64_t div=projection_divisor=plane.divisor;
    const int nx=SatX(int(CheckMac0(div*IR1+OFX)>>16));
    const int ny=SatY(int(CheckMac0(div*IR2+OFY)>>16));
    SX[0]=SX[1];SX[1]=SX[2];SX[2]=int16_t(nx);
    SY[0]=SY[1];SY[1]=SY[2];SY[2]=int16_t(ny);
    auto precise=[](int64_t n){return (n==int32_t(n)?double(int32_t(n)):double(n))/4096.;};
    ProjectedCameraY=precise(b);
    const double cx=std::clamp(precise(a),-32768.,32767.);
    const double cy=std::clamp(ProjectedCameraY,-32768.,32767.);
    const float px=std::clamp(float(OFX/65536.+cx*plane.scale),-1024.f,1023.f);
    const float py=std::clamp(float(OFY/65536.+cy*plane.scale),-1024.f,1023.f);
    PgxpGte::PushVertex(px,py,plane.w,PgxpGte::PackXy(nx,ny),TransformSerial(),0);
    const auto cue=CheckMac0(div*DQA+DQB);
    MAC0=int(cue);IR0=SatIR0(int(cue>>12));EndFlag();
}
#endif
void MeshRtpt(int shift,bool limit,float scale){
    if(shift!=12||limit||!(scale>0)){Rtpt(shift,limit,scale);return;}
    FLAG=0;
    const auto pose=road_transform();
    cached_point(pose,V,false,scale);cached_point(pose,V+3,false,scale);cached_point(pose,V+6,true,scale);
    EndFlag();
}
// Expand a run of packed XYZ model vertices into the original eight-byte entries.
// For reflections only MAC1 and abs(MAC3) survive as two unsigned texture bytes.
// The translated last vertex re-establishes the full original register and scratch
// state before another poll can dispatch. Deformed and aliased buffers use the
// same path when safe, otherwise the caller executes one original iteration.
void model_vertices(Cpu& c,Memory& m,u32& remaining,u32 sentinel,unsigned count_reg,bool normals){
    if(remaining<3||remaining>65535||sentinel!=UINT32_MAX||c.A1!=c.A3+4||(c.A3&1))return;
    const u32 registers=(1u<<5)|(1u<<6)|(1u<<7)|(1u<<8)|(1u<<17)|(1u<<count_reg);
    if(projection_tags::regs.general&registers)return;
    const unsigned n=available_model_iterations(std::min(remaining-1,1024u));
    if(n<2)return;
    const unsigned src_bytes=6*(n+1),out_bytes=8*(n+1);
    const u32 dest=normals?c.A2-7:c.T0;
    if(dest&3)return;
    const auto* src=m.mapped_span(c.A3,src_bytes,false);
    auto* out=m.mapped_span(dest,out_bytes,true);
    if(!src||!out)return;
    auto overlap=[](const u8* a,unsigned na,const u8* b,unsigned nb){
        const auto x=reinterpret_cast<uintptr_t>(a),y=reinterpret_cast<uintptr_t>(b);
        return x<y+nb&&y<x+na;
    };
    auto scalar_span=[](u32 addr,unsigned bytes){
        const auto* tags=&projection_tags::word(addr);
        const unsigned count=((addr&3)+bytes+3)/4;
        return std::none_of(tags,tags+count,[](u8 tag){return tag!=0;});
    };
    if(overlap(src,src_bytes,out,out_bytes)||!scalar_span(c.A3,src_bytes))return;
    if(normals){
        if(c.T0!=c.S1+0x9c||c.T1!=c.S1+0xac)return;
        auto* scratch=m.mapped_span(c.T0,24,true);
        if(!scratch||!scalar_span(c.T0,24)||overlap(scratch,24,src,src_bytes)||overlap(scratch,24,out,out_bytes))return;
        for(unsigned reg=25;reg<=27;++reg)if(projection_tags::coprocessor_precise(reg))return;
        auto* tags=&projection_tags::word(dest);
        for(unsigned i=0;i<n;++i){
            int16_t xyz[3];std::memcpy(xyz,src+6*i,6);
            auto transform=[&](unsigned row){
                const auto* r=RT+3*row;
                const int64_t sum=int64_t(r[0])*xyz[0]+int64_t(r[1])*xyz[1]+int64_t(r[2])*xyz[2];
                return u32(TR[row])+u32(sum>>12);
            };
            const u32 z=transform(2);
            out[8*i+6]=u8(transform(0));
            out[8*i+7]=u8(int32_t(z)<0?0u-z:z);
            tags[2*i+1]=0;
        }
    }else{
        if(c.A2!=c.T0+4||!scalar_span(dest,out_bytes))return;
        for(unsigned i=0;i<n;++i)std::memcpy(out+8*i,src+6*i,6);
        c.T0+=8*n;
    }
    remaining-=n;c.A1+=6*n;c.A3+=6*n;c.A2+=8*n;
    consume_model_iterations(n);
}
// The five car material loops load three indexed model coordinates immediately
// before RTPT. Keep scalar COP2 inputs available to subsequent instructions.
bool load_car_triangle(Memory& m,u32 a,u32 b,u32 c){
    const u32 addresses[]={a,b,c};
    u32 words[6];
    for(unsigned i=0;i<3;++i){
        const u32 addr=addresses[i];
        const auto* span=m.mapped_span(addr,8,false);
        if(!span||(addr&3)||projection_tags::word(addr)||projection_tags::word(addr+4))return false;
        std::memcpy(words+2*i,span,8);
    }
    for(unsigned i=0;i<3;++i){
        V[i*3]=int16_t(words[2*i]);V[i*3+1]=int16_t(words[2*i]>>16);V[i*3+2]=int16_t(words[2*i+1]);
    }
    projection_tags::set_vertex_words(words);
    MeshRtpt(12,false,.25f);
    return true;
}
// Each car face references three eight-byte vertices in scratchpad. Resolve
// the bounded indexed stream once and publish exactly one architectural RTPT.
template<bool Menu>
static bool project_indexed_face(Memory& m,u32 model,u32 offset,ModelFace& face,unsigned remaining){
    constexpr u32 cache=0x1f800000u,vertices=cache+0xd0;
    const auto* info=m.mapped_span(model+24,4,false);
    const auto* scratch=m.mapped_span(cache,0x8d0,false);
    if(!info||!scratch||projection_tags::word(model+24)||projection_tags::word(cache+4)||
       projection_tags::word(cache+8))return false;
    auto word=[](const u8* p){u32 w;std::memcpy(&w,p,4);return w;};
    face.limit=word(scratch+8);
    if(word(scratch+4)>=face.limit)return false;
    face.record=word(info)+offset;
    const auto* indices=m.mapped_span(face.record+3,3,false);
    if(!indices)return false;
    auto* tags=&projection_tags::word(vertices);
    u32 words[6];
    for(unsigned i=0;i<3;++i){
        unsigned index=indices[i];
        if(tags[2*index]||tags[2*index+1])return false;
        face.vertex[i]=cache+8*index;
        std::memcpy(words+2*i,scratch+0xd0+8*index,8);
    }
    for(unsigned i=0;i<3;++i){
        V[3*i]=int16_t(words[2*i]);V[3*i+1]=int16_t(words[2*i]>>16);V[3*i+2]=int16_t(words[2*i+1]);
    }
    projection_tags::set_vertex_words(words);
    FLAG=0;
    const auto pose=road_transform();
    if constexpr(!Menu)prefetch_model_faces(m,face.record,remaining,pose,scratch+0xd0);
    // Keep turntable coordinates independent from the race camera and
    // preserve the original zero world-depth scale of the menu RTPT.
    for(unsigned i=0;i<3;++i)cached_point<false,Menu>(pose,V+3*i,i==2,Menu?0.f:.25f,indices[i]);
    EndFlag();return true;
}
bool project_model_face(Memory& m,u32 model,u32 offset,ModelFace& face,unsigned remaining){
    return project_indexed_face<false>(m,model,offset,face,remaining);
}
bool project_menu_face(Memory& m,u32 model,u32 offset,ModelFace& face){
    return project_indexed_face<true>(m,model,offset,face,0);
}
bool project_model_face(Memory& m,u32 model,u32 offset,ModelFace& face){
    return project_model_face(m,model,offset,face,0);
}
void project_road_point(RoadTransform pose,u32 xy,u32 z,float scale,u32 mac[3],bool last,unsigned road_slot){
    V[0]=int16_t(xy);V[1]=int16_t(xy>>16);V[2]=int16_t(z);
    if(scale>0){
        FLAG=0;cached_point(pose,V,last,scale,256,road_slot);
        if(last)EndFlag();
    }else Rtps(12,false,scale);
    mac[0]=MAC1;mac[1]=MAC2;mac[2]=MAC3;
}
#ifdef NFS4_DIRECT_DRAWS
// Consume complete, unobserved iterations between two interrupt polls.
// The terminal segment still runs the regular projection and draw. It
// replaces all four depth slots, the three screen slots, scratch coordinates
// and (when a previous segment drew) OTZ and the cached sort depth too.
unsigned skid_prefix(Cpu& c,Memory& m,RoadTransform pose){
    constexpr u32 transient=(1u<<2)|(1u<<3)|(1u<<9)|(1u<<11)|(1u<<15)|
                            (1u<<16)|(1u<<17)|(1u<<18);
    const unsigned index=c.T7;
    const auto& strip=skid_slots[skid_current];
    const u32 first=c.S2+16;
    if(!Pgxp_Enabled||c.S0>32||index>=32||index+1>=c.S0||
       c.T3!=16+28*index||c.T1!=c.S2+28*index||c.V1!=c.T1+16||
       (projection_tags::regs.general&transient)||!projection_tags::scalar_words<2>(c.S1+4))return 0;
    const unsigned allowed=available_model_iterations(c.S0-1-index);
    if(!allowed)return 0;
    // No command can observe the deferred scratch stores through its UVs
    // or links. Device reads, aliases and wrapped strips use the normal loop.
    const unsigned length=28*c.S0;
    if((first&0x1fffffffu)>0x200000u-length)return 0;
    const auto* source=m.mapped_span(first,length,false);
    const auto capacity=m.ReadU32(0x8013ea98);
    if(!source||capacity<53||capacity>0x7fffffffu)return 0;
    for(u32 addr:{0x8013e4c4u,0x8013e4c8u}){
        const auto tex=m.ReadU32(addr);
        if((tex&0x1fffffffu)>0x200000u-16)return 0;
    }
    // A missed prediction or a partially published strip must never stall
    // the draw thread. Compute missing pairs from live RAM, in private
    // storage. No access to a worker result until its release is observed.
    const bool predicted=strip.first==first&&pose.matrix==skid_pose&&strip.count==c.S0;
    unsigned ready=predicted?strip.ready.load(std::memory_order_acquire):0;
    PreviewTransform live;
    bool have_transform=false;
    SkidPair local[32];
    TyreProjection projections[32];
    u32 deferred=0;
    const SkidPair* pairs[32];
    u32 valid=0;
    auto prepare=[&](unsigned i){
        if(valid&(1u<<i))return true;
        if(!projection_tags::scalar_words<4>(first+28*i))return false;
        const auto* bytes=source+28*i;
        if(predicted&&i>=strip.begin&&i>=ready)ready=strip.ready.load(std::memory_order_acquire);
        if(i<ready&&i>=strip.begin&&!std::memcmp(strip.xyz[2*i],bytes,6)&&
           !std::memcmp(strip.xyz[2*i+1],bytes+8,6)){
            pairs[i]=strip.pairs+i;
        }else{
            if(!have_transform){
                std::copy_n(RT,9,live.rotation);
                std::copy_n(TR,3,live.translation);
                live.h=H;live.ox=OFX;live.oy=OFY;live.key=pose.matrix;
                have_transform=true;
            }
            projections[i].classify(live,bytes,local[i]);
            deferred|=1u<<i;
            pairs[i]=local+i;
        }
        valid|=1u<<i;
        return true;
    };
    struct Item {unsigned dest;int raw;};
    Item items[32];
    unsigned tail=0;
    bool drew=false;
    for(unsigned k=0;k<=allowed;++k){
        const unsigned l=index+k;
        if(projection_tags::word(first+28*l+24))break;
        u32 link;
        std::memcpy(&link,source+28*l+24,4);
        const unsigned off=link-first;
        if(off>=length||off%28)break;
        const unsigned r=off/28;
        if(!prepare(l)||!prepare(r))break;
        const bool visible=(pairs[l]->sides|pairs[r]->sides)==3;
        int raw=-1;
        if(visible){
            const auto sum=pairs[l]->depth+pairs[r]->depth;
            const auto mac=int32_t(u32(ZSF4)*u32(sum));
            raw=std::clamp(mac>>12,0,65535)>>5;
            if(unsigned(raw+50)>capacity-3)break;
            drew=true;
        }
        items[k]={r,raw};
        if(visible||!drew)tail=k;
    }
    if(!tail)return 0;
    auto vertices=[&](unsigned i){
        if(deferred&(1u<<i)){
            projections[i].emit(live,source+28*i,local[i]);
            deferred&=~(1u<<i);
        }
        return pairs[i]->vertices;
    };
    for(unsigned k=0;k<tail;++k){
        const auto& item=items[k];
        if(item.raw>=0){
            direct::TyreSegment segment{vertices(index+k),vertices(item.dest)};
            direct::prepared_tyre(m,c.T1+28*k,c.S3,item.raw,segment);
        }
    }
    PgxpGte::advance_overwritten_quads(tail);
    consume_model_iterations(tail);
    c.T7+=tail;c.T1+=28*tail;c.T3+=28*tail;
    c.V1+=28*tail;c.V0=first+28*items[tail].dest;
    skid_hits+=4*tail;
    return tail;
}

// A complete worker result can supply the four projection events directly.
// Pair indices follow actual game pointers, including non-adjacent links.
// Only the main thread replaces the strip and it cannot do so during a draw.
static bool ready_skid_points(RoadTransform pose,u32 from,u32 to,const u8* a,const u8* b,
                              float scale,u32 (&mac)[4][3],Vec3* camera,unsigned corner,
                              Vertex& start,direct::TyreSegment& segment){
    const auto& strip=skid_slots[skid_current];
    const u32 left=from-strip.first,right=to-strip.first;
    if(!Pgxp_Enabled||pose.matrix!=skid_pose||left>=32*28||right>=32*28||
       left%28||right%28||left<strip.begin*28||right<strip.begin*28)return false;
    const unsigned l=left/28,r=right/28;
    if(std::max(l,r)>=strip.ready.load(std::memory_order_acquire))return false;
    auto matches=[&](unsigned pair,const u8* src){
        return !std::memcmp(strip.xyz[2*pair],src,6)&&!std::memcmp(strip.xyz[2*pair+1],src+8,6);
    };
    if(!matches(l,a)||!matches(r,b))return false;
    segment={strip.pairs[l].vertices,strip.pairs[r].vertices};
    const unsigned order[]={2*l,2*l+1,2*r+1,2*r};
    for(unsigned i=0;i<4;++i){
        const auto& point=strip.projected[order[i]];
        SZ[i]=point.sz;
        if(i){SX[i-1]=point.sx;SY[i-1]=point.sy;}
        std::memcpy(mac[i],point.mac+1,12);
        camera[(corner+i)&3]=point.camera;
        PgxpGte::PushVertex(point.px,point.py,point.w,PgxpGte::PackXy(point.sx,point.sy),pose.serial,scale);
        PgxpGte::SetLastSurfaceDecal(4.f);
    }
    std::memcpy(V,b,6);
    const auto& last=strip.projected[2*r];
    FLAG=last.flags;
    MAC1=last.mac[1];MAC2=last.mac[2];MAC3=last.mac[3];
    IR1=last.ir[1];IR2=last.ir[2];IR3=last.ir[3];
    ProjectedCamera=last.camera;ProjectedCameraY=last.camera_y;
    const auto dp=CheckMac0(int64_t(last.divisor)*DQA+DQB);
    MAC0=int(dp);IR0=SatIR0(int(dp>>12));
    EndFlag();
    start=segment.first[0].make();
    skid_hits+=4;
    return true;
}

// Consume both ends of a tyre segment in one pass. The screen and depth
// FIFOs, precision sequence and world-space corners still advance four times.
void project_skid_points(RoadTransform pose,u32 from,u32 to,const u8* first,const u8* second,
                         float scale,u32 (&mac)[4][3],Vec3* camera,unsigned corner,Vertex& start,direct::TyreSegment& segment){
    if(ready_skid_points(pose,from,to,first,second,scale,mac,camera,corner,start,segment))return;
    for(unsigned i=0;i<4;++i){
        const unsigned index=i<2?i:3-i;
        const auto* pos=(i<2?first:second)+8*index;
        const u32 address=(i<2?from:to)+8*index;
        std::memcpy(V,pos,6);
        FLAG=0;
        const auto& r=cached_point<true>(pose,V,i==3,scale,256,address);
        std::memcpy(mac[i],r.mac+1,12);
        camera[(corner+i)&3]=r.camera;
        PgxpGte::SetLastSurfaceDecal(4.f);
        if(i==0)start=direct::CaptureSkidStart();
    }
    EndFlag();
}
#endif
void ProjectRoadPoint(u32 xy,u32 z,float scale,u32 mac[3]){
    project_road_point(road_transform(),xy,z,scale,mac,true);
}

// At shift 12 the GTE colour interpolator multiplies two signed halfwords
// and adds an 8-bit colour shifted by 16. The accumulator always fits int32.
static bool plain_colour(){
    if(IR0!=0)return false;
    for(int far:FC)if(far<-32768+255*16||far>32767)return false;
    return true;
}
static void plain_registers(u32 colour){
    MAC1=IR1=int(colour&255)<<4;
    MAC2=IR2=int(colour>>8&255)<<4;
    MAC3=IR3=int(colour>>16&255)<<4;
}
static void shade_rgb(u32 colour,bool limit){
    auto channel=[&](int channel,int byte,int& mac,int& ir){
        const int delta=int32_t(u32(FC[channel])-u32(byte<<4));
        const int step=SatIR(channel+1,delta,false);
        mac=(step*IR0+(byte<<16))>>12;
        ir=SatIR(channel+1,mac,limit);
    };
    channel(0,colour&255,MAC1,IR1);channel(1,(colour>>8)&255,MAC2,IR2);
    channel(2,(colour>>16)&255,MAC3,IR3);PushColor();
}
void MeshDpcs(int shift,bool limit){
    if(shift!=12){Dpcs(shift,limit);return;}
    FLAG=0;
    const u32 colour=u32(RGBC_R)|(u32(RGBC_G)<<8)|(u32(RGBC_B)<<16)|(u32(RGBC_CODE)<<24);
    if(plain_colour()){
        plain_registers(colour);RGB[0]=RGB[1];RGB[1]=RGB[2];RGB[2]=colour;
    }else{shade_rgb(colour,limit);EndFlag();}
}
void MeshDpct(int shift,bool limit){
    if(shift!=12){Dpct(shift,limit);return;}
    FLAG=0;
    if(plain_colour()){
        plain_registers(RGB[2]);
        for(auto& colour:RGB)colour=(colour&0xffffffu)|(u32(RGBC_CODE)<<24);
    }else{
        for(int i=0;i<3;++i)shade_rgb(RGB[0],limit);
        EndFlag();
    }
}
