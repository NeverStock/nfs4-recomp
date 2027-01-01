// Included in the GTE implementation. A preview contains no architectural
// registers or memory references. Only the render thread publishes results
// into the GTE FIFOs and the game's original draw lists.
struct ProjectionPreview {
    uint64_t transform=0;
    u32 divisor=0;
    int16_t x=0,y=0,z=0,sx=0,sy=0;
    u16 sz=0;
    u32 flags=0;
    int mac[4]{},ir[4]{};
    float px=0,py=0,w=0;
    Vec3 camera{};
    double camera_y=0;
};
struct PreviewTransform {
    int16_t rotation[9];
    int translation[3], ox, oy;
    u32 h;
    uint64_t key;
};

static double preview_coordinate(int64_t value){
    const auto low=static_cast<int32_t>(value);
    if(value==low)return static_cast<double>(low)/4096.;
    const auto high=static_cast<int32_t>(value>>32);
    return static_cast<double>(high)*1048576.+static_cast<double>(static_cast<u32>(value))/4096.;
}

static inline int64_t preview_row(const PreviewTransform& pose,const int16_t (&xyz)[3],unsigned i){
    const auto* r=pose.rotation+3*i;
    return int64_t(pose.translation[i])*4096+
           int64_t(r[0])*xyz[0]+int64_t(r[1])*xyz[1]+int64_t(r[2])*xyz[2];
}
static inline void project_preview(const PreviewTransform& pose,const int64_t (&accum)[3],ProjectionPreview& point){
    const double x=preview_coordinate(accum[0]);
    point.camera_y=preview_coordinate(accum[1]);
    const double z=preview_coordinate(accum[2]);
    point.camera={float(x),float(point.camera_y),float(z)};
    const double w=std::max({1.e-6,z,pose.h*.5});
    const double ratio=std::min(0x1ffff/65536.,pose.h/w);
    const auto precise=[&](double value,int offset){
        return std::clamp(float(offset/65536.+std::clamp(value,-32768.,32767.)*ratio),-1024.f,1023.f);
    };
    point.px=precise(x,pose.ox);
    point.py=precise(point.camera_y,pose.oy);
    point.w=float(w);
}

static ProjectionPreview calculate_preview(const PreviewTransform& pose,const int16_t (&xyz)[3]){
    ProjectionPreview point{};
    point.transform=pose.key;
    point.x=xyz[0];point.y=xyz[1];point.z=xyz[2];
    int64_t accum[3];
    for(unsigned i=0;i<3;++i){
        auto& value=accum[i];
        value=preview_row(pose,xyz,i);
        if(value>=1LL<<43)point.flags|=1u<<(30-i);
        else if(value<-(1LL<<43))point.flags|=1u<<(27-i);
        const auto channel=static_cast<int>(value>>12);
        point.mac[i+1]=channel;
        point.ir[i+1]=std::clamp(channel,-32768,32767);
        if(channel!=point.ir[i+1])point.flags|=1u<<(24-i);
    }
    point.sz=static_cast<u16>(std::clamp(point.mac[3],0,65535));
    if(point.sz!=point.mac[3])point.flags|=1u<<18;
    if(pose.h>=2u*point.sz){
        point.divisor=0x1ffff;
        point.flags|=1u<<17;
    }else{
        point.divisor=projection_quotient(pose.h,point.sz,Unr);
    }
    auto screen=[&](int ir,int offset,unsigned flag){
        const auto value=int64_t(point.divisor)*ir+offset;
        if(value>0x7fffffffLL)point.flags|=1u<<16;
        else if(value< -0x80000000LL)point.flags|=1u<<15;
        point.mac[0]=static_cast<int>(value);
        const int coord=static_cast<int>(value>>16);
        const int clipped=std::clamp(coord,-1024,1023);
        if(coord!=clipped)point.flags|=1u<<flag;
        return static_cast<int16_t>(clipped);
    };
    point.sx=screen(point.ir[1],pose.ox,14);
    point.sy=screen(point.ir[2],pose.oy,13);
    project_preview(pose,accum,point);
    return point;
}

enum class RoadPreviewState {Idle, Pending, Ready};
struct PreviewVertices {
    std::array<bool,256> selected{};
    std::array<u8,256> indices;
    unsigned count=0;

    void add(u8 index){
        if(selected[index])return;
        selected[index]=true;
        indices[count++]=index;
    }
};

struct RoadPreviewBatch {
    PreviewTransform transform{};
    PreviewVertices vertices{};
    int16_t xyz[256][3]{};
    std::array<ProjectionPreview,256> projections;
    u32 first_face=0,last_face=0;
    bool car=false;
};
static std::atomic<RoadPreviewState> preview_state{RoadPreviewState::Idle};
static RoadPreviewBatch road_preview;
static unsigned preview_batches=0,preview_hits=0;
static unsigned model_preview_batches=0,model_preview_hits=0;

