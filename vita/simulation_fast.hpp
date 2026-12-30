#pragma once
// Included from world.cpp inside nfs4vita. The game passes its live register
// file between routines, including temporary registers and caller stack slots.
namespace simulation {
inline u32 rounded(u32 x,u32 y){
    return u32((int64_t(int32_t(x))*int32_t(y)+0x8000)>>16);
}
inline u32 read(const u8* p,unsigned off=0){
    u32 value;
    std::memcpy(&value,p+off,4);
    return value;
}
template<unsigned N> void write(u8* p,u32 address,const u32 (&values)[N]){
    std::memcpy(p,values,sizeof(values));
    std::memset(&projection_tags::word(address),0,N);
}
inline bool crosses(u32 first,u32 size,u32 second,u32 bytes){
    // Only called after both ranges have been mapped successfully.
    if(((first^second)&0x1f800000u)!=0)return false;
    return overlap(first,size,second,bytes);
}
inline bool inside_quad(const u8* q,u32 x,u32 z){
    auto inside=[&](unsigned from,unsigned to){
        const u32 bx=read(q,to),bz=read(q,to+8);
        return int32_t(rounded(read(q,from)-bx,z-bz)-rounded(x-bx,read(q,from+8)-bz))<=0;
    };
    return inside(0x14,0x20)&&inside(8,0x14)&&inside(0x20,0x2c)&&inside(0x2c,8);
}
}

// The clip test transforms the object's bounding sphere into the current
// camera. Preserve each fixed-point rounding, both stack frames and the
// temporaries returned by transform. No culling thresholds are changed.
bool object_clipped(Cpu& c,Memory& m){
    using namespace simulation;
    constexpr u32 table=0x8013e7acu;
    const u32 stack=c.SP-128,origin=c.A2,view=c.A0+0x38;
    if(((stack|origin|view)&3)||(projection_tags::regs.general&0xa01f0070u)||
       projection_tags::word(table)||crosses(stack,128,table,4))return false;
    const u32 bounds=m.ReadU32(table)+4+8*c.A1;
    const auto* offset=m.mapped_span(bounds,8,false);
    const auto* input=m.mapped_span(origin,12,false);
    const auto* camera=m.mapped_span(view,48,false);
    if(!offset||!input||!camera||(bounds&3)||crosses(stack,128,bounds,8)||
       crosses(stack,128,origin,12)||crosses(stack,128,view,48)||
       !projection_tags::scalar_words<2>(bounds)||!projection_tags::scalar_words<3>(origin)||
       !projection_tags::scalar_words<12>(view))return false;
    auto* frame=m.mapped_span(stack,128,true);
    if(!frame)return false;
    int16_t sphere[4];
    std::memcpy(sphere,offset,sizeof(sphere));
    u32 xyz[3],translated[3],basis[3],rotated[3];
    for(unsigned i=0;i<3;++i){
        xyz[i]=read(input,4*i)+(u32(sphere[i])<<10);
        basis[i]=read(camera,4*i);
    }
    for(unsigned i=0;i<3;++i){
        const auto* column=camera+12+4*i;
        rotated[i]=rounded(xyz[0],read(column))+rounded(xyz[1],read(column,12))+
                   rounded(xyz[2],read(column,24));
        translated[i]=basis[i]+rotated[i];
    }
    translated[2]+=u32(sphere[3])<<10;
    const u32 outer[]={c.S0,c.RA},inner[]={bounds,c.S1,c.S2,c.S3,c.S4,0x800c99b8u};
    write(frame+16,stack+16,rotated);
    write(frame+32,stack+32,inner);
    write(frame+72,stack+72,xyz);
    write(frame+88,stack+88,translated);
    write(frame+104,stack+104,basis);
    write(frame+120,stack+120,outer);
    c.A0=xyz[2];c.A1=read(camera,44);
    fixed_product(c);
    c.T0=rotated[2];c.A3=rotated[1];
    c.A0=basis[1];c.A1=basis[2];c.A2=translated[0];c.V1=translated[2];
    c.V0=int32_t(c.V1)<int32_t(c.A2)||int32_t(c.V1)<int32_t(0u-c.A2);
    projection_tags::regs.general&=~0xffcu;
    projection_tags::regs.special=0;
    return true;
}

// Pack only the arithmetic prefix. Keep the subsequent control register
// loads in their original order, including the matrix's last padding word.
bool world_matrix(Cpu& c,Memory& m){
    using namespace simulation;
    const u32 src=c.A0,dst=c.A1;
    if(((src|dst)&3)||crosses(src,36,dst,20))return false;
    const auto* in=m.mapped_span(src,36,false);
    auto* out=m.mapped_span(dst,20,false);
    if(!in||!out||!projection_tags::scalar_words<9>(src)||
       !projection_tags::scalar_words<5>(dst)||!m.mapped_span(dst,18,true))return false;
    int32_t data[9];
    std::memcpy(data,in,sizeof(data));
    u16 packed[9];
    for(unsigned i=0;i<3;++i)for(unsigned j=0;j<3;++j)
        packed[3*i+j]=u16(data[3*j+i]>>4);
    std::memcpy(out,packed,sizeof(packed));
    c.V0=u32(data[2]>>4);c.V1=u32(data[5]>>4);
    c.A2=u32(data[7]>>4);c.A0=u32(data[8]>>4);
    projection_tags::regs.general&=~0x5cu;
    return true;
}

