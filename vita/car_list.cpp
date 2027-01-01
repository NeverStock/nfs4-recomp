#ifdef NFS4_PROJECTED_PRECISION
#include "game.hpp"
#include "platform.hpp"
#include "projected_state.hpp"
#include "road_mesh.hpp"
#include "draw_packet.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <cstdlib>
#ifdef __vita__
#include <psp2/kernel/cpu.h>
#include <psp2/kernel/threadmgr.h>
#else
#include <condition_variable>
#include <mutex>
#include <thread>
#endif

namespace nfs4vita {
namespace {
constexpr u32 car_count_address=0x8013dae8;
constexpr u32 car_list_address=0x80110ca0;
constexpr u32 visibility_sp=0x1f8003fc;
constexpr u32 visibility_frame=visibility_sp-0x70;
constexpr unsigned max_cars=16;
constexpr auto bit(unsigned i){return std::uint64_t{1}<<i;}
constexpr u32 Cpu::*registers[]={
    nullptr,&Cpu::At,&Cpu::V0,&Cpu::V1,&Cpu::A0,&Cpu::A1,&Cpu::A2,&Cpu::A3,
    &Cpu::T0,&Cpu::T1,&Cpu::T2,&Cpu::T3,&Cpu::T4,&Cpu::T5,&Cpu::T6,&Cpu::T7,
    &Cpu::S0,&Cpu::S1,&Cpu::S2,&Cpu::S3,&Cpu::S4,&Cpu::S5,&Cpu::S6,&Cpu::S7,
    &Cpu::T8,&Cpu::T9,&Cpu::K0,&Cpu::K1,&Cpu::GP,&Cpu::SP,&Cpu::FP,&Cpu::RA,&Cpu::HI,&Cpu::LO
};
constexpr u32 preserved[]={16,17,18,19,20,21,31};
constexpr std::uint64_t preserved_mask=0x803f0000u|bit(29);

struct InputWord {u32 address=0,bits=0;};
struct VisibilityInput {
    std::array<InputWord,240> words{};
    // Indices are one-based. The snapshot never fills half the table.
    std::array<u8,512> index{};
    unsigned bucket(u32 address)const{
        unsigned h=((address>>2)*2654435769u)>>23;
        while(index[h]&&words[index[h]-1].address!=address)h=(h+1)&511;
        return h;
    }
    std::array<u32,max_cars> cars{};
    u32 view=0;
    unsigned size=0,count=0;

