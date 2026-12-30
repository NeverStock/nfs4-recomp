#pragma once
// Probe a complete slice in native coordinates. Return the direction of
// the terminal candidate. The last iteration executes the original edge
// tests to reproduce the registers, scratch writes and result exactly.
int prepare_road_search(Cpu& c,Memory& m){
    using namespace simulation;
    constexpr u32 world=0x8013e79cu,origins=0x8013db10u;
    const u32 pos=c.S0,stack=c.SP-16,query=c.SP+16;
    auto& regs=projection_tags::regs;
    // S0, S3, S5, SP, FP and the carried T0 must be scalar.
    if(((pos|stack|c.FP)&3)||(regs.general&0x60290100u)||projection_tags::word(world)||
       projection_tags::word(origins))return 0;
    auto* q=m.mapped_span(pos,132,true);
    auto* point=m.mapped_span(query,8,true);
    if(!q||!point||!m.mapped_span(stack,12,true)||crosses(pos,132,stack,12)||
       crosses(pos,132,query,8)||projection_tags::word(pos)||
       !projection_tags::scalar_words<9>(pos+0x38)||
       !projection_tags::scalar_words<4>(pos+0x74))return 0;
    auto fetch=[&](u32 a,unsigned bytes)->const u8* {
        if(crosses(a,bytes,pos,132)||crosses(a,bytes,stack,12)||crosses(a,bytes,query,8))return nullptr;
        return m.mapped_span(a,bytes,false);
    };
    if(!fetch(world,4)||!fetch(origins,4))return 0;
    const u32 header=m.ReadU32(world)+112*q[0x75],origin=m.ReadU32(origins)+12*q[0x75];
    const auto* block=fetch(header,112);
    const auto* info=fetch(read(q,0x80),5);
    const auto* center=fetch(origin,12);
    const auto* input=fetch(c.FP,12);
    if(!block||!info||!center||!input||((header|origin)&3)||
       projection_tags::word(header+0x38)||projection_tags::word(header+0x4c)||
       projection_tags::word(header+0x6c)||!projection_tags::scalar_words<3>(origin)||
       !projection_tags::scalar_words<3>(c.FP))return 0;
    const int count=info[1];
    int index=int8_t(q[0x74]);
    if(index<0||index>=count||count>128||c.S5>=128)return 0;
    const u32 vertices=read(block,0x6c)+4;
    if(vertices&3)return 0;
    const int local_x=int32_t(read(input)-read(center))>>10;
    const int local_z=int32_t(read(input,8)-read(center,8))>>10;
    const int x=int16_t(local_x),z=int16_t(local_z);
    const unsigned budget=available_model_iterations(2048);
    const unsigned prefix=info[0];
    if(prefix>=budget)return 0;
    // Each SetStrip call walks the same prefix. Walk it once and charge
    // the same polls on every visit. No poll in this span can dispatch.
    u32 strip=read(block,0x38)+4;
    const auto* data=fetch(strip,4);
    for(unsigned i=0;i<prefix&&data;++i){
        strip+=4+2*data[2];
        data=fetch(strip,4);
    }
    if(!data)return 0;
    const auto* first=data;
    const u32 begin=strip;
    int base=0;
    unsigned extra=0,polls=0;
    int direction=1;
    bool initial=true;
    u32 best=0x7fffffffu,carry=c.T0;
    u8 boundary=q[0x5a];
    // A rejected first edge can leave the previous distance in T0.
    // Keep the loop head that produced it if X has a precision tag.
    struct Head {
        int direction,index;
        u32 best,carry,surface;
        unsigned polls;
        u8 boundary;
    };
    Head distance_head{};
    const bool tagged_x=projection_tags::word(query)!=0;
    for(;;){
        if(index<base){strip=begin;data=first;base=extra=0;}
        while(index>=base+data[2]){
            if(!data[2])return 0;
            base+=data[2];strip+=4+2*data[2];
            ++extra;
            data=fetch(strip,4);
            if(!data)return 0;
        }
        // At a direction change the first candidate is loaded once
        // before the loop, and then loaded again inside the loop.
        if(initial)polls+=prefix+extra;
        initial=false;
        const unsigned cost=1+prefix+extra;
        if(polls+cost>budget)return 0;
        const int sub=index-base;
        const u32 a=vertices+8*(data[0]+sub),b=vertices+8*(data[1]+sub);
        const auto* left=fetch(a,16);
        const auto* right=fetch(b,16);
        const int rel=index-info[4];
        u32 surface=unsigned(rel)<info[3]?read(block,0x4c)+4+info[2]+rel:0x8013dab0u;
        const auto* material=fetch(surface,1);
        if(!left||!right||!surface||!material||!projection_tags::scalar_words<4>(a)||
           !projection_tags::scalar_words<4>(b))return 0;
        const int px[]={int16_t(read(right,8)),int16_t(read(left,8)),int16_t(read(left)),int16_t(read(right))};
        const int pz[]={int16_t(read(right,12)),int16_t(read(left,12)),int16_t(read(left,4)),int16_t(read(right,4))};
        auto outside=[&](int i,int j){
            // The game compares the signed low word of the cross product.
            return int32_t(u32(px[i]-px[j])*u32(z-pz[j])-u32(x-px[j])*u32(pz[i]-pz[j]))>0;
        };
        const bool valid=(*material&15)!=14;
        const bool side=outside(1,2);
        const bool inside=valid&&!side&&!outside(0,1)&&!outside(2,3)&&!outside(3,0);
        const bool end=direction>0?index==count-1:index==0;
        const int dx=std::abs(x-px[3]);
        unsigned distance=0;
        if(valid&&!inside&&!end){
            distance=dx+std::abs(x-px[2])+std::abs(x-px[1])+std::abs(x-px[0])+
                     std::abs(z-pz[0])+std::abs(z-pz[1])+std::abs(z-pz[2])+std::abs(z-pz[3]);
        }
        const bool turn=end||(valid&&int32_t(distance-best)>=41);
        if(inside||(direction<0&&turn)){
            // A terminal first-edge rejection at index zero skips the
            // distance calculation. Replay from the last producer so
            // the original subtraction also recreates T0's provenance.
            if(side&&end&&distance_head.direction){
                direction=distance_head.direction;
                index=distance_head.index;
                best=distance_head.best;
                carry=distance_head.carry;
                surface=distance_head.surface;
                polls=distance_head.polls;
                boundary=distance_head.boundary;
            }
            // The two stack words are outputs. A previous user of the
            // stack can leave a projected upper half. Preserve it via
            // the same halfword stores as the original query setup.
            auto store_local=[&](unsigned offset,u32 value){
                const u16 low=u16(value);
                std::memcpy(point+offset,&low,2);
                if(Pgxp_CpuTracking&&projection_tags::word(query+offset)){
                    projection_tags::scalar(2,value);
                    PgxpCpu_Sh(2,query+offset,value);
                }
            };
            store_local(0,u32(local_x));
            store_local(4,u32(local_z));
            q[0x5a]=boundary;q[0x74]=u8(index);
            std::memcpy(q+0x78,&surface,4);
            c.S1=best;c.S2=vertices;c.S4=origin;c.T0=carry;c.A0=pos;
            regs.general&=~0x160110u;
            consume_model_iterations(polls);
            return direction;
        }
        // T0 survives an early rejection at the first edge.
        if(valid&&!end){
            if(tagged_x)distance_head={direction,index,best,carry,surface,polls,boundary};
            carry=u32(dx);
        }else if(!side){
            distance_head.direction=0;
            carry=u32(px[0]);
        }
        polls+=cost;
        if(turn){
            if(end){boundary=2;++polls;}
            direction=-1;
            index=boundary&&!c.S3?count-1:std::max(0,int(c.S5)-1);
            if(index>=count)return 0;
            best=0x7fffffffu;initial=true;
        }else{
            if(valid)best=distance;
            index+=direction;
        }
    }
}