// The glow pass transposes the body matrix and reflects its Y row
// after shifting. Leave the two bytes of control-register padding alone.
bool car_light_transform(Cpu& c,Memory& m){
    using namespace simulation;
    const u32 src=c.S0,pos=c.S1,dst=c.S2+20,shift=0x8013ee7cu;
    if(((src|pos|dst)&3)||crosses(dst,32,src,36)||crosses(dst,32,pos,12)||
       crosses(dst,32,shift,4)||projection_tags::word(shift))return false;
    const auto* in=m.mapped_span(src,36,false);
    const auto* xyz=m.mapped_span(pos,12,false);
    auto* out=m.mapped_span(dst,32,true);
    if(!in||!xyz||!out||!projection_tags::scalar_words<9>(src)||
       !projection_tags::scalar_words<3>(pos)||!projection_tags::scalar_words<4>(dst))return false;
    int32_t matrix[9];
    std::memcpy(matrix,in,sizeof(matrix));
    u16 packed[9];
    for(unsigned i=0;i<3;++i)for(unsigned j=0;j<3;++j){
        const int32_t k=matrix[3*j+i]>>4;
        packed[3*i+j]=u16(i==1?-k:k);
    }
    std::memcpy(out,packed,sizeof(packed));
    c.V1=m.ReadU32(shift);
    auto component=[&](unsigned off){return u32(int32_t(read(xyz,off))>>(c.V1&31));};
    const u32 translation[]={component(0),0u-component(4),component(8)};
    write(out+20,dst+20,translation);
    c.V0=translation[2];c.A0=u32(matrix[5]>>4);c.A1=u32(matrix[8]>>4);
    projection_tags::regs.general&=~0x3cu;
    // The ninth element shares a word with an unrelated projected
    // halfword. Update its shadow exactly like the scalar half-store.
    if(Pgxp_CpuTracking&&projection_tags::word(dst+16)){
        projection_tags::scalar(5,c.A1);
        PgxpCpu_Sh(5,dst+16,c.A1);
    }
    return true;
}

// The 51 halfword stores are indivisible only when no poll can run a
// callback. A tagged destination still needs the original partial stores.
bool clear_car_slots(Cpu& c,Memory& m){
    constexpr unsigned count=51;
    const u32 start=c.V0-2*(count-1);
    if(c.A0!=count-1||start!=0x801207f8u||(projection_tags::regs.general&0x14u)||
       available_model_iterations(count)!=count||!projection_tags::scalar_words<26>(start))return false;
    auto* dst=m.mapped_span(start,count*2,true);
    if(!dst)return false;
    std::memset(dst,0,2*count);
    c.V0=start-2;c.A0=~0u;
    consume_model_iterations(count);
    return true;
}

bool world_translation(Cpu& c,Memory& m){
    using namespace simulation;
    const u32 src=c.A0,dst=c.A1+20;
    if((src|dst)&3)return false;
    const auto* in=m.mapped_span(src,12,false);
    if(!in||!projection_tags::scalar_words<3>(src))return false;
    auto* out=m.mapped_span(dst,12,true);
    if(!out)return false;
    const u32 v[]={u32(int32_t(read(in))>>10),u32(int32_t(read(in,4))>>10),
                   u32(int32_t(read(in,8))>>10)};
    write(out,dst,v);
    c.V0=v[0];c.V1=v[1];c.A0=v[2];
    projection_tags::regs.general&=~0x1cu;
    return true;
}

// Body parts copy a 3x3 orientation matrix. Keep the scalar loop if there
// could be an interrupt, an overlapping forward copy or a projected word.
bool copy_car_rotation(Cpu& c,Memory& m){
    auto& regs=projection_tags::regs;
    if(((c.A0|c.A1)&3)||(regs.general&0x30u)||available_model_iterations(9)!=9||
       simulation::crosses(c.A0,36,c.A1,36))return false;
    const auto* src=m.mapped_span(c.A0,36,false);
    if(!src||!projection_tags::scalar_words<9>(c.A0))return false;
    auto* dst=m.mapped_span(c.A1,36,true);
    if(!dst)return false;
    c.V0=simulation::read(src,32);
    std::memcpy(dst,src,36);
    std::memset(&projection_tags::word(c.A1),0,9);
    c.A0+=36;c.A1+=36;c.A2=c.V1=~0u;
    regs.general&=~0x7cu;
    consume_model_iterations(9);
    return true;
}