    bool copy(Memory& mem,u32 address){
        address&=~3u;
        if((address&0x1fffffffu)>=0x200000||size==words.size()||
           !mem.mapped_span(address,4,false))return false;
        auto& id=index[bucket(address)];
        if(!id){
            words[size++]={address,mem.ReadU32(address)};
            id=u8(size);
        }
        return true;
    }
    bool capture(Memory& mem,u32 render_view){
        view=render_view;
        size=0;
        index.fill(0);
        count=mem.ReadU32(car_count_address);
        if(!count||count>cars.size()||!mem.mapped_span(view,0x38,false))return false;
        const u32 player=mem.ReadU32(view+4);
        if(player>1)return false;
        const u32 camera_table=0x80110570+272*player;
        const u32 camera_lookup=0x80110d0c+4*player;
        const u32 camera=mem.ReadU32(camera_lookup);
        if(!camera||!copy(mem,camera_lookup)||!copy(mem,camera_table)||
           !copy(mem,camera_table+0x70)||!copy(mem,camera_table+0x74)||
           !copy(mem,camera+0x260)||!copy(mem,camera+0x278)||
           !copy(mem,camera+0x390)||!copy(mem,0x8013e6d8))return false;
        for(unsigned offset=4;offset<=0x34;offset+=4)if(!copy(mem,view+offset))return false;
        constexpr unsigned fields[]={0x74,0x90,0xa0,0xa4,0xa8,0x134,0x13c,0x260,0x8c0};
        for(unsigned i=0;i<count;++i){
            const u32 car=mem.ReadU32(car_list_address+4*i);
            if(!car||!mem.mapped_span(car,0x8c4,false))return false;
            cars[i]=car;
            for(unsigned offset:fields)if(!copy(mem,car+offset))return false;
        }
        return true;
    }
};
struct VisibilityResult {
    Cpu cpu{};
    std::uint64_t writes=0;
    std::array<u32,19> locals{};
    u32 local_writes=0;
    std::array<u8,48> reads{};
    unsigned read_count=0;
    u16 status=0;
    bool status_written=false, valid=true;
};

class VisibilityReplay {
    const VisibilityInput& input;
    VisibilityResult& result;
    const u32 car;
    std::uint64_t known=bit(2)|bit(16)|bit(17)|bit(19)|bit(29);
    u32 read_memory(u32 address,unsigned bytes){
        const unsigned shift=address&3;
        if(shift+bytes>4){reject();return 0;}
        const u32 base=address&~3u;
        u32 value=0;
        if(base>=visibility_frame&&base<visibility_frame+sizeof(result.locals)){
            const unsigned i=(base-visibility_frame)/4;
            if(!(result.local_writes&(1u<<i))){reject();return 0;}
            value=result.locals[i];
        }else{
            const auto id=input.index[input.bucket(base)];
            if(!id){reject();return 0;}
            const auto k=static_cast<u8>(id-1);
            auto read_end=result.reads.begin()+result.read_count;
            if(std::find(result.reads.begin(),read_end,k)==read_end){
                if(result.read_count==result.reads.size()){reject();return 0;}
                result.reads[result.read_count++]=k;
            }
            value=input.words[k].bits;
        }
        return value>>(shift*8);
    }
public:
    VisibilityReplay(const VisibilityInput& snap,VisibilityResult& prepared,u32 object):
        input(snap),result(prepared),car(object){}
    bool ok() const{return result.valid;}
    void reject(){result.valid=false;}
    u32 read(u32 value,unsigned index){
        if(!(known&bit(index)))reject();
        return value;
    }
    void assign(Cpu& cpu,u32 Cpu::*member,unsigned index,u32 value){
        cpu.*member=value;
        known|=bit(index);
        result.writes|=bit(index);
    }
    u8 ReadU8(u32 address){return static_cast<u8>(read_memory(address,1));}
    u16 ReadU16(u32 address){return static_cast<u16>(read_memory(address,2));}
    u32 ReadU32(u32 address){return read_memory(address,4);}
    void WriteU32(u32 address,u32 value){
        const u32 offset=address-visibility_frame;
        if(offset>=sizeof(result.locals)||(offset&3)){reject();return;}
        result.locals[offset/4]=value;
        result.local_writes|=1u<<(offset/4);
    }
    void WriteU16(u32 address,u16 value){
        if(address!=car+0x8c2){reject();return;}
        result.status=value;
        result.status_written=true;
    }
};

#include "car_visibility.inc"

enum class WorkerState {Idle, Pending, Ready, Closing};
VisibilityInput input;
std::array<VisibilityResult,max_cars> results;
std::atomic<WorkerState> state{WorkerState::Idle};
std::atomic<bool> road_requested{false};
// One immutable view at a time. The submission thread may claim work that
// has not started yet. It never reads a partially written surface.
enum class ViewState {Idle, Queued, Running};
std::atomic<ViewState> view_state{ViewState::Idle};
void (*view_job)()=nullptr;
bool run_view_job(){
    auto expected=ViewState::Queued;
    if(!view_state.compare_exchange_strong(expected,ViewState::Running,std::memory_order_acquire))return false;
    view_job();
    view_state.store(ViewState::Idle,std::memory_order_release);
    return true;
}
bool active=false;
unsigned frames=0,accepted=0,lookups=0,submitted=0;

bool execute(){
    const auto task=state.load(std::memory_order_acquire);
    if(task==WorkerState::Closing)return false;
    if(task==WorkerState::Pending){
        for(unsigned i=0;i<input.count;++i){
            auto& candidate=results[i];
            candidate={};
            auto& c=candidate.cpu;
            c.V0=0x80110000u;
            c.S0=0x80110570u;
            c.S1=input.cars[i];
            c.S3=input.view;
            c.SP=visibility_frame;
            VisibilityReplay replay(input,candidate,input.cars[i]);
            replay_visibility(c,replay);
        }
        state.store(WorkerState::Ready,std::memory_order_release);
    }
    run_view_job();
    if(road_requested.exchange(false,std::memory_order_acq_rel))geometry::run_road_preview();
#ifndef NFS4_DIRECT_DRAWS
    pack_draw_packets();
#endif
    return true;
}

#ifdef __vita__
SceUID signal=-1,thread=-1;
#ifdef NFS4_INDEPENDENT_SIM
// Only the simulation creates the list worker. The renderer may begin
// submitting reflections while the producer starts it for the first time.
std::atomic<SceUID> running_worker{-1};
#endif
int run(SceSize,void*){
    while(sceKernelWaitSema(signal,1,nullptr)>=0&&execute()){}
    return 0;
}
void notify_worker(){sceKernelSignalSema(signal,1);}
void close_worker(){
    while(state.load(std::memory_order_acquire)==WorkerState::Pending)sceKernelDelayThread(100);
    state.store(WorkerState::Closing,std::memory_order_release);
    notify_worker();
    sceKernelWaitThreadEnd(thread,nullptr,nullptr);
    sceKernelDeleteThread(thread);
    sceKernelDeleteSema(signal);
}
bool start_worker(){
    if(thread>=0)return true;
    signal=sceKernelCreateSema("Draw list work ready",0,0,1,nullptr);
    if(signal<0)return false;
    thread=sceKernelCreateThread("Draw list worker",run,0x10000100,0x8000,0,SCE_KERNEL_CPU_MASK_USER_0,nullptr);
    if(thread>=0&&sceKernelStartThread(thread,0,nullptr)>=0){
        std::atexit(close_worker);
#ifdef NFS4_INDEPENDENT_SIM
        running_worker.store(thread,std::memory_order_release);
#endif
        return true;
    }
    if(thread>=0)sceKernelDeleteThread(thread);
    sceKernelDeleteSema(signal);
    thread=signal=-1;
    return false;
}
#else
std::mutex work_mutex;
std::condition_variable ready;
std::thread thread;
void notify_worker(){std::lock_guard<std::mutex> lock(work_mutex);ready.notify_one();}
void close_worker(){
    while(state.load(std::memory_order_acquire)==WorkerState::Pending)std::this_thread::yield();
    state.store(WorkerState::Closing,std::memory_order_release);
    notify_worker();
    thread.join();
}
bool start_worker(){
    if(thread.joinable())return true;
    thread=std::thread([](){
        for(;;){
            std::unique_lock<std::mutex> lock(work_mutex);
            ready.wait(lock,[](){
                auto current=state.load(std::memory_order_acquire);
                return current==WorkerState::Pending||current==WorkerState::Closing||
                    view_state.load(std::memory_order_acquire)==ViewState::Queued||
                    road_requested.load(std::memory_order_acquire);
            });
            lock.unlock();
            if(!execute())return;
        }
    });
#ifndef __SWITCH__
    std::atexit(close_worker);
#endif
    return true;
}
#endif

void write_scalar(Memory& mem,u32 address,u32 value){
    mem.WriteU32(address,value);
    projection_tags::word(address)=0;
}
}

#ifdef __SWITCH__
void switch_close_list_worker(){
    if(thread.joinable())close_worker();
}
#endif
bool ensure_list_worker(){return Display_RaceActive&&!race_test_serial_lists()&&start_worker();}
static unsigned view_jobs=0,view_local=0,view_wait=0;
#ifdef NFS4_SCENE_JOBS
bool start_frame_job(void (*job)()){
    // Keep a single hand-off per producer. A nested job stays local.
    if(view_state.load(std::memory_order_acquire)!=ViewState::Idle||!ensure_list_worker()){
        job();return false;
    }
    view_job=job;
    view_state.store(ViewState::Queued,std::memory_order_release);
    notify_worker();
    return true;
}
bool finish_frame_job(bool* late){
    if(run_view_job())return false;
    if(view_state.load(std::memory_order_acquire)!=ViewState::Idle){
        if(late)*late=true;
        do {
#ifdef __vita__
            sceKernelDelayThread(30);
#else
            std::this_thread::yield();
#endif
        } while(view_state.load(std::memory_order_acquire)!=ViewState::Idle);
    }
    return true;
}
static bool queued_surfaces=false;
void start_car_surfaces(void (*job)()){
    queued_surfaces=start_frame_job(job);
    view_jobs+=queued_surfaces;
}
void finish_car_surfaces(){
    if(!queued_surfaces)return;
    queued_surfaces=false;
    bool late=false;
    if(!finish_frame_job(&late))++view_local;
    view_wait+=late;
}
#else
void start_car_surfaces(void (*job)()){
#if defined(__vita__) && defined(NFS4_INDEPENDENT_SIM)
    if(!Display_RaceActive||race_test_serial_lists()||running_worker.load(std::memory_order_acquire)<0){job();return;}
#else
    if(!ensure_list_worker()){job();return;}
#endif
    view_job=job;
    view_state.store(ViewState::Queued,std::memory_order_release);
    notify_worker();
    ++view_jobs;
}
void finish_car_surfaces(){
    if(run_view_job())++view_local;
    if(view_state.load(std::memory_order_acquire)!=ViewState::Idle){
        ++view_wait;
        do {
#ifdef __vita__
            sceKernelDelayThread(30);
#else
            std::this_thread::yield();
#endif
        } while(view_state.load(std::memory_order_acquire)!=ViewState::Idle);
    }
}
#endif
#ifdef __vita__
int draw_list_worker_id(){
#ifdef NFS4_INDEPENDENT_SIM
    return running_worker.load(std::memory_order_acquire);
#else
    return thread;
#endif
}
#endif
void signal_list_worker(){
    road_requested.store(true,std::memory_order_release);
    notify_worker();
}
void begin_car_visibility(Memory& mem,u32 view){
    active=false;
    if(!Display_RaceActive||race_test_serial_lists()||state.load(std::memory_order_acquire)==WorkerState::Pending||
       !input.capture(mem,view)||!start_worker())return;
    active=true;
    ++submitted;
    state.store(WorkerState::Pending,std::memory_order_release);
    notify_worker();
}

bool consume_car_visibility(Cpu& c,Memory& mem){
    ++lookups;
    if(!active||state.load(std::memory_order_acquire)!=WorkerState::Ready||
       c.SP!=visibility_sp||c.A1!=input.view||!mem.mapped_span(visibility_frame,0x70,true))return false;
    const auto end=input.cars.begin()+input.count;
    auto object=std::find(input.cars.begin(),end,c.A0);
    if(object==end)return false;
    const auto& candidate=results[object-input.cars.begin()];
    if(!candidate.valid||projection_tags::word(c.A0+0x8c0))return false;
    const auto affected=candidate.writes|preserved_mask|bit(4)|bit(5);
    if((projection_tags::regs.general&static_cast<u32>(affected))||
       (projection_tags::regs.special&static_cast<u32>(affected>>32)))return false;
    for(unsigned i=0;i<candidate.read_count;++i){
        const auto& source=input.words[candidate.reads[i]];
        if(projection_tags::word(source.address)||mem.ReadU32(source.address)!=source.bits)return false;
    }
    Cpu output=c;
    for(unsigned i=1;i<std::size(registers);++i){
        if(candidate.writes&~preserved_mask&bit(i))output.*registers[i]=candidate.cpu.*registers[i];
    }
    const u32 object_address=c.A0;
#ifdef NFS4_CAR_LIST_VERIFY
    const Cpu original=c;
    const auto original_tags=projection_tags::regs;
    nfs4_R3DCar_Visibilty__FP8Car_tObjP13DRender_tView(c,mem);
    if(std::memcmp(&c,&output,sizeof(Cpu))||projection_tags::regs.general!=original_tags.general||
       projection_tags::regs.special!=original_tags.special)
        unavailable("car visibility register mismatch",object_address);
    for(unsigned i=0;i<candidate.locals.size();++i)
        if((candidate.local_writes&(1u<<i))&&
           (mem.ReadU32(visibility_frame+4*i)!=candidate.locals[i]||projection_tags::word(visibility_frame+4*i)))
            unavailable("car visibility stack mismatch",i);
    for(unsigned i=0;i<std::size(preserved);++i)
        if(mem.ReadU32(visibility_frame+0x50+4*i)!=original.*registers[preserved[i]]||
           projection_tags::word(visibility_frame+0x50+4*i))
            unavailable("car visibility saved register mismatch",i);
    if(candidate.status_written&&
       (mem.ReadU16(object_address+0x8c2)!=candidate.status||projection_tags::word(object_address+0x8c0)))
        unavailable("car visibility status mismatch",object_address);
#else
    for(unsigned i=0;i<candidate.locals.size();++i)
        if(candidate.local_writes&(1u<<i))write_scalar(mem,visibility_frame+4*i,candidate.locals[i]);
    for(unsigned i=0;i<std::size(preserved);++i)
        write_scalar(mem,visibility_frame+0x50+4*i,c.*registers[preserved[i]]);
    if(candidate.status_written){
        mem.WriteU16(object_address+0x8c2,candidate.status);
        projection_tags::word(object_address+0x8c0)=0;
    }
    c=output;
#endif
    ++accepted;
    return true;
}

void end_car_visibility(){
    active=false;
    if(race_test_enabled()&&++frames%120==0){
        log_line("Car list visibility: %u/%u prepared entries, %u submitted views",accepted,lookups,submitted);
        log_line("Reflection views: %u queued %u local %u joined late",view_jobs,view_local,view_wait);
        view_jobs=view_local=view_wait=0;
        geometry::report_road_preview();
        report_draw_packets();
        accepted=lookups=submitted=0;
    }
}
}
#else
namespace nfs4vita {
bool ensure_list_worker(){return false;}
void signal_list_worker(){}
#ifdef __vita__
int draw_list_worker_id(){return -1;}
#endif
}
#endif