#ifdef NFS4_DIRECT_DRAWS
// A strip normally has 23 or 24 pairs of tyre endpoints. Use the existing
// list worker. It never follows guest pointers or changes GTE state.
// A draw only needs the two vertices, the two horizontal clip tests
// and a partial depth sum. Keep those together for the strip consumer.
struct SkidPair {
    direct::TyreVertex vertices[2];
    unsigned sides,depth;
};
static direct::TyreVertex tyre_vertex(const ProjectionPreview& p){
    // Preserve the exact reciprocal round trip used by ground().
    const float q=(1.f/p.w)/direct::tyre_scale,z=1.f/q;
    const float depth=q==1?0.f:1.f/std::max(1.f,z-std::min(16.f,z*.04f));
    return {p.px,p.py,q,depth};
}
static unsigned tyre_sides(int x,int z){
    return unsigned(x<z)|(unsigned(int32_t(0u-u32(x))<z)<<1);
}
static SkidPair skid_pair(const ProjectionPreview& a,const ProjectionPreview& b){
    return {{tyre_vertex(a),tyre_vertex(b)},tyre_sides(a.mac[1],a.mac[3])|tyre_sides(b.mac[1],b.mac[3]),
            unsigned(a.sz+b.sz)};
}

// Only a prefix that the terminal quad overwrites can use this path. Classify
// both endpoints with the same signed MAC results as the GTE. Defer Y and
// perspective until a visible link actually needs these vertices.
struct TyreProjection {
    int64_t x[2],z[2];
    void classify(const PreviewTransform& pose,const u8* bytes,SkidPair& pair){
        pair.sides=pair.depth=0;
        for(unsigned k=0;k<2;++k){
            int16_t xyz[3];
            std::memcpy(xyz,bytes+k*8,6);
            x[k]=preview_row(pose,xyz,0);
            z[k]=preview_row(pose,xyz,2);
            const int depth=int(z[k]>>12);
            pair.sides|=tyre_sides(int(x[k]>>12),depth);
            pair.depth+=unsigned(std::clamp(depth,0,65535));
        }
    }
    void emit(const PreviewTransform& pose,const u8* bytes,SkidPair& pair)const{
        for(unsigned k=0;k<2;++k){
            int16_t xyz[3];
            std::memcpy(xyz,bytes+k*8,6);
            const int64_t accum[]={x[k],preview_row(pose,xyz,1),z[k]};
            ProjectionPreview point;
            project_preview(pose,accum,point);
            pair.vertices[k]=tyre_vertex(point);
        }
    }
};
struct SkidPreview {
    PreviewTransform transform{};
    int16_t xyz[64][3];
    ProjectionPreview projected[64];
    SkidPair pairs[32];
    u32 first=0;
    unsigned count=0,begin=0;
    std::atomic<unsigned> ready{0};
    std::atomic<bool> requested{false};
};
static SkidPreview skid_slots[2];
// The worker never reads these two fields. Only a verified camera can
// promote a prediction and associate it with a current projection key.
static unsigned skid_current=0;
static uint64_t skid_pose=0;
static unsigned skid_batches=0,skid_hits=0;
static bool start_strip(Memory& m,SkidPreview& strip,u32 first,unsigned count,unsigned begin,
                        const PreviewTransform& transform){
    if(strip.ready.load(std::memory_order_acquire)!=strip.count)return false;
    const auto* src=m.mapped_span(first,28*(count-1)+16,false);
    if(!src)return false;
    strip.first=first;
    strip.count=count;
    strip.begin=begin;
    for(unsigned i=begin;i<count;++i){
        std::memcpy(strip.xyz[2*i],src+28*i,6);
        std::memcpy(strip.xyz[2*i+1],src+28*i+8,6);
    }
    strip.transform=transform;
    strip.ready.store(0,std::memory_order_relaxed);
    strip.requested.store(true,std::memory_order_release);
    return true;
}
// The controller walks a contiguous array backwards. Predict only the
// adjacent record. No guest read or register change happens on the worker.
// The game still checks slice membership, distance and each live link.
static bool predict_strip(Memory& m,const Cpu& c,SkidPreview& next,PreviewTransform pose){
    if(!c.S5||c.S5>4096||c.S6!=c.S4+36||(c.S4&3)||
       (c.S2&0x1fffffffu)<0x2b0||next.ready.load(std::memory_order_acquire)!=next.count)return false;
    const u32 address=c.S2-0x2b0;
    const auto* strip=m.mapped_span(address,16,false);
    const auto* view=m.mapped_span(c.S4,48,false);
    if(!strip||!view)return false;
    u16 n;
    std::memcpy(&n,strip+12,2);
    if(n<12||n>24)return false;
    auto word=[](const u8* p){u32 x;std::memcpy(&x,p,4);return x;};
    int32_t delta[3];
    for(unsigned i=0;i<3;++i)delta[i]=int32_t(word(strip+4*i)-word(view+36+4*i));
    for(unsigned i=0;i<3;++i){
        u32 result=0;
        for(unsigned j=0;j<3;++j){
            const int32_t a=int32_t(word(view+12*j+4*i));
            result+=u32((int64_t(a)*delta[j]+0x8000)>>16);
        }
        pose.translation[i]=int32_t(result)>>6;
    }
    pose.key=0;
    return start_strip(m,next,address+16,n,0,pose);
}
void preview_skid_strip(Memory& m,const Cpu& c,RoadTransform pose){
    const u32 first=c.S2+16,count=c.S0;
    if(count<12||count>32||(first&3)||(first&0x1fffffffu)>=0x200000||
       (skid_slots[skid_current].first==first&&skid_pose==pose.matrix)||!ensure_list_worker())return;
    PreviewTransform t{};
    std::copy_n(RT,9,t.rotation);
    std::copy_n(TR,3,t.translation);
    t.h=H;t.ox=OFX;t.oy=OFY;t.key=pose.matrix;
    const auto& next=skid_slots[1-skid_current];
    const auto& guess=next.transform;
    const bool hit=next.first==first&&next.count==count&&guess.h==t.h&&guess.ox==t.ox&&guess.oy==t.oy&&
                   !std::memcmp(guess.translation,t.translation,sizeof(t.translation))&&
                   !std::memcmp(guess.rotation,t.rotation,sizeof(t.rotation));
    if(hit)skid_current=1-skid_current;
    else if(!start_strip(m,skid_slots[skid_current],first,count,3,t))return;
    skid_pose=pose.matrix;
    const bool pending=predict_strip(m,c,skid_slots[1-skid_current],t);
    static unsigned predictions=0;
    predictions+=hit;
    if(++skid_batches==2048){
        if(race_test_enabled())log_line("Tyre strip projection: %u prepared vertices in 2048 strips, %u predictions",skid_hits,predictions);
        skid_hits=skid_batches=predictions=0;
    }
    if(hit&&!pending)return;
    signal_list_worker();
}
static void run_skid_preview(){
  for(auto& strip:skid_slots){
    if(!strip.requested.exchange(false,std::memory_order_acquire))continue;
    const unsigned count=strip.count;
    // Publish pairs as they become available. After publishing the last pair
    // do not touch the batch again until a new request is acquired.
    for(unsigned i=strip.begin;i<count;++i){
        for(unsigned k:{2*i,2*i+1})
            strip.projected[k]=calculate_preview(strip.transform,strip.xyz[k]);
        strip.pairs[i]=skid_pair(strip.projected[2*i],strip.projected[2*i+1]);
        strip.ready.store(i+1,std::memory_order_release);
    }
  }
}
static const ProjectionPreview* skid_preview_for(u32 address,uint64_t pose,const int16_t* xyz){
    const auto& strip=skid_slots[skid_current];
    const u32 off=address-strip.first;
    if(off>=32*28||pose!=skid_pose)return nullptr;
    const unsigned pair=off/28,side=off%28;
    if((side!=0&&side!=8)||pair<strip.begin||pair>=strip.ready.load(std::memory_order_acquire))return nullptr;
    const auto& point=strip.projected[2*pair+(side>>3)];
    if(point.x!=xyz[0]||point.y!=xyz[1]||point.z!=xyz[2])return nullptr;
    ++skid_hits;
    return &point;
}
#endif