// The cached quad is valid exactly while all four rounded edge tests pass.
// A boundary crossing still needs the game's complete slice search.
bool cached_ground_quad(Cpu& c,Memory& m){
    using namespace simulation;
    auto& regs=projection_tags::regs;
    const u32 point=c.A0,pos=c.A1,save=c.SP-0x18;
    if(!c.A2||((point|pos|save)&3)||(regs.general&0xa00f0030u))return false;
    const auto* xyz=m.mapped_span(point,12,false);
    const auto* q=m.mapped_span(pos,0x7c,false);
    if(!q||!xyz||!read(q,0x78)||projection_tags::word(pos+0x78)||
       projection_tags::word(point)||projection_tags::word(point+8)||
       !projection_tags::scalar_words<12>(pos+8)||
       crosses(save,20,point,12)||crosses(save,20,pos,0x7c)||crosses(point,12,pos,0x7c))return false;
    const u32 x=read(xyz);
    if(!inside_quad(q,x,read(xyz,8)))return false;
    auto* stack=m.mapped_span(save,20,true);
    if(!stack)return false;
    const u32 saved[]={c.S0,c.S1,c.S2,c.S3,c.RA};
    write(stack,save,saved);
    m.WriteU8(pos+0x5b,3);
    m.WriteU8(pos+0x76,2);
    m.WriteU8(pos+0x59,0);
    m.WriteU8(pos+0x58,0);
    projection_tags::word(pos+0x58)=projection_tags::word(pos+0x76)=0;
    c.V1=read(q,0x34);c.A2=x;
    c.A0=x-read(q,8);c.A1=c.V1-read(q,0x10);
    fixed_product(c);
    c.V0=0;
    regs.general&=~0xf7cu;regs.special=0;
    return true;
}

// In the wall search, consecutive angles often stay on one passable quad.
// Test every angle, in order, with the game's integer sine table and four
// individually rounded products. On a cache hit only the angle is carried
// between probes. The last successful probe runs in full to materialize
// registers, temporary stack slots and tags before a miss or interrupt.
unsigned skip_camera_probes(Cpu& c,Memory& m,int step){
    using namespace simulation;
    constexpr u32 table=0x80138754u;
    // Before the angular search the camera walks a straight line in up
    // to 128 increments. Both loops use the same surface and slope tests.
    const bool linear=step==0;
    const u32 base=c.SP-120,bytes=120+0x110,view=linear?c.S1:c.S2;
    if(linear&&c.S0>=126)return 0;
    const unsigned budget=available_model_iterations(linear?127-c.S0:512);
    if(budget<2||c.S3>=4||view!=0x80110570u+0x110u*c.S3||c.A0!=(linear?c.SP+0x98:c.S1)||
       (base&3)||(projection_tags::regs.general&0x200f0010u))return 0;
    auto* stack=m.mapped_span(base,bytes,true);
    if(!stack||crosses(base,bytes,view,4)||crosses(base,bytes,table,1028))return 0;
    const auto* sp=stack+120;
    const auto* q=sp+16;
    const u32 surface=read(q,0x78);
    // The cached ground routine sets the left normal's key to 3.
    if(!surface||q[0x5a]||m.ReadU16(c.SP+20)!=3||
       !projection_tags::scalar_words<31>(c.SP+16)||
       !projection_tags::scalar_words<3>(c.SP+0x98)||
       !projection_tags::scalar_words<3>(c.SP+0xb8)||projection_tags::word(view))return 0;
    const auto* flags=m.mapped_span(surface,1,false);
    if(!flags||!(*flags&15)||crosses(base,bytes,surface,1))return 0;
    const u32 car=m.ReadU32(view);
    const auto* vehicle=m.mapped_span(car,0xa8,false);
    if(!vehicle||(car&3)||crosses(base,bytes,car,0xa8)||
       int16_t(m.ReadU16(car+12))!=int8_t(vehicle[8+0x5b])||
       projection_tags::word(car+12)||!projection_tags::scalar_words<3>(car+8+0x5c))return 0;
    if((*flags&0x80)&&(projection_tags::word(car+0xa4)||
       int32_t(read(q,12)-read(vehicle,0xa4))>0x38000))return 0;
    u32 dot=0;
    for(unsigned k=0x5c;k<0x68;k+=4)dot+=rounded(read(q,k),read(vehicle,k+8));
    if(int32_t(dot)<=0xb4fc)return 0;
    const u32 dx=read(sp,0xb8),dz=read(sp,0xc0),ox=read(sp,0x98),oz=read(sp,0xa0);
    if(linear){
        // Keep the final point on this quad in the original loop. It
        // writes the normals, scratch slots and all visible registers.
        // Check each intermediate position with the original rounding.
        unsigned n=0;
        u32 x=ox,z=oz;
        while(n<budget&&inside_quad(q,x-=dx,z-=dz))++n;
        if(n<2)return 0;
        --n;
        const u32 xyz[]={ox-dx*n,read(sp,0x9c)-read(sp,0xbc)*n,oz-dz*n};
        write(stack+120+0x98,c.SP+0x98,xyz);
        c.S0+=n;
        consume_model_iterations(n);
        return n;
    }
    const auto* sine=m.mapped_span(table,1028,false);
    if(!sine)return 0;
    const auto* tags=&projection_tags::word(table);
    unsigned polls=0,skip=0,consume=0;
    for(int angle=int32_t(c.S1);angle>=-1019&&angle<=1019;angle+=step){
        const unsigned quadrant=(u32(angle)>>8)&3,phase=u32(angle)&255;
        const unsigned index=quadrant&1?256-phase:phase;
        // intsincos has a second poll on its negative-cosine branch.
        const bool negative=quadrant==1||quadrant==2;
        const unsigned next=polls+1+unsigned(negative);
        if(next>budget||tags[index]||tags[256-index])break;
        u32 s=read(sine,index*4),k=read(sine,(256-index)*4);
        if(quadrant>=2)s=0u-s;
        if(negative)k=0u-k;
        const u32 x=ox+rounded(k,dx)-rounded(s,dz);
        const u32 z=oz+rounded(s,dx)+rounded(k,dz);
        if(!inside_quad(q,x,z))break;
        consume=polls;
        polls=next;
        ++skip;
    }
    if(skip<2)return 0;
    c.A0=c.S1+=u32(step)*(skip-1);
    consume_model_iterations(consume);
    return skip-1;
}

