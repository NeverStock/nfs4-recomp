#pragma once
// Host-only differential audit. Snapshot the touched RAM, projection tags,
// register file and interrupt phase. Replay each accepted call on the very
// same input and continue with the reference's result.
namespace simulation_check {
struct Span {
    u32 address,bytes;
    u8 *ram,*tags;
    u8 data[276],provenance[69];
    bool take(Memory& m,u32 a,u32 n){
        address=a;bytes=n;
        if(n>sizeof(data)||((n|a)&3)||!(ram=m.mapped_span(a,n,false)))return false;
        tags=&projection_tags::word(a);
        std::memcpy(data,ram,n);
        std::memcpy(provenance,tags,n/4);
        return true;
    }
    void restore(){
        std::memcpy(ram,data,bytes);
        std::memcpy(tags,provenance,bytes/4);
    }
    bool matches()const{
        return !std::memcmp(data,ram,bytes)&&!std::memcmp(provenance,tags,bytes/4);
    }
};
struct State {
    Cpu cpu;
    projection_tags::RegisterTags regs;
    unsigned phase;
    Span spans[3];
    unsigned count=0;
    bool take(const Cpu& c,Memory& m,unsigned kind,const Cpu& initial){
        cpu=c;regs=projection_tags::regs;phase=poll_countdown;
        auto part=[&](u32 a,u32 n){return spans[count++].take(m,a,n);};
        if(kind==18){
            if(initial.S3>=4||initial.S2!=0x80110570u+initial.S3*0x110u)return false;
            return part(initial.SP-120,120)&&part(initial.SP,0x110)&&part(m.ReadU32(initial.S2)+8,104);
        }
        if(kind==29)return part(initial.SP-24,20);
        if(kind==30)return initial.S4<57&&part(initial.SP-56,56)&&part(initial.SP+0x118,28)&&
            part(m.ReadU32(initial.GP+0xe34)+12*initial.S4,12);
        if(kind==25)return part(initial.S0,132)&&part(initial.SP-16,12)&&part(initial.SP+16,8);
        if(kind==26||kind==28)return part(initial.A0,132);
        if(kind==27)return part(initial.A0,132)&&part(initial.SP-16,12);
        if(kind==19)return part(initial.SP-128,128);
        if(kind==20)return part(initial.A1,20);
        if(kind==21)return part(initial.A1+20,12);
        if(kind==22)return part(initial.S2+0xa0,24);
        if(kind==23)return part(initial.S2+20,32);
        if(kind==24)return part(initial.V0-100,104);
        if(kind==0)return part(initial.SP-24,20)&&part(initial.A1,124);
        if(kind==1){
            const u32 view=0x80110570u+initial.A0*0x110u;
            return initial.A0<4&&part(initial.SP-120,120)&&part(initial.A1,104)&&part(m.ReadU32(view)+8,104);
        }
        if(kind==2)return true;
        if(kind==4)return part(initial.A1,36);
        if(kind==5||kind==6||kind==11||kind==12)return true;
        if(kind==16)return part(initial.SP+16,8)&&part(initial.S2+12,4)&&part(initial.S2+64,4);
        if(kind==17)return true;
        if(kind==13)return part(initial.SP+16,276);
        if(kind==14||kind==15)return part(0x80117b64,60);
        if(kind==10)return part(initial.S5+0x418,24);
        if(kind>=7&&kind<=9)return part(initial.A0,36)&&part(initial.SP-56,56);
        return part(initial.SP-24,24)&&part(initial.A1,4)&&part(initial.A2,4);
    }
    void restore(Cpu& c){
        c=cpu;projection_tags::regs=regs;poll_countdown=phase;
        for(unsigned i=0;i<count;i++)spans[i].restore();
    }
    bool matches(const Cpu& c)const{
        if(std::memcmp(&cpu,&c,sizeof(c))||poll_countdown!=phase||
           projection_tags::regs.general!=regs.general||projection_tags::regs.special!=regs.special)return false;
        for(unsigned i=0;i<count;i++)if(!spans[i].matches())return false;
        return true;
    }
};
}
int prepare_road_search(Cpu&,Memory&);
bool check_road_search(Cpu& c,Memory& m,bool(*search)(Cpu&,Memory&,int)){
    using simulation_check::State;
    State before,after;
    if(!before.take(c,m,25,c))return search(c,m,0);
    const int step=prepare_road_search(c,m);
    if(!step){
        if(!before.matches(c))unavailable("Quad fallback modified input",c.S0);
        return search(c,m,0);
    }
    const bool result=search(c,m,step);
    after.take(c,m,25,before.cpu);
    before.restore(c);
    if(search(c,m,0)!=result||!after.matches(c)){
        log_line("Quad mismatch step %d tags %x/%x phase %u/%u",step,
                 after.regs.general,projection_tags::regs.general,after.phase,poll_countdown);
        for(unsigned i=0;i<sizeof(Cpu)/4;++i){
            u32 x,y;std::memcpy(&x,reinterpret_cast<const u8*>(&after.cpu)+i*4,4);
            std::memcpy(&y,reinterpret_cast<const u8*>(&c)+i*4,4);
            if(x!=y)log_line("Reg %u native %x reference %x",i,x,y);
        }
        for(unsigned i=0;i<after.count;++i)if(!after.spans[i].matches())log_line("RAM mismatch %x",after.spans[i].address);
        unavailable("Quad replay mismatch",c.S0);
    }
    static unsigned batches[2]{};
    auto& count=batches[step<0];
    if(++count==1||count%1000==0)
        log_line("Simulation matched %s %u of %u groups",step<0?"quadReverse":"quadForward",count,count);
    return result;
}
unsigned skip_camera_probes(Cpu&,Memory&,int);
bool check_camera_probes(Cpu& c,Memory& m,int step,bool(*reference)(Cpu&,Memory&,unsigned)){
    using simulation_check::State;
    State before,after;
    if(!before.take(c,m,18,c))return false;
    const auto n=skip_camera_probes(c,m,step);
    if(!n){
        if(!before.matches(c))unavailable("Camera fallback modified input",c.S1);
        return false;
    }
    if(!reference(c,m,1)||!after.take(c,m,18,before.cpu))
        unavailable("Camera batch left the quad",n);
    before.restore(c);
    if(!reference(c,m,n+1)||!after.matches(c))
        unavailable("Camera probe replay mismatch",n);
    static unsigned groups[3]{},visits[3]{};
    const unsigned direction=step==0?2:unsigned(step<0);
    auto& count=groups[direction];
    auto& total=visits[direction];
    total+=n;
    if(++count==1||!(count%100))
        log_line("Simulation matched %s %u of %u groups",step==0?"cameraLinear":step<0?"cameraNegative":"cameraPositive",total,count);
    return true;
}
unsigned sleeping_tasks(Cpu&,Memory&);
unsigned check_sleeping_tasks(Cpu& c,Memory& m,void(*reference)(Cpu&,Memory&,unsigned)){
    using simulation_check::State;
    State before,after;
    before.take(c,m,11,c);
    const auto n=sleeping_tasks(c,m);
    if(!n)return 0;
    after.take(c,m,11,c);
    before.restore(c);
    reference(c,m,n);
    if(!after.matches(c))unavailable("System task mismatch",n);
    static unsigned groups;
    if(++groups==1||groups%10000==0)log_line("Simulation matched sleeping groups %u",groups);
    return n;
}
unsigned select_pose_part(Cpu&,Memory&);
unsigned check_pose(Cpu& c,Memory& m,unsigned(*reference)(Cpu&,Memory&,unsigned)){
    using simulation_check::State;
    static unsigned calls=0,accepted=0;
    ++calls;
    State before,after;
    before.take(c,m,11,c);
    const unsigned result=select_pose_part(c,m);
    after.take(c,m,11,c);
    const unsigned visits=before.phase-after.phase;
    before.restore(c);
    if(reference(c,m,visits)!=result||!after.matches(c))unavailable("Simulation mismatch pose",calls);
    if(visits){
        ++accepted;
        if(accepted==1||!(accepted%1000))log_line("Simulation matched pose %u of %u",accepted,calls);
    }
    return result;
}
bool try_simulation(Cpu& c,Memory& m,unsigned kind,bool(*native)(Cpu&,Memory&),GameFunction reference){
    using simulation_check::State;
    static const char* names[]={"ground","slope","ratio","sincos","rotation",
                                "slice","circle","axisX","axisY","axisZ","basis","slot","advance","contacts","bodyParts","lampParts","material","scheduleNext",
                                "camera","objectClip","worldMatrix","worldTranslation","integrate","lampTransform","carReset",
                                "quadScan","roadStrip","firstCorners","worldCorners","atan","partPosition"};
    static constexpr unsigned capacity=sizeof(names)/sizeof(names[0]);
    static unsigned accepted[capacity]{},calls[capacity]{};
    if(kind>=capacity)unavailable("Unknown simulation check",kind);
    ++calls[kind];
    State before,after;
    if(!before.take(c,m,kind,c))return false;
    if(!native(c,m)){
        if(!before.matches(c))unavailable("Simulation fallback modified input",kind);
        return false;
    }
    if(!after.take(c,m,kind,before.cpu))unavailable("Simulation snapshot",kind);
    before.restore(c);
    reference(c,m);
    if(!after.matches(c)){
        log_line("Simulation mismatch %s call %u tags %x/%x special %x/%x phase %u/%u",names[kind],calls[kind],
                 after.regs.general,projection_tags::regs.general,after.regs.special,projection_tags::regs.special,
                 after.phase,poll_countdown);
        for(unsigned i=0;i<sizeof(Cpu)/4;++i){
            u32 x,y;std::memcpy(&x,reinterpret_cast<const u8*>(&after.cpu)+i*4,4);
            std::memcpy(&y,reinterpret_cast<const u8*>(&c)+i*4,4);
            if(x!=y)log_line("Reg %u native %x reference %x",i,x,y);
        }
        for(unsigned i=0;i<after.count;++i)if(!after.spans[i].matches())log_line("RAM mismatch %x",after.spans[i].address);
        unavailable("Simulation result mismatch",kind);
    }
    const unsigned n=++accepted[kind];
    if(n==1||n%1000==0)log_line("Simulation matched %s %u of %u",names[kind],n,calls[kind]);
    return true;
}
void check_simulation(Cpu& c,Memory& m,unsigned kind,bool(*native)(Cpu&,Memory&),GameFunction reference){
    if(!try_simulation(c,m,kind,native,reference))reference(c,m);
}
