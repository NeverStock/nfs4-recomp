#pragma once
// Included from world.cpp after simulation_fast.hpp, inside nfs4vita.
// The physics pass builds four contact points and a working copy of the
// vehicle's current track quad before calling the terrain search.
bool vehicle_contacts(Cpu& c,Memory& m){
    using namespace simulation;
    const u32 car=c.S4,work=c.SP+0x10;
    auto& tags=projection_tags::regs;
    if(((work|car)&3)||(tags.general&0x20100020u)||available_model_iterations(8)!=8)return false;
    const auto* obj=m.mapped_span(car,0x140,false);
    if(!obj||crosses(car,0x140,work,0x114)||
       !projection_tags::scalar_words<33>(car+8)||!projection_tags::scalar_words<3>(car+0xa0)||
       !projection_tags::scalar_words<9>(car+0xf0)||!projection_tags::scalar_words<3>(car+0x134))return false;
    auto* out=m.mapped_span(work,0x114,true);
    if(!out)return false;

    // Keep the original order of fixed point shifts. Multiplication of the
    // extents wraps at 32 bits before the signed shift, including negatives.
    const u32 longitudinal=u32(int32_t(13u*read(obj,0x13c))>>12);
    const u32 lateral=u32(int32_t(7u*read(obj,0x134))>>11);
    const u32 vertical=u32(int32_t(0u-read(obj,0x138))>>8);
    u32 up[3],along[3],across[3],drop[3],center[3],corners[4][3];
    for(unsigned i=0;i<3;++i){
        up[i]=read(obj,0xfc+i*4);
        along[i]=longitudinal*u32(int32_t(read(obj,0x108+i*4))>>8);
        across[i]=lateral*u32(int32_t(read(obj,0xf0+i*4))>>8);
        drop[i]=vertical*u32(int32_t(up[i])>>8);
        center[i]=read(obj,0xa0+i*4)+drop[i];
        corners[0][i]=center[i]+along[i]-across[i];
        corners[1][i]=center[i]+along[i]+across[i];
        corners[2][i]=center[i]-along[i]-across[i];
        corners[3][i]=center[i]-along[i]+across[i];
    }
    // Preserve padding in the stack frame, including the tags of untouched words.
    auto store=[&](unsigned off,const u32 (&v)[3]){write(out+off-16,c.SP+off,v);};
    const u32 zeros[3]{};
    store(0x10,zeros);
    for(unsigned i=0;i<4;++i)store(0x20+12*i,corners[i]);
    store(0x50,up);store(0x60,along);store(0x70,across);store(0x80,center);store(0x90,drop);
    std::memcpy(out+0x90,obj+8,132);
    std::memset(&projection_tags::word(c.SP+0xa0),0,33);
    c.FP=c.A1;
    c.T6=along[0];c.T5=along[1];c.T1=along[2];
    c.T4=across[0];c.T3=across[1];c.T2=across[2];
    c.A1=corners[1][0];c.A0=corners[1][1];c.V1=corners[1][2];
    c.V0=corners[2][2];c.A2=corners[3][0];c.A3=corners[3][1];c.T0=corners[3][2];
    c.T7=read(obj,0x88);c.S6=read(obj,0x7c);c.T8=read(obj,0x80);c.T9=read(obj,0x84);
    c.S7=c.S5=0;c.S0=c.SP+0x120;c.S3=car;c.S2=c.SP+0x60;c.S1=c.SP+0x20;
    const auto product=int64_t(int32_t(vertical))*(int32_t(up[2])>>8);
    c.HI=u32(product>>32);c.LO=u32(product);
    tags.general&=~0x43effffcu;tags.special=0;
    consume_model_iterations(8);
    return true;
}