// The two calls through the normal cache have no callbacks on a hit.
// If either normal must be rebuilt, run the original calculation in order.
bool cached_camera_slope(Cpu& c,Memory& m){
    using namespace simulation;
    auto& regs=projection_tags::regs;
    const u32 view=0x80110570u+c.A0*0x110u,left=c.A1,sp=c.SP-0x50;
    if(c.A0>=4||((sp|left)&3)||(regs.general&0xa0070030u))return false;
    const auto* table=m.mapped_span(view,4,false);
    if(!table||projection_tags::word(view))return false;
    const u32 right=read(table)+8;
    if((right&3)||crosses(sp-0x28,0x78,view,4))return false;
    u32 normals[2][3];
    for(unsigned i=0;i<2;++i){
        const u32 address=i?right:left;
        const auto* p=m.mapped_span(address,0x68,false);
        if(!p||crosses(sp-0x28,0x78,address,0x68)||
           int16_t(m.ReadU16(address+4))!=int8_t(p[0x5b])||
           projection_tags::word(address+4)||!projection_tags::scalar_words<3>(address+0x5c))return false;
        std::memcpy(normals[i],p+0x5c,12);
    }
    const auto& a=normals[0];
    const auto& b=normals[1];
    const auto dot=rounded(a[0],b[0])+rounded(a[1],b[1])+rounded(a[2],b[2]);
    // A steep wall needs a second test with the current vehicle position.
    if(int32_t(dot)<=0xb4fc)return false;
    auto* stack=m.mapped_span(sp-0x28,0x78,false);
    if(!stack)return false;
    auto* rotation=m.mapped_span(sp-0x28,16,true);
    auto* wrapper=m.mapped_span(sp-8,8,true);
    auto* first=m.mapped_span(sp+0x10,12,true);
    auto* second=m.mapped_span(sp+0x20,12,true);
    auto* save=m.mapped_span(sp+0x40,16,true);
    if(!rotation||!wrapper||!first||!second||!save)return false;
    const u32 inner[]={right,c.S1,view,0x80080f58u};
    const u32 outer[]={right,0x800847a8u};
    const u32 caller[]={c.S0,c.S1,c.S2,c.RA};
    write(rotation,sp-0x28,inner);write(wrapper,sp-8,outer);
    write(first,sp+0x10,a);write(second,sp+0x20,b);write(save,sp+0x40,caller);
    // Both cached rotations already have the exact halfword being stored.
    c.V1=u32(int16_t(m.ReadU16(right+4)));
    c.A0=a[2];c.A1=b[2];c.A2=b[0];c.A3=b[1];
    fixed_product(c);
    c.V0=0;regs.general&=~0xffcu;regs.special=0;
    return true;
}

// For divisors up to 2^30 a doubled remainder stays nonnegative. All
// sixteen fractional digits then take the same branch and poll once each.
bool scalar_ratio(Cpu& c,Memory&){
    auto& regs=projection_tags::regs;
    const u32 x=int32_t(c.A0)<0?0u-c.A0:c.A0;
    const u32 y=int32_t(c.A1)<0?0u-c.A1:c.A1;
    if(!y||y>0x40000000u||(regs.general&0x30u)||available_model_iterations(16)!=16)return false;
    const uint64_t scaled=uint64_t(x)<<16;
    const auto q=scaled/y;
    c.T0=0u-((c.A0^c.A1)>>31);
    c.T1=c.T2=1;c.T3=1-(u32(q)&1);
    c.LO=u32(q>>16);c.HI=x-c.LO*y;
    c.A0=(u32(scaled)-u32(q)*y)<<1;c.A1=y;c.V0=(u32(q)^c.T0)-c.T0;
    regs.general&=~0xf34u;regs.special=0;
    consume_model_iterations(16);
    return true;
}