// SetStrip and the first-quad helper also run on turning points, winners
// and slice boundaries that cannot be advanced by the scan above.
template<bool Corners> static bool road_strip(Cpu& c,Memory& m){
    using namespace simulation;
    constexpr u32 world=0x8013e79cu;
    const u32 pos=c.A0,stack=c.SP-16;
    auto& regs=projection_tags::regs;
    if((pos&3)||(regs.general&(Corners?0xa0030030u:0x10u))||projection_tags::word(world))return false;
    auto* q=m.mapped_span(pos,132,true);
    if(!q||projection_tags::word(pos)||projection_tags::word(pos+0x80))return false;
    auto safe=[&](u32 a,unsigned n){
        return !crosses(pos,132,a,n)&&(!Corners||!crosses(stack,12,a,n));
    };
    if(!safe(world,4))return false;
    const u32 info=read(q,0x80),header=m.ReadU32(world)+112*q[0x75]+0x38;
    if((header&3)||!safe(info,1)||!safe(header,4)||projection_tags::word(header))return false;
    const auto* index=m.mapped_span(info,1,false);
    const auto* first=m.mapped_span(header,4,false);
    if(!index||!first)return false;
    const unsigned budget=available_model_iterations(512);
    unsigned polls=0;
    u32 strip=read(first)+4;
    int sub=int8_t(q[0x74]);
    const u8* data;
    for(;;){
        if(!safe(strip,4)||!(data=m.mapped_span(strip,4,false)))return false;
        if(polls>=*index){
            if(sub<data[2])break;
            if(!data[2])return false;
            sub-=data[2];
        }
        if(++polls>budget)return false;
        strip+=4+2*data[2];
    }
    if constexpr(Corners){
        if(((stack|c.A1)&3)||crosses(stack,12,pos,132)||
           !projection_tags::scalar_words<8>(pos+0x38))return false;
        const u32 a=c.A1+8*(data[0]+sub),b=c.A1+8*(data[1]+sub);
        const auto* left=m.mapped_span(a,16,false);
        const auto* right=m.mapped_span(b,16,false);
        auto* save=m.mapped_span(stack,12,true);
        if(!left||!right||!save||!safe(a,16)||!safe(b,16)||
           !projection_tags::scalar_words<4>(a)||!projection_tags::scalar_words<4>(b))return false;
        const u32 saved[]={c.S0,c.S1,c.RA};
        write(save,stack,saved);
        const u8* input[]={right+8,left+8,left,right};
        for(unsigned i=0;i<4;++i){
            std::memcpy(q+0x38+8*i,input[i],2);
            std::memcpy(q+0x3c+8*i,input[i]+4,2);
        }
        c.V0=a;c.V1=b;c.A0=pos+0x38;c.A1=sub;
        c.A2=u16(read(right,8));c.A3=u16(read(right,12));
        regs.general&=~0xfcu;
    }else{
        c.V0=1;c.V1=data[2];c.A1=sub;c.A2=*index;
        regs.general&=~0x6cu;
    }
    const u16 local=u16(sub);
    std::memcpy(q+2,&local,2);
    std::memcpy(q+0x7c,&strip,4);
    projection_tags::word(pos+0x7c)=0;
    consume_model_iterations(polls);
    return true;
}
bool select_road_strip(Cpu& c,Memory& m){return road_strip<false>(c,m);}
bool first_road_corners(Cpu& c,Memory& m){return road_strip<true>(c,m);}