void run_road_preview(){
#ifdef NFS4_DIRECT_DRAWS
    run_skid_preview();
#endif
    if(preview_state.load(std::memory_order_acquire)!=RoadPreviewState::Pending)return;
    for(unsigned i=0;i<road_preview.vertices.count;++i){
        const auto index=road_preview.vertices.indices[i];
        road_preview.projections[index]=calculate_preview(road_preview.transform,road_preview.xyz[index]);
    }
    preview_state.store(RoadPreviewState::Ready,std::memory_order_release);
}

static void publish_preview(uint64_t key){
    auto& transform=road_preview.transform;
    std::copy_n(RT,9,transform.rotation);
    std::copy_n(TR,3,transform.translation);
    transform.ox=OFX;
    transform.oy=OFY;
    transform.h=H;
    transform.key=key;
    preview_state.store(RoadPreviewState::Pending,std::memory_order_release);
    signal_list_worker();
}

void prefetch_road_group(Memory& mem,u32 cache,bool strips){
    if(race_test_serial_lists()||preview_state.load(std::memory_order_acquire)==RoadPreviewState::Pending||
       !mem.mapped_span(cache+0xe0,strips?0x26:0x1c,false))return;
    auto list=mem.ReadU32(cache+(strips?0x100:0xe8));
    const auto base=mem.ReadU32(cache+0xe0);
    if((list&0x1fffffffu)>=0x200000||(base&0x1fffffffu)>=0x200000)return;
    const auto* points=mem.mapped_span(base,256*8,false);
    if(!points)return;
    PreviewVertices vertices{};
    if(strips){
        const unsigned strips_left=mem.ReadU16(cache+0x104);
        if(!strips_left||strips_left>64)return;
        unsigned faces=0;
        for(unsigned i=0;i<strips_left;++i){
            if((list&0x1fffffffu)>=0x200000)return;
            const auto* strip=mem.mapped_span(list,4,false);
            if(!strip)return;
            const unsigned count=strip[2];
            for(unsigned j=0;j<=count;++j){
                vertices.add(u8(strip[0]+j));
                vertices.add(u8(strip[1]+j));
            }
            faces+=count;
            list+=strip[3];
        }
        if(faces<8)return;
    }else{
        const auto count=mem.ReadU8(cache+0xe7);
        if(count<8)return;
        const auto* quads=mem.mapped_span(list,count*6,false);
        if(!quads)return;
        for(unsigned i=0;i<count;++i)
            for(unsigned j=2;j<6;++j)vertices.add(quads[6*i+j]);
    }
    if(!ensure_list_worker())return;
    auto& job=road_preview;
    job.car=false;
    job.vertices=vertices;
    const u16 translation[]={mem.ReadU16(cache+0xf4),mem.ReadU16(cache+0xf6),mem.ReadU16(cache+0xf8)};
    for(unsigned i=0;i<vertices.count;++i){
        const auto index=vertices.indices[i];
        auto& position=job.xyz[index];
        std::memcpy(position,points+8*index,sizeof(position));
        for(unsigned axis=0;axis<3;++axis)position[axis]=int16_t(u16(position[axis]+translation[axis]));
    }
    // Bind this snapshot to a transform serial only when the original draw
    // calls the GTE. Preparing a group must not allocate an extra serial.
    publish_preview(0);
    ++preview_batches;
}