#ifdef NFS4_INDEPENDENT_SIM
// The angle uses the integer quotient of (x << 32) / y. The remainder
// in A1 is overwritten by the first interpolation shift. In the halo
// caller the temporary comparison in T3 is replaced by VectorNormal,
// a full unaligned word load, or RotMatrixZ before it can be consumed.
// Keep this local to that call. Other uses of divu64 can use both
// projected outputs. Do not skip an interrupt or a tagged low word.
bool divide_halo_angle(Cpu& c){
    auto& regs=projection_tags::regs;
    if(c.A0||(regs.general&0x10u)||c.A1>=c.A2||c.A2>0x80000000u||
       available_model_iterations(32)!=32)return false;
    const uint64_t shifted=uint64_t(c.A1)<<32;
    const u32 q=u32(shifted/c.A2);
    c.A1=u32(shifted-uint64_t(q)*c.A2);
    c.V0=q;c.T1=0xffffffffu;c.T2=0;c.T3=1u-(q&1u);
    regs.general&=~0xe24u;
    consume_model_iterations(32);
    return true;
}
#endif

// Integer angle lookup shared by lamps, car poses and steering. Keep the
// in-memory octant dispatch and the exact fraction used by the game.
bool scalar_atan(Cpu& c,Memory& m){
    using namespace simulation;
    auto& regs=projection_tags::regs;
    const u32 frame=c.SP-24;
    if((frame&3)||(regs.general&0xa0030030u))return false;
    u32 x=int32_t(c.A0)<0?0u-c.A0:c.A0;
    u32 y=int32_t(c.A1)<0?0u-c.A1:c.A1;
    if((x|y)&0x80000000u)return false;
    const unsigned octant=((c.A0>>29)&4u)|((c.A1>>30)&2u)|unsigned(x>y);
    if(x>y)std::swap(x,y);
    const u32 dispatch=0x8005743cu+4*octant;
    auto* stack=m.mapped_span(frame,20,true);
    if(!stack||crosses(frame,20,dispatch,4)||projection_tags::word(dispatch))return false;
    const u32 target=m.ReadU32(dispatch);
    u32 angle=0x2000,ratio=0,low=0;
    int64_t product=0;
    if(x!=y){
        if(available_model_iterations(32)!=32)return false;
        ratio=u32((uint64_t(x)<<32)/y);
        constexpr u32 table=0x80138b58u;
        const u32 addr=table+4*(ratio>>24);
        if(crosses(frame,20,addr,8)||!projection_tags::scalar_words<2>(addr))return false;
        const u32 first=m.ReadU32(addr),delta=m.ReadU32(addr+4)-first;
        low=(ratio>>8)&65535;
        product=int64_t(int32_t(delta))*low;
        angle=first+(u32(product)>>16);
    }
    u32 result;
    switch(target){
    case 0x800edfb4u:result=angle;break;
    case 0x800edf6cu:result=angle=0x4000-angle;break;
    case 0x800edf78u:result=0x8000-angle;break;
    case 0x800edf84u:result=angle+0x4000;break;
    case 0x800edf8cu:result=0u-angle;break;
    case 0x800edf94u:result=angle-0x4000;break;
    case 0x800edf9cu:result=angle-0x8000;break;
    case 0x800edfa8u:result=0u-angle-0x4000;break;
    default:return false;
    }
    const u32 saved[]={c.S0,c.S1,c.RA};
    write(stack+8,frame+8,saved);
    if(x!=y){
        const u32 dividend[]={0,x};
        write(stack,frame,dividend);
        c.A0=0x80138b58u;c.A1=low;c.A3=c.LO=u32(product);c.HI=u32(product>>32);
        c.T0=c.T2=0;c.T1=0xffffffffu;c.T3=1-(ratio&1);c.T6=x;
        regs.general&=~0x4f80u;regs.special=0;
        consume_model_iterations(32);
    }
    c.V0=result;c.V1=dispatch;c.A2=angle;
    regs.general&=~0x4cu;
    return true;
}