// Expand the winning quad in the original corner order. The four 16-bit
// triples are signed offsets in units of 1/64, added with 32-bit wrapping.
bool road_world_corners(Cpu& c,Memory& m){
    using namespace simulation;
    constexpr u32 world=0x8013e79cu;
    const u32 pos=c.A0,origin=c.A1;
    if(((pos|origin)&3)||(projection_tags::regs.general&0x30u)||projection_tags::word(world))return false;
    const auto* center=m.mapped_span(origin,12,false);
    const auto* q=m.mapped_span(pos,128,false);
    if(!center||!q||!projection_tags::scalar_words<3>(origin)||
       projection_tags::word(pos)||projection_tags::word(pos+0x7c))return false;
    const u32 header=m.ReadU32(world)+112*q[0x75]+0x6c;
    const auto* ptr=m.mapped_span(header,4,false);
    const auto* strip=m.mapped_span(read(q,0x7c),2,false);
    if(!ptr||!strip||(header&3)||projection_tags::word(header))return false;
    const u32 vertices=read(ptr)+4;
    const int sub=int16_t(read(q)>>16);
    const u32 a=vertices+8*(strip[0]+sub),b=vertices+8*(strip[1]+sub);
    const auto* left=m.mapped_span(a,16,false);
    const auto* right=m.mapped_span(b,16,false);
    auto* out=m.mapped_span(pos+8,48,true);
    if(!left||!right||!out||(vertices&3)||!projection_tags::scalar_words<4>(a)||
       !projection_tags::scalar_words<4>(b)||crosses(pos+8,48,a,16)||crosses(pos+8,48,b,16))return false;
    const u8* input[]={right+8,left+8,left,right};
    const u32 xyz[]={read(center),read(center,4),read(center,8)};
    u32 result[12];
    for(unsigned i=0;i<4;++i){
        const u32 xy=read(input[i]),z=read(input[i],4);
        result[i*3]=xyz[0]+(u32(int16_t(xy))<<10);
        result[i*3+1]=xyz[1]+(u32(int16_t(xy>>16))<<10);
        result[i*3+2]=xyz[2]+(u32(int16_t(z))<<10);
    }
    write(out,pos+8,result);
    c.V0=result[2];c.V1=result[1]-xyz[1];
    c.A1=pos+8;c.A2=a;c.A3=b+8;
    c.T0=vertices;c.T1=xyz[2];c.T2=xyz[1];c.T3=xyz[0];c.T4=sub;
    c.T5=result[1];c.T6=result[0];
    projection_tags::regs.general&=~0x7fecu;
    return true;
}
