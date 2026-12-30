#if defined(NFS4_PROJECTED_PRECISION) && defined(NFS4_DIRECT_DRAWS)
#include "game.hpp"
#ifdef NFS4_VEHICLE_JOBS
#include "vehicle_step.hpp"
#include "lan.hpp"
#include "platform.hpp"
#include <algorithm>

namespace nfs4vita {
bool start_frame_job(void (*)());
bool finish_frame_job(bool*);
namespace vehicles {
namespace {
constexpr u32 player=0x800acdf8,opponent=0x8006a384,gravity=0x800a41d8,
              velocity=0x800a2974,road=0x800a2074;
constexpr unsigned max_cars=16;
struct Slot {u32 callback,object;};
struct Group {
    Slot entries[max_cars];
    unsigned length,split;
    Lane a,b;
};
Group batch{};
Cpu batch_start;
struct Stats {
    unsigned groups,cars,parallel,worker_cars,conflicts,interrupts,rejected,ai,physics,ground,other;
} stats{};

bool read_word(Memory& m,u32 address,u32& value){
    if((address&3)||address-0x80000000u>=Lane::ram||projection_tags::word(address))return false;
    value=m.ReadU32(address);
    return true;
}

void advance(Cpu& c,const Slot& slot){
    c.S0+=16;++c.S1;c.V0=slot.callback;c.A0=slot.object;c.RA=0x800b721c;
}
void run(Lane& lane,unsigned first,unsigned last){
    auto& c=lane.cpu;
    for(unsigned i=first;i<last;++i){
        if(i!=first){
            if(!lane.poll()){lane.valid=false;return;}
            advance(c,batch.entries[i]);
            lane.access(0,(1ull<<1)|(1ull<<3)|(1ull<<30));
        }
        const auto sp=c.SP,s0=c.S0,s1=c.S1,s2=c.S2;
        if(!simulate(c,lane,c.V0)||!lane.valid||c.SP!=sp||c.S0!=s0||c.S1!=s1||c.S2!=s2){
            lane.valid=false;return;
        }
    }
}
void tail(){run(batch.b,batch.split,batch.length);}

bool changed(const Lane& lane,u32 address){
    const auto i=lane.pages[(address&0x1fffff)/64];
    return i&&(lane.lines[i].dirty&(1u<<((address/4)&15)));
}
bool safe(const Lane& lane,const Cpu& initial){
    if(!lane.valid||changed(lane,initial.S2+4))return false;
    // A callback may replace future schedule entries or shorten the list.
    for(unsigned i=1;i<batch.length;++i)
        if(changed(lane,initial.S0+16*i+12)||changed(lane,initial.S0+16*i+16))return false;
    return true;
}
bool combine(const Lane& a,const Lane& b,Cpu& output,bool controller=false){
    // Compare exact input words, including any reads of caller scratch
    // space before a local store. Never publish out of order.
    for(unsigned i=1;i<=b.count;++i){
        const auto& line=b.lines[i];
        const unsigned index=a.pages[line.address/64];
        if(!index)continue;
        const auto& first=a.lines[index];
        unsigned overlap=first.dirty&line.inputs;
        while(overlap){
            unsigned pos=4*__builtin_ctz(overlap);
            if(std::memcmp(first.bytes+pos,a.source(line.address+pos),4))return false;
            overlap&=overlap-1;
        }
    }
    auto prior=a.cpu;
    if(!controller)advance(prior,batch.entries[batch.split]);
    static_assert(offsetof(Cpu,LO)==32*4);
    u32 words[33],original[33],last[33];
    std::memcpy(words,&prior,sizeof(words));
    std::memcpy(original,&batch_start,sizeof(original));
    std::memcpy(last,&b.cpu,sizeof(last));
    for(unsigned i=0;i<33;++i){
        const auto bit=1ull<<i;
        if((b.incoming&bit)&&words[i]!=original[i])return false;
        if(b.written&bit)words[i]=last[i];
    }
    output=prior;
    std::memcpy(&output,words,sizeof(words));
    return true;
}
inline void commit(Memory& m,u32 off,u32 value){
    m.WriteU32(off<Lane::ram?off+0x80000000u:off-Lane::ram+0x1f800000u,value);
    projection_tags::words[off/4]=0;
}
template<class Store> void publish(const Lane& lane,Store store){
    for(unsigned i=1;i<=lane.count;++i){
        const auto& line=lane.lines[i];
        for(unsigned mask=line.dirty;mask;mask&=mask-1){
            unsigned pos=4*__builtin_ctz(mask);
            const auto off=line.address+pos;
            u32 value;
            std::memcpy(&value,line.bytes+pos,4);
            store(off,value);
        }
    }
}
#ifdef NFS4_VERIFY_SIMULATION
void verify(Cpu& c,Memory& m,const Cpu& expected,unsigned polls,unsigned n,GameFunction reference=nullptr){
    static u8 image[Lane::ram+projection_tags::scratch_bytes];
    static auto tags=projection_tags::words;
    tags=projection_tags::words;
    std::memcpy(image,batch.a.base,Lane::ram);
    std::memcpy(image+Lane::ram,batch.a.scratch,projection_tags::scratch_bytes);
    auto store=[](u32 off,u32 data){std::memcpy(image+off,&data,4);tags[off/4]=0;};
    publish(batch.a,store);
    if(n>batch.split)publish(batch.b,store);
    const unsigned countdown=poll_countdown-polls;
    for(unsigned i=0;i<n;++i){
        if(i&&!reference){--poll_countdown;advance(c,batch.entries[i]);}
        if(reference)reference(c,m);else Dispatcher_Call(c,m,c.V0);
    }
    if(std::memcmp(&c,&expected,sizeof(Cpu))||countdown!=poll_countdown||
       projection_tags::regs.general||projection_tags::regs.special)
        unavailable("Vehicle batch CPU or interrupt mismatch",batch.entries[0].callback);
    if(tags!=projection_tags::words)unavailable("Vehicle batch precision mismatch",batch.entries[0].callback);
    if(std::memcmp(image,batch.a.base,Lane::ram)||
       std::memcmp(image+Lane::ram,batch.a.scratch,projection_tags::scratch_bytes))
    {
        unsigned differences=0;
        for(unsigned i=0;i<sizeof(image);i+=4){
            u32 expected_word,actual;
            std::memcpy(&expected_word,image+i,4);
            std::memcpy(&actual,batch.a.source(i),4);
            if(expected_word!=actual&&++differences<=10)
                log_line("Vehicle offset %x expected %x got %x entries %u split %u",i,expected_word,actual,n,batch.split);
        }
        unavailable("Vehicle batch memory mismatch",batch.entries[0].callback);
    }
}
#endif
}
}

namespace vehicles {
namespace {
constexpr u32 decisions=0x8005ba2c;
void think(Lane& lane,unsigned steps){
    auto& c=lane.cpu;
    while(steps--){
        const u32 s0=c.S0,s2=c.S2,s3=c.S3,sp=c.SP;
        if(!simulate(c,lane,decisions)||!lane.valid||c.S0!=s0+4||c.S2!=s2+4||
           c.S3!=s3+1||c.SP!=sp){
            lane.valid=false;return;
        }
    }
}
void think_tail(){think(batch.b,batch.length-batch.split);}
}
}

// Independent runs of the high-level controller loop. Include the call
// eligibility check and the car's state machine in each run. Audio, vehicle
// creation, police events and unknown virtual targets retry in guest order.
bool step_decisions(Cpu& c,Memory& m,GameFunction reference){
    // The batched interpreter bypasses the per-car network guard.
    if(nfs4lan::hasRemoteTraffic())return false;
    using namespace vehicles;
    if(!Display_RaceActive||!c.S3||c.S3>=max_cars||c.S0!=0x8010d994u+c.S3*4||
       c.S2!=0x80110ca0u+c.S3*4||projection_tags::regs.general||projection_tags::regs.special)return false;
    u32 count;
    if(!read_word(m,0x8013dae8,count)||count>max_cars||count<=c.S3+1)return false;
    auto* base=m.mapped_span(0x80000000u,Lane::ram,false);
    auto* scratch=m.mapped_span(0x1f800000u,0x1000,false);
    if(!base||!scratch)return false;
    auto& a=batch.a;
    auto& b=batch.b;
    const unsigned n=count-c.S3;
    batch.entries[0].callback=decisions;
    batch.length=n;
    batch.split=n/2;
    a.begin(c,base,scratch);
    batch_start=c;
    batch_start.S0+=4*batch.split;
    batch_start.S2+=4*batch.split;
    batch_start.S3+=batch.split;
    b.begin(batch_start,base,scratch);
    const bool queued=start_frame_job(think_tail);
    think(a,batch.split);
    const bool remote=queued&&finish_frame_job(nullptr);
    if(!a.valid||a.polls>=poll_countdown)return false;
    unsigned accepted=batch.split,polls=a.polls;
    Cpu result=a.cpu;
    if(b.valid&&polls+b.polls<poll_countdown&&combine(a,b,result,true)){
        accepted=n;
        polls+=b.polls;
    }
#ifdef NFS4_VERIFY_SIMULATION
    verify(c,m,result,polls,accepted,reference);
#else
    (void)reference;
    auto store=[&](u32 off,u32 v){
        commit(m,off,v);
    };
    publish(a,store);
    if(accepted==n)publish(b,store);
    c=result;
    poll_countdown-=polls;
#endif
    static unsigned groups=0,traffic=0,rivals=0,parallel=0,split=0;
    traffic+=a.traffic;rivals+=a.opponents;
    if(accepted==n){
        traffic+=b.traffic;rivals+=b.opponents;
        if(remote)parallel+=b.traffic+b.opponents;
    }else ++split;
    if(++groups%256==0&&race_test_enabled())
        log_line("AI groups %u traffic %u rivals %u remote %u prefix %u",groups,traffic,rivals,parallel,split);
    return true;
}

void apply_player_forces(Cpu& c,Memory& m,GameFunction reference){
    using namespace vehicles;
    if(!Display_RaceActive||projection_tags::regs.general||projection_tags::regs.special){
        reference(c,m);return;
    }
    auto& lane=batch.a;
    auto* ram=m.mapped_span(0x80000000u,Lane::ram,false);
    auto* local=m.mapped_span(0x1f800000u,0x1000,false);
    if(!ram||!local){reference(c,m);return;}
    lane.begin(c,ram,local);
    if(!simulate(lane.cpu,lane,player)||!lane.valid||lane.polls>=poll_countdown){
        reference(c,m);return;
    }
#ifdef NFS4_VERIFY_SIMULATION
    batch.split=1;
    batch.entries[0].callback=player;
    verify(c,m,lane.cpu,lane.polls,1,reference);
#else
    publish(lane,[&](u32 off,u32 v){
        commit(m,off,v);
    });
    c=lane.cpu;
    poll_countdown-=lane.polls;
#endif
    ++stats.physics;
}

// Called after the scheduler has resolved the first slot. While the worker
// runs the entire borrowed memory image is immutable, including scratch.
bool step_vehicles(Cpu& c,Memory& m){
    using namespace vehicles;
    const u32 id=c.V0;
    if(id!=gravity&&id!=opponent&&id!=velocity&&id!=road)return false;
    if(id==opponent&&nfs4lan::hasRemoteTraffic())return false;
    if(id==gravity&&nfs4lan::remotePursuit())return false;
    if(!Display_RaceActive||c.RA!=0x800b721c||projection_tags::regs.general||
       projection_tags::regs.special||c.S1>=256||c.S0-0x80000000u>Lane::ram-16*(max_cars+1)||
       c.S2-0x80000000u>Lane::ram-8||c.SP-0x1f800000u>=0x1000)return false;
    u32 total;
    if(!read_word(m,c.S2+4,total)||total>256||c.S1>=total)return false;
    batch.entries[0]={id,c.A0};
    const auto next=id;
    unsigned n=1;
    while(n<max_cars&&n<total-c.S1){
        auto& slot=batch.entries[n];
        const auto a=c.S0+16*n+12;
        if(!read_word(m,a,slot.callback)||slot.callback!=next||
           !read_word(m,a+4,slot.object))break;
        ++n;
    }
    if(n<2&&id!=gravity)return false;
    auto* ram=m.mapped_span(0x80000000u,Lane::ram,false);
    auto* local=m.mapped_span(0x1f800000u,0x1000,false);
    if(!ram||!local)return false;
    auto& a=batch.a;
    auto& b=batch.b;
    a.begin(c,ram,local);
    batch.length=n;
    const bool fork=n>=3&&(id==opponent||id==gravity);
    batch.split=fork?(n+1)/2:n;
    bool queued=false;
    if(fork){
        batch_start=c;
        batch_start.S0+=16*(batch.split-1);
        batch_start.S1+=batch.split-1;
        advance(batch_start,batch.entries[batch.split]);
        b.begin(batch_start,ram,local);
        queued=start_frame_job(tail);
    }
    run(a,0,batch.split);
    const bool remote=queued&&finish_frame_job(nullptr);
    if(!safe(a,c)){++stats.rejected;return false;}
    if(a.polls>=poll_countdown){++stats.interrupts;return false;}
    unsigned count=batch.split,polls=a.polls;
    Cpu result=a.cpu;
    if(fork){
        if(!safe(b,c))++stats.rejected;
        else if(polls+1+b.polls>=poll_countdown)++stats.interrupts;
        else if(!combine(a,b,result))++stats.conflicts;
        else{
            polls+=1+b.polls;
            count=n;
            ++stats.parallel;
            if(remote)stats.worker_cars+=n-batch.split;
        }
    }
#ifdef NFS4_VERIFY_SIMULATION
    verify(c,m,result,polls,count);
#else
    auto store=[&](u32 off,u32 v){
        commit(m,off,v);
    };
    publish(a,store);
    if(count>batch.split)publish(b,store);
    c=result;
    poll_countdown-=polls;
#endif
    stats.cars+=count;
    if(id==opponent)stats.ai+=count;
    else if(id==gravity)stats.ground+=count;
    else stats.other+=count;
    if(++stats.groups%1024==0&&race_test_enabled())
        log_line("Vehicle groups %u cars %u joined %u tail %u conflicts %u irq %u rejected %u player %u AI %u ground %u other %u",
                 stats.groups,stats.cars,stats.parallel,stats.worker_cars,stats.conflicts,stats.interrupts,stats.rejected,
                 stats.physics,stats.ai,stats.ground,stats.other);
    return true;
}
}
#endif
#endif