static void prefetch_model_faces(Memory& mem,u32 record,unsigned remaining,RoadTransform pose,const u8* vertices){
    if(remaining<8||race_test_serial_lists())return;
    auto& job=road_preview;
    const auto current=preview_state.load(std::memory_order_acquire);
    if(current==RoadPreviewState::Pending)return;
    if(current==RoadPreviewState::Ready&&job.car&&job.transform.key==pose.matrix&&
       record<=job.first_face&&record>=job.last_face)return;
    const unsigned count=std::min(remaining,16u);
    const u32 end=record-12*(count-1);
    if((end&0x1fffffffu)>=0x200000||(record&0x1fffffffu)>=0x200000)return;
    const auto* faces=mem.mapped_span(end,12*count,false);
    if(!faces||!ensure_list_worker())return;
    job.car=true;
    job.first_face=record;
    job.last_face=end;
    job.vertices.selected.fill(false);
    job.vertices.count=0;
    for(unsigned i=0;i<count;++i)
        for(unsigned j=3;j<=5;++j)job.vertices.add(faces[12*i+j]);
    for(unsigned i=0;i<job.vertices.count;++i){
        const auto index=job.vertices.indices[i];
        std::memcpy(job.xyz[index],vertices+8*index,sizeof(job.xyz[index]));
    }
    publish_preview(pose.matrix);
    ++model_preview_batches;
}

static const ProjectionPreview* road_preview_for(unsigned index,uint64_t key,const int16_t* xyz,bool car){
    if(index>=road_preview.vertices.selected.size()||preview_state.load(std::memory_order_acquire)!=RoadPreviewState::Ready||
       car!=road_preview.car||!road_preview.vertices.selected[index])return nullptr;
    auto& transform=road_preview.transform;
    if(!transform.key){
        if(transform.h!=H||transform.ox!=OFX||transform.oy!=OFY||
           std::memcmp(transform.rotation,RT,sizeof(transform.rotation))||
           std::memcmp(transform.translation,TR,sizeof(transform.translation)))return nullptr;
        transform.key=key;
    }
    if(transform.key!=key)return nullptr;
    const auto& point=road_preview.projections[index];
    if(xyz[0]!=point.x||xyz[1]!=point.y||xyz[2]!=point.z)return nullptr;
    if(car)++model_preview_hits;else ++preview_hits;
    return &point;
}

void report_road_preview(){
    log_line("World list projection: %u prepared vertices, %u submitted groups",preview_hits,preview_batches);
    log_line("Car list projection: %u prepared vertices, %u submitted groups",model_preview_hits,model_preview_batches);
    preview_hits=preview_batches=0;
    model_preview_hits=model_preview_batches=0;
}
