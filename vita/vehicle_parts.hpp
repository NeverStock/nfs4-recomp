#pragma once
// A visible vehicle part is transformed twice in one uninterrupted span.
// Preserve both sets of fixed-point roundings. Only the second transform's
// saved registers and scratch output survive the call pair.
bool vehicle_part_position(Cpu& c,Memory& m){
    using namespace simulation;
    auto& tags=projection_tags::regs;
    const bool wheel=c.S4>=47;
    if(c.S4>=57||(c.V0==0)!=wheel||((c.SP|c.GP|c.A2|c.S5)&3)||
       (tags.general&0x30bf0044u))return false;
    const u32 sp=c.SP,car=c.S5,model=c.A2+4,table=c.GP+0xe34;
    const auto* frame=m.mapped_span(sp,0x1f0,false);
    const auto* object=m.mapped_span(car,0x8c4,false);
    const auto* part=m.mapped_span(model,12,false);
    const auto* origins=m.mapped_span(table,4,false);
    if(!frame||!object||!part||!origins)return false;
    const u32 basis=wheel?car+0xf0:sp+(c.S7<28&&c.S4>=35&&c.S4<41?0x78:0x28);
    const u32 view=read(frame,0x1ec)+8,axes=read(frame,0x1bc);
    const u32 dest=read(origins)+12*c.S4;
    if((view|axes|dest)&3)return false;
    const auto* camera=m.mapped_span(view,12,false);
    const auto* matrix=m.mapped_span(axes,36,false);
    if(!camera||!matrix)return false;
    // Unusual aliases can make the first call's temporary writes observable.
    const auto conflicts=[&](u32 p,unsigned n){
        return crosses(p,n,sp-56,56)||crosses(p,n,sp+0x118,28);
    };
    if(conflicts(car,0x8c4)||conflicts(table,4)||conflicts(model,12)||
       conflicts(view,12)||conflicts(axes,36)||conflicts(dest,12)||
       crosses(table,4,dest,12))return false;
    using projection_tags::scalar_words;
    if(!scalar_words<3>(sp+0x18)||!scalar_words<9>(basis)||
       !scalar_words<3>(model)||!scalar_words<3>(car+0xa0)||
       !scalar_words<3>(view)||!scalar_words<9>(axes)||projection_tags::word(table)||
       projection_tags::word(car+0x858)||projection_tags::word(car+0x8c2)||
       projection_tags::word(sp+0x1b0)||projection_tags::word(sp+0x1bc)||
       projection_tags::word(sp+0x1ec))return false;
    u32 travel;
    if(wheel){
        const u32 lookup=0x801179f0u+2*(c.S4-47);
        if(projection_tags::word(lookup))return false;
        const unsigned corner=m.ReadU16(lookup);
        if(corner>=4)return false;
        const unsigned offset=0x2b4+48*corner;
        if(projection_tags::word(car+offset))return false;
        travel=u32(std::clamp(int32_t(read(object,offset)),-7864,7864));
    }else travel=read(frame,0x1b0)-read(object,0x858);
    auto* tmp=m.mapped_span(sp+0x118,28,true);
    auto* stack=m.mapped_span(sp-56,56,true);
    auto* out=m.mapped_span(dest,12,true);
    if(!tmp||!stack||!out)return false;
    u32 local[3],body[3],relative[3],result[3];
    for(unsigned i=0;i<3;++i)local[i]=read(part,i*4)-read(frame,0x18+i*4);
    local[1]-=travel;
    if((read(object,0x8c0)>>16)==3){
        if(c.S4==39)local[0]+=0xccc;
        if(c.S4==40)local[0]-=0xccc;
    }
    const auto rotate=[](const u32* v,const u8* a,u32* r){
        for(unsigned i=0;i<3;++i)
            r[i]=rounded(v[0],read(a,4*i))+rounded(v[1],read(a,12+4*i))+
                 rounded(v[2],read(a,24+4*i));
    };
    rotate(local,wheel?object+0xf0:frame+(basis-sp),body);
    for(unsigned i=0;i<3;++i)
        relative[i]=read(object,0xa0+4*i)+body[i]-read(camera,4*i);
    rotate(relative,matrix,result);
    c.A0=relative[2];c.A1=read(matrix,32);c.A2=dest;c.RA=0x800b1638u;
    fixed_product(c);
    c.V1=result[0];c.A3=result[1];c.T0=result[2];
    tags.general&=~0x80000ffcu;tags.special=0;
    const u32 saved[]={c.S0,c.S1,c.S2,c.S3,c.S4,c.RA};
    write(tmp,sp+0x118,body);write(tmp+16,sp+0x128,relative);
    write(stack+16,sp-40,result);write(stack+32,sp-24,saved);
    write(out,dest,result);
    return true;
}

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
