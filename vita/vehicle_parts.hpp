#pragma once
// Native equivalents of the two 57-byte part selection passes. No renderer
// state is touched. Read the game's actual jump tables and reject unfamiliar
// entries before writing anything back or spending any interrupt polls.
template<bool lamps>
static bool choose_vehicle_parts(Cpu& c,Memory& m){
    using namespace simulation;
    constexpr unsigned count=57;
    constexpr u32 dest=0x80117b64u;
    const u32 src=c.A0+c.T1;
    auto& tags=projection_tags::regs;
    if(c.S4||c.S7>=50||(c.S5&3)||(tags.general&0x00f003d0u)||
       available_model_iterations(count+1)!=count+1||
       (lamps&&c.A2!=dest))return false;
    const auto* codes=m.mapped_span(src,(count-1)*6+1,false);
    const auto* car=m.mapped_span(c.S5,0x8c4,false);
    if(!codes||!car||crosses(dest,count,src,(count-1)*6+1)||crosses(dest,count,c.S5,0x8c4)||
       projection_tags::word(c.S5+0x8b4))return false;
    const auto flags=read(car,0x8b4);
    const auto damage=flags>>16;
    const auto lights=flags&65535;
    u8 selected[count];
    if constexpr(lamps){
        for(unsigned i=0;i<count;++i){
            const auto code=u32(int8_t(codes[6*i]));
            const bool show=code==c.T0?damage!=0:
                int32_t(code)<19?code==c.A3:code==22&&(lights&0x11);
            selected[i]=c.S7==28&&i==32?1:show?u8(code):0;
        }
    }else{
        if(c.T0!=0x80056bcc||c.A3!=0x80056c24||
           !projection_tags::scalar_words<21>(c.T0)||!projection_tags::scalar_words<6>(c.A3)||
           projection_tags::word(c.S5+0x87e)||projection_tags::word(c.S5+0x570)||
           projection_tags::word(c.S5+0x8b8)||projection_tags::word(c.S5+0x8c0))return false;
        const auto* table=m.mapped_span(c.T0,21*4,false);
        const auto* override_table=m.mapped_span(c.A3,6*4,false);
        if(!table||!override_table)return false;
        const auto options=read(car,0x87c)>>16;
        const auto variant=read(car,0x8c0)&65535;
        const bool special=c.S6&&(read(car,0x570)&2);
        const bool mask=(read(car,0x8b8)&c.A2)!=0;
        const bool flip=car[0x8b3]&4;
        for(unsigned i=0;i<count;++i){
            const u8 code=codes[6*i];
            bool show=true;
            if(code>=2&&code<=22){
                switch(read(table,4*(code-2))){
                    case 0x800b108c:show=!(variant&1);break;
                    case 0x800b1098:show=variant!=0;break;
                    case 0x800b10b0:show=!flip;break;
                    case 0x800b10bc:show=flip;break;
                    case 0x800b10d8:show=lights&2;break;
                    case 0x800b10e4:show=lights&32;break;
                    case 0x800b1100:show=lights&0x11;break;
                    case 0x800b111c:show=car[0x8b3]&1;break;
                    case 0x800b1138:show=!(car[0x8b3]&1);break;
                    case 0x800b1144:show=!(options&1);break;
                    case 0x800b1150:show=!(options&2);break;
                    case 0x800b115c:show=damage||special;break;
                    case 0x800b1174:show=!car[0x442]||special;break;
                    case 0x800b11a8:show=mask&&(!c.S6||!(options&4));break;
                    case 0x800b11cc:show=c.S6?(mask&&!(options&4)):
                        mask||(m.ReadU8(0x80117ac4+c.S7)&&damage);break;
                    case 0x800b1238:show=!c.S6||!(options&4);break;
                    case 0x800b1248:show=c.S6&&!(options&4);break;
                    case 0x800b1264:show=false;break;
                    case 0x800b1268:break;
                    default:return false;
                }
            }
            selected[i]=show?code:0;
        }
        for(unsigned i=6;i<12;++i){
            switch(read(override_table,4*(i-6))){
                case 0x800b128c:if(options&24)selected[i]=0;break;
                case 0x800b1298:
                    if(options&4)selected[i]=(m.ReadU8(0x80117b18+c.S7)&(flip?1:128))?11:0;
                    break;
                case 0x800b12e0:if(options&4)selected[i]=0;break;
                default:return false;
            }
        }
    }
    auto* output=m.mapped_span(dest,count,true);
    if(!output)return false;
    std::memcpy(output,selected,count);
    std::memset(&projection_tags::word(dest),0,(count+3)/4);
    c.S4=count;c.A0+=count*6;c.A1=u32(int8_t(selected[count-1]));
    c.V0=c.A0+c.T1;
    c.V1=lamps?u32(int8_t(codes[6*(count-1)])):count-1-6;
    tags.general&=~0x10003cu;
    consume_model_iterations(count+1);
    return true;
}
bool vehicle_body_parts(Cpu& c,Memory& m){return choose_vehicle_parts<false>(c,m);}
bool vehicle_lamp_parts(Cpu& c,Memory& m){return choose_vehicle_parts<true>(c,m);}