// Preserve the game's quadrant table and the truncation of each correction.
// Outputs may be adjacent. Reject aliasing with the table and temporary frame.
bool scalar_sincos(Cpu& c,Memory& m){
    using namespace simulation;
    auto& regs=projection_tags::regs;
    constexpr u32 table=0x80138754;
    const u32 save=c.SP-0x18,out_s=c.A1,out_c=c.A2;
    if(((save|out_s|out_c)&3)||(regs.general&0xa0070070u))return false;
    const unsigned quadrant=(c.A0>>14)&3,phase=(c.A0>>6)&255;
    const unsigned idx=quadrant&1?256-phase:phase;
    const u32 u=table+4*idx,v=table+4*(256-idx);
    const unsigned polls=unsigned(quadrant==1||quadrant==2);
    if(available_model_iterations(polls)!=polls||projection_tags::word(u)||projection_tags::word(v)||
       crosses(save,24,table,1028)||crosses(save,24,out_s,4)||crosses(save,24,out_c,4)||
       crosses(out_s,4,table,1028)||crosses(out_c,4,table,1028))return false;
    auto* stack=m.mapped_span(save,24,true);
    auto* sine=m.mapped_span(out_s,4,true);
    auto* cosine=m.mapped_span(out_c,4,true);
    if(!stack||!sine||!cosine)return false;
    const u32 s=quadrant>=2?0u-m.ReadU32(u):m.ReadU32(u);
    const u32 k=polls?0u-m.ReadU32(v):m.ReadU32(v);
    const u32 state[]={s,k,c.S0,c.S1,c.S2,c.RA};
    write(stack,save,state);
    const int delta=int(((c.A0&63)*411774u)>>9);
    const int64_t product=int64_t(int32_t(s)>>2)*delta;
    const u32 value=s+u32(int32_t(u32(int32_t(k)>>2)*u32(delta))>>21);
    c.LO=u32(product);c.HI=u32(uint64_t(product)>>32);
    c.A3=c.LO;c.A0=u32(int32_t(c.LO)>>21);c.V0=k-c.A0;c.V1=u32(int32_t(s)>>2);
    c.A1=save;c.A2=save+4;
    std::memcpy(sine,&value,4);std::memcpy(cosine,&c.V0,4);
    projection_tags::word(out_s)=projection_tags::word(out_c)=0;
    regs.general&=~0xfcu;regs.special=0;
    consume_model_iterations(polls);
    return true;
}

// Visibility is tested for each skidmark block, often against the same short
// list. Stop at the first hit and account for exactly those loop polls.
bool slice_visible(Cpu& c,Memory& m){
    const u32 length=c.GP+0x260,base=0x801102b0u;
    auto& tags=projection_tags::regs;
    if((length&3)||(tags.general&0x10000010u)||projection_tags::word(length))return false;
    const auto* n=m.mapped_span(length,4,false);
    if(!n)return false;
    const u32 count=simulation::read(n);
    if(!count||count>256)return false;
    const auto* items=m.mapped_span(base,4*count,false);
    if(!items)return false;
    const int slice=int32_t(c.A0)/8;
    const auto* marks=&projection_tags::word(base);
    unsigned i=0;
    for(;i<count;++i){
        if(marks[i])return false;
        int16_t id;
        std::memcpy(&id,items+4*i,2);
        if(id==slice)break;
    }
    const unsigned visits=i+(i<count);
    if(available_model_iterations(visits)!=visits)return false;
    c.V0=i<count;c.V1=base+4*i;
    c.A0=u32(slice);c.A1=visits;c.A2=count;
    tags.general&=~0x7cu;
    consume_model_iterations(visits);
    return true;
}

bool circle_visible(Cpu& c,Memory& m){
    const u32 a=c.A0,b=c.A1;
    auto& tags=projection_tags::regs;
    if(((a|b)&3)||(tags.general&0x70u))return false;
    const auto* p=m.mapped_span(a,12,false);
    const auto* q=m.mapped_span(b,12,false);
    if(!p||!q||projection_tags::word(a)||projection_tags::word(a+8)||
       projection_tags::word(b)||projection_tags::word(b+8))return false;
    auto magnitude=[](u32 x){return int32_t(x)<0?0u-x:x;};
    c.A0=simulation::read(p,8);c.A1=simulation::read(q,8);
    c.A3=magnitude(simulation::read(p)-simulation::read(q));
    c.V1=magnitude(c.A0-c.A1);
    const int32_t x=int32_t(c.A3),z=int32_t(c.V1);
    c.V0=int32_t(u32(std::max(x,z))+u32(std::min(x,z)>>2))<int32_t(c.A2);
    tags.general&=~0xbcu;
    return true;
}

// Axis matrices used for wheel, body and camera orientation. Reuse the
// game's interpolated sine/cosine, including the leaves of its stack frame.
template<unsigned Axis> static bool axis_rotation(Cpu& c,Memory& m){
    using namespace simulation;
    const u32 out=c.A0,angle=c.A1,save=c.SP-32;
    auto& tags=projection_tags::regs;
    if(((save|out)&3)||(tags.general&0xa0070070u)||
       crosses(save-24,56,out,36)||crosses(save-24,56,0x80138754u,1028))return false;
    auto* dst=m.mapped_span(out,36,true);
    auto* stack=m.mapped_span(save+16,16,true);
    if(!dst||!stack)return false;
    const u32 old_s=c.S0,old_ra=c.RA,old_a2=c.A2;
    c.SP=save;c.S0=out;c.A0=angle;c.A1=save+16;c.A2=save+20;
    c.RA=0x800eb528u+Axis*0x64;
    const bool ok=scalar_sincos(c,m);
    c.S0=old_s;c.RA=old_ra;c.SP=save+32;
    if(!ok){c.A0=out;c.A1=angle;c.A2=old_a2;return false;}
    const u32 saved[]={old_s,old_ra};
    write(stack+8,save+24,saved);
    const u32 s=read(stack),k=read(stack,4);
    u32 values[9]{};
    constexpr unsigned a=(Axis+1)%3,b=(Axis+2)%3;
    values[4*Axis]=65536;values[4*a]=values[4*b]=k;
    values[3*a+b]=s;values[3*b+a]=0u-s;
    write(dst,out,values);
    c.A0=k;c.V0=Axis==1?0u-s:65536u;c.V1=Axis==1?s:0u-s;
    return true;
}
bool rotation_x(Cpu& c,Memory& m){return axis_rotation<0>(c,m);}
bool rotation_y(Cpu& c,Memory& m){return axis_rotation<1>(c,m);}
bool rotation_z(Cpu& c,Memory& m){return axis_rotation<2>(c,m);}

