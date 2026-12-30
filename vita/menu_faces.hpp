// Included in direct_materials.cpp. Only the front-end mesh loop uses
// this path. Its model matrix, lighting and reflection bytes are already
// finalized. No game callback can run in the consumed prefix.
void batch_menu_faces(Cpu& c, Memory& m){
    constexpr u32 cache=0x1f800000;
    const unsigned total=c.T8;
    if(!preview||owner||Display_RaceActive||!Pgxp_Enabled||!Pgxp_Culling||
       !Pgxp_MemoryTracking||c.S1!=cache||total<5||total>2048||c.T9!=12*total||
       (projection_tags::regs.general&0x33e0000u)||poll_countdown<12)return;
    const unsigned vertices=m.ReadU16(c.S3);
    if(!vertices||vertices>256||m.ReadU32(cache+4)>=m.ReadU32(cache+8))return;
    const u32 address=m.ReadU32(c.S3+24);
    const auto* faces=m.mapped_span(address,12*total,false);
    const auto* coords=m.mapped_span(cache+0xd0,8*vertices,false);
    if(!faces||!coords||(address&3)||projection_tags::word(c.S3+24))return;
    for(unsigned off:{4u,8u,12u,0x40u,0x88u})if(projection_tags::word(cache+off))return;
    const u8* tags=&projection_tags::word(cache+0xd0);
    if(std::any_of(tags,tags+2*vertices,[](u8 v){return v!=0;}))return;
    int16_t r[9];int tr[3],view[3];
    if(!geometry::Snapshot(geometry::TransformSerial(),r,tr,view))return;
    // These rotations fit in a signed 32-bit dot product for every
    // possible int16 coordinate. Keep unusual transforms on the full path.
    for(int i=0;i<9;i+=3)
        if(std::abs(int(r[i]))+std::abs(int(r[i+1]))+std::abs(int(r[i+2]))>65535)return;
    const int scale=int16_t(Gte_ReadControl(29));
    const int offset=int(m.ReadU32(cache+0x40)),limit=int(m.ReadU32(cache+0x88));
    const bool flip=m.ReadU32(cache+12)!=0;
    // Match the full-precision projection, including conversion to float
    // before winding, and use the original saturated integer depth for sorting.
    MenuPoint projected[256];
    for(unsigned i=0;i<vertices;++i){
        int16_t v[3];std::memcpy(v,coords+8*i,6);
        auto axis=[&](int j){
            const auto* a=r+3*j;
            const int sum=a[0]*v[0]+a[1]*v[1]+a[2]*v[2];
            return double(tr[j])+double(sum)*(1.0/4096.);
        };
        const double z=axis(2),w=std::max(1e-6,std::max(z,view[0]*.5));
        const double factor=std::min(0x1ffff/65536.,view[0]/w);
        auto screen=[&](int j){
            return std::clamp(float(view[j+1]/65536.+std::clamp(axis(j),-32768.,32767.)*factor),-1024.f,1023.f);
        };
        projected[i]={screen(0),screen(1),1.f/float(w),int(std::clamp(z,0.,65535.))};
    }
    // Retain the last accepted face and at least two final projections in
    // the original loop. They restore scratch, live registers, depth FIFO and
    // clip flags before any interrupt, including when the tail is back-facing.
    struct Accepted {unsigned index,depth,variant,flags,polls;};
    static std::array<Accepted,2048> accepted;
    unsigned size=0,polls=0;
    for(unsigned n=total;n>0 && polls+7<poll_countdown;){
        const auto i=--n;
        const u8* f=faces+12*i;
        if(f[3]>=vertices||f[4]>=vertices||f[5]>=vertices)return;
        const auto &a=projected[f[3]],&b=projected[f[4]],&d=projected[f[5]];
        double area=double(a.x)*(b.y-d.y)+double(b.x)*(d.y-a.y)+double(d.x)*(a.y-b.y);
        const unsigned before=polls++;
        if((flip?-area:area)<=.1)continue;
        const int depth=int(u32(std::clamp(int(int64_t(scale)*(a.sz+b.sz+d.sz))>>12,0,65535))+u32(offset));
        if(depth<0){++polls;continue;}
        if(depth>limit)continue;
        ++polls;
        const unsigned flags=f[0]|(unsigned(f[1])<<8);
        unsigned variant=m.ReadU16(c.S2+2*f[2]);
        if(variant){
            variant=(flags&0x8000)?variant>>8:variant&63;
            if(flags&0x3f0){
                variant&=(flags&0xfff)>>4;
                while(variant && !(variant&3)){variant>>=2;++polls;}
            }
        }
        accepted[size++]={i,unsigned(depth),variant&3,flags&0xfff,before};
    }
    if(size<2)return;
    while(size>1&&accepted[size-1].index<1)--size;
    if(size<2)return;
    const auto& tail=accepted[size-1];
    for(unsigned j=0;j+1<size;++j){
        const auto& a=accepted[j];const u8* f=faces+12*a.index;
        c.T0=address+12*a.index;c.T3=a.flags;c.A1=a.variant;
        c.T2=cache+8*f[3];c.T1=cache+8*f[4];c.A2=cache+8*f[5];
        MenuTriangle tri{{projected+f[3],projected+f[4],projected+f[5]},a.depth};
        draw_model_face<true>(c,m,&tri);
    }
    // D4 is entered after accepted faces only. The remaining loop begins
    // with that poll as well, so don't count a second one at this boundary.
    c.T8=tail.index+1;c.T9=c.T8*12;
    poll_countdown-=tail.polls;
}

// Halo clipping uses packed six-byte coordinates and a nonzero world
// scale. Preserve the padding in each scratch slot and the live addresses
// used by the following NCLIP and flare code. No poll occurs in this span.
bool load_preview_halo(Cpu& c,Memory& m){
    constexpr u32 scratch=0x1f8000ac;
    if(!preview||owner||Display_RaceActive||c.S2!=0x1f800000u||
       (projection_tags::regs.general&((1u<<18)|(1u<<30)))||
       (c.FP&1)||(c.FP&0x1fffffffu)>0x200000u-1536||
       !projection_tags::scalar_words<6>(scratch))return false;
    const auto* base=m.mapped_span(c.FP,1536,false);
    auto* dest=m.mapped_span(scratch,24,true);
    if(!base||!dest)return false;
    const u32 a=c.V1*6,b=c.A1*6,d=c.A2*6;
    if(!projection_tags::scalar_words<2>(c.FP+a)||
       !projection_tags::scalar_words<2>(c.FP+b)||
       !projection_tags::scalar_words<2>(c.FP+d))return false;
    std::memcpy(dest,base+a,6);
    std::memcpy(dest+8,base+b,6);
    std::memcpy(dest+16,base+d,6);
    if(!geometry::load_car_triangle(m,scratch,scratch+8,scratch+16))return false;
    c.A0=scratch;c.V1=scratch+8;c.V0=scratch+16;
    projection_tags::regs.general&=~0x1cu;
    return true;
}