// The non-billboard part path has two dispatch sites which differ only in
// the return address. Compute their common parameters before calling either
// renderer. Lights, projected inputs and unusual aliases keep the original.
bool vehicle_material(Cpu& c,Memory& m){
    using namespace simulation;
    auto& tags=projection_tags::regs;
    if(!c.T1||c.T1>=17||c.S0>=57||c.S1>=0x80000000u||c.V0!=0x80110000u||
       ((c.GP|c.SP|c.S2|c.S3)&3)||(tags.general&0x303f0200u))return false;
    const u32 args=c.SP+16,globals=c.GP+0xe30,base=c.S3+0x868;
    const auto* stack=m.mapped_span(args,40,false);
    const auto* common=m.mapped_span(globals,25,false);
    const auto* car=m.mapped_span(base,92,false);
    const auto* cache=m.mapped_span(c.S2+12,56,false);
    if(!stack||!common||!car||!cache||!projection_tags::scalar_words<3>(args+16)||
       projection_tags::word(args+36)||!projection_tags::scalar_words<2>(globals)||
       projection_tags::word(base)||projection_tags::word(base+90))return false;
    const bool flip=read(stack,20)&&c.S0>=35&&c.S0<41;
    const u32 index=read(stack,36);
    if(index>=256||(flip&&projection_tags::word(c.S2+12)))return false;
    const auto* rule=m.mapped_span(0x80117898u+2*index,2,false);
    if(!rule)return false;
    auto conflicts=[&](u32 addr,unsigned n){
        return crosses(addr,n,args,40)||crosses(addr,n,globals,25)||crosses(addr,n,base,92);
    };
    if(conflicts(c.S2+64,4)||(flip&&conflicts(c.S2+12,4))||crosses(args,8,globals,25))return false;
    auto* out=m.mapped_span(args,8,true);
    auto* depth=m.mapped_span(c.S2+64,4,true);
    auto* rev=flip?m.mapped_span(c.S2+12,4,true):nullptr;
    if(!out||!depth||(flip&&!rev))return false;
    u32 offset=u32(int8_t(rule[0])),flags=u32(int8_t(rule[1]));
    if(c.S1<28){
        if((c.S0==28||c.S0==29)&&m.ReadU8(0x80117ae0u+c.S1))offset=0u-offset;
        if(!common[24])flags&=0xfe;
        if((flags&16)&&c.S1>=22)offset+=12;
    }else{
        flags=0x22;
        if(c.S1==28&&c.S0==35)offset=4;
    }
    const u32 mode=u32(int16_t(read(car,88)>>16));
    if(mode==3){
        flags|=4;offset=0u-offset;
        if(c.S0==36)offset+=20;
        if(c.S0==37)offset+=8;
    }
    const u32 params[]={flags,c.S2},z[]={read(car)+offset};
    c.T0=offset;c.T1-=17;c.T2=read(stack,16);c.V1=mode;c.FP=flip;
    c.V0=int32_t(c.T2)<(c.S1<28?32:64);
    c.RA=c.V0?0x800b32fcu:0x800b3324u;
    c.A0=read(common)+c.S4;c.A1=read(common,4)+c.S5;c.A3=read(stack,24);
    if(flip){
        const u32 value[]={read(cache)^1};
        write(rev,c.S2+12,value);
    }
    write(depth,c.S2+64,z);write(out,args,params);
    tags.general&=~0xc00007bcu;
    return true;
}