// The two vehicle vectors share one basis. Round each multiplication
// separately, then add in 32 bits as the six game dot products do.
#ifdef NFS4_INDEPENDENT_SIM
bool advance_vehicle(Cpu& c,Memory& m){
    using namespace simulation;
    const u32 id=c.S2;
    auto& tags=projection_tags::regs;
    // Keep the original path for non-scalar inputs and unusual layouts.
    if((id&3)||tags.general||tags.special||!id)return false;
    const auto* bytes=m.mapped_span(id,0xb8,false);
    if(!bytes)return false;
    if(!bytes[0x91]){c.V0=0x80110000;return true;}
    if(projection_tags::word(0x801144dc)||!projection_tags::scalar_words<6>(id+0xa0))return false;
    auto* dst=m.mapped_span(id+0xa0,12,true);
    if(!dst)return false;
    VehicleMotion scratch;
    auto* state=fleet.find(id);
    auto& body=state?state->motion:scratch;
    std::memcpy(&body,bytes+0xa0,sizeof(body));
    const bool damped=m.ReadU32(0x801144dc)&4;
    body.advance(damped);
    write(dst,id+0xa0,body.position);
    c.A1=0xcccc;
    c.V0=VehicleMotion::delta(body.velocity[2]);
    if(damped){
        c.S1=VehicleMotion::delta(body.velocity[1]);
        c.S0=VehicleMotion::mul(VehicleMotion::delta(body.velocity[0]),c.A1);
        c.A0=c.V0;c.RA=0x800a29dc;
        fixed_product(c);
        c.A0=body.position[2];
        c.V1=body.position[1];
    }else c.V1=body.position[2];
    ++fleet.integrations;
    return true;
}
#endif
bool vehicle_basis(Cpu& c,Memory& m){
    using namespace simulation;
    const u32 car=c.S5;
    if((car&3)||projection_tags::regs.has(21))return false;
    const auto* p=m.mapped_span(car,0x430,false);
    if(!p||!projection_tags::scalar_words<3>(car+0xac)||
       !projection_tags::scalar_words<3>(car+0x114)||
       !projection_tags::scalar_words<9>(car+0x1c4))return false;
    auto* out=m.mapped_span(car+0x418,20,true);
    if(!out)return false;
#ifdef NFS4_INDEPENDENT_SIM
    VehicleState temp;
    auto* state=fleet.find(car);
    if(!state)state=&temp;
    state->load(car,p);
    state->resolve_local();
    std::memcpy(out,state->local,20);
    std::memset(&projection_tags::word(car+0x418),0,5);
    c.A0=state->angular[2];c.A1=state->axes[8];c.RA=0x800ad028u;
    fixed_product(c);
    c.S1=rounded(state->angular[1],state->axes[7]);c.S0=state->local[5];
    ++fleet.poses;
#else
    u32 v[2][3],basis[9],products[5];
    std::memcpy(v[0],p+0xac,12);std::memcpy(v[1],p+0x114,12);
    std::memcpy(basis,p+0x1c4,36);
    for(unsigned i=0;i<5;++i){
        const auto* row=basis+3*(i%3);
        const auto* a=v[i/3];
        products[i]=rounded(a[0],row[0])+rounded(a[1],row[1])+rounded(a[2],row[2]);
    }
    write(out,car+0x418,products);
    c.A0=v[1][2];c.A1=basis[8];c.RA=0x800ad028u;
    fixed_product(c);
    c.S1=rounded(v[1][1],basis[7]);c.S0=rounded(v[1][0],basis[6])+c.S1+c.V0;
#endif
    projection_tags::regs.general&=~0x80030f34u;
    projection_tags::regs.special=0;
    return true;
}

// Pose construction uses a separate 57-part pass before material selection.
// Skip absent parts only up to the next poll that could run an IRQ handler.
// Result 0 resumes the translated loop, 1 has a visible part, 2 is the end.
unsigned select_pose_part(Cpu& c,Memory& m){
    using namespace simulation;
    auto& tags=projection_tags::regs;
    if(c.S4>=57||(c.SP&3)||(tags.general&0x00d00000u))return 0;
    const unsigned limit=available_model_iterations(58-c.S4);
    if(!limit)return 0;
    const auto* arg=m.mapped_span(c.SP+0x1b4,4,false);
    if(!arg||projection_tags::word(c.SP+0x1b4))return 0;
    const u32 table=0x80117bc0u+4*c.S7+200*read(arg);
    const auto* set=m.mapped_span(table,4,false);
    if(!set||projection_tags::word(table))return 0;
    const u32 base=read(set);
    const auto* slots=m.mapped_span(base,57*4,false);
    const auto* enabled=m.mapped_span(0x80117b64u,57,false);
    if(!slots||(base&3)||!enabled)return 0;
    const auto* marked=&projection_tags::word(base);
    unsigned used=0,result=0;
    while(used<limit){
        const unsigned i=c.S4;
        if(i==57){
            ++used;c.V0=0;c.V1=c.S7<<2;tags.general&=~0xcu;
            result=2;break;
        }
        const u32 part=read(slots,4*i);
        const auto* info=m.mapped_span(part+2,2,false);
        if(!info||(part&1)||marked[i]||projection_tags::word(part+2))break;
        u16 count;
        std::memcpy(&count,info,2);
        c.V1=i<<2;c.T3=0x80117bc0u;c.A2=part;
        c.V0=count?u32(i<47):0x80110000u;
        tags.general&=~0x84cu;
        ++used;
        if(count&&enabled[i]){result=1;break;}
        ++c.S4;c.S6+=36;
    }
    consume_model_iterations(used);
    return result;
}

// Walk only sleeping system tasks. Stop before a callback, tagged read or
// poll which can mutate the table. Never cache a deadline across a callback.
unsigned sleeping_tasks(Cpu& c,Memory& m){
    using namespace simulation;
    auto& tags=projection_tags::regs;
    if(c.S1>=16||c.S0!=0x8013fcbcu+16*c.S1||(tags.general&0x30000u))return 0;
    const auto n=available_model_iterations(16-c.S1);
    if(!n)return 0;
    const auto* entries=m.mapped_span(c.S0,16*n,false);
    constexpr u32 clock=0x8013ef90u;
    const auto* timer=m.mapped_span(clock,4,false);
    if(!entries||!timer||projection_tags::word(clock))return 0;
    const auto now=int32_t(read(timer));
    unsigned i=0;
    for(;i<n;++i){
        const auto addr=c.S0+16*i;
        if(projection_tags::word(addr))break;
        const auto* entry=entries+16*i;
        const u32 fn=read(entry);
        if(fn){
            if(projection_tags::word(addr+8))break;
            const auto deadline=read(entry,8);
            if(now>=int32_t(deadline)&&(projection_tags::word(addr+12)||!read(entry,12)))break;
            c.V1=deadline;tags.general&=~8u;
        }
        c.A2=fn;
    }
    if(i){
        c.S1+=i;c.S0+=16*i;c.V0=c.S1<16;
        tags.general&=~0x44u;
        consume_model_iterations(i);
    }
    return i;
}

// The schedule is mutable. Read only the current slot, then reload the
// length after its callback. Neither side executes the callback or IRQ.
bool schedule_slot(Cpu& c,Memory& m){
    const u32 slot=c.S0+12;
    if((slot&3)||projection_tags::regs.has(31))return false;
    const auto* p=m.mapped_span(slot,8,false);
    if(!p||!projection_tags::scalar_words<2>(slot))return false;
    c.V0=simulation::read(p);
    projection_tags::regs.general&=~4u;
    if(c.V0){
        c.A0=simulation::read(p,4);c.RA=0x800b721cu;
        projection_tags::regs.general&=~16u;
    }
    return true;
}
bool schedule_advance(Cpu& c,Memory& m){
    const u32 count=c.S2+4;
    if((count&3)||(projection_tags::regs.general&0x30000u))return false;
    const auto* p=m.mapped_span(count,4,false);
    if(!p||projection_tags::word(count))return false;
    c.S1+=1;c.S0+=16;
    c.V0=int32_t(c.S1)<int32_t(simulation::read(p));
    projection_tags::regs.general&=~4u;
    return true;
}

// Fuse the post-callback bounds check with the next dispatch load. A callback
// may edit the schedule, so no pointer, length or argument crosses that call.
// End of list and interrupts rejoin the individual translated instructions.
bool schedule_next(Cpu& c,Memory& m){
    auto& tags=projection_tags::regs;
    if(poll_countdown<=1||((c.S0|c.S2)&3)||(tags.general&0x80030000u))return false;
    const auto* length=m.mapped_span(c.S2+4,4,false);
    const u32 next=c.S1+1;
    if(!length||projection_tags::word(c.S2+4)||
       int32_t(next)>=int32_t(simulation::read(length)))return false;
    const auto* entry=m.mapped_span(c.S0+28,8,false);
    if(!entry||!projection_tags::scalar_words<2>(c.S0+28))return false;
    --poll_countdown;
    c.S0+=16;c.S1=next;c.V0=simulation::read(entry);
    tags.general&=~4u;
    if(c.V0){
        c.A0=simulation::read(entry,4);c.RA=0x800b721cu;
        tags.general&=~16u;
    }
    return true;
}
