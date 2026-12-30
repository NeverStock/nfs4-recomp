// Workers prepare separate blocks of immutable packets. The producer consumes
// completed blocks in submission order, including when one worker finishes early.
template<class Packet,class Result,void (*build)(const Packet&,Result&),void (*commit)(Result&)>
class PacketQueue {
    static constexpr unsigned lanes=2,slots=4,capacity=32;
    struct Block {
        unsigned count=0;
        SDL_sem *done=nullptr;
        Packet items[capacity];
        Result result;
    };
    struct Lane {
        PacketQueue *queue=nullptr;
        unsigned index=0;
        SDL_sem *ready=nullptr;
        SDL_Thread *worker=nullptr;
#ifdef __vita__
        std::atomic<int> thread_id{-1};
        int affinity=0;
        int affinity_result=0;
#endif
    };
    Block blocks[slots]{};
    Lane workers[lanes]{};
    unsigned active=0,write_slot=0,read_slot=0,pending=0,in_flight=0;
#ifdef __vita__
    bool measure=false;
    std::uint64_t wait_us=0;
#endif
    static int execute(void *arg){
        auto& lane=*static_cast<Lane*>(arg);
        auto& queue=*lane.queue;
#ifdef __vita__
        const int id=sceKernelGetThreadId();
        if(lane.affinity)lane.affinity_result=sceKernelChangeThreadCpuAffinityMask(id,lane.affinity);
        lane.thread_id.store(id,std::memory_order_release);
#endif
        unsigned slot=lane.index;
        for(;;){
            SDL_SemWait(lane.ready);
            auto& block=queue.blocks[slot];
            if(!block.count)return 0;
            for(unsigned i=0;i<block.count;++i)build(block.items[i],block.result);
            SDL_SemPost(block.done);
            slot=(slot+queue.active)%slots;
        }
    }
    void publish(){
        blocks[write_slot].count=pending;
        SDL_SemPost(workers[write_slot%active].ready);
        write_slot=(write_slot+1)%slots;
        ++in_flight;
        pending=0;
    }
    void collect(){
        auto& block=blocks[read_slot];
#ifdef __vita__
        const auto start=measure?sceKernelGetProcessTimeWide():0;
#endif
        SDL_SemWait(block.done);
#ifdef __vita__
        if(measure)wait_us+=sceKernelGetProcessTimeWide()-start;
#endif
        commit(block.result);
        read_slot=(read_slot+1)%slots;
        --in_flight;
    }
public:
    unsigned start(unsigned requested=lanes,bool pin=false){
#ifndef __vita__
        (void)pin;
#endif
        for(auto& block:blocks){
            block.done=SDL_CreateSemaphore(0);
            if(!block.done)return 0;
        }
        for(unsigned i=0;i<lanes&&i<requested;++i){
            auto& lane=workers[i];
            lane.queue=this;
            lane.index=i;
#ifdef __vita__
            lane.affinity=pin?(i?SCE_KERNEL_CPU_MASK_USER_2:SCE_KERNEL_CPU_MASK_USER_0):0;
#endif
            lane.ready=SDL_CreateSemaphore(0);
            if(!lane.ready)break;
            lane.worker=SDL_CreateThreadWithStackSize(execute,i?"NFS4 geometry 2":"NFS4 geometry 1",96*1024,&lane);
            if(!lane.worker)break;
            ++active;
        }
        return active;
    }
    // Write directly to an unowned slot. No worker can see a partial
    // command, even when the last item fills the block. The producer must
    // set all fields consumed by build and must not re-enter this queue.
    template<class Fill> void emplace(Fill&& fill){
        if(!pending&&in_flight==slots)collect();
        auto& block=blocks[write_slot];
        auto& item=block.items[pending];
        fill(item);
        if(!active){
            build(item,block.result);
            commit(block.result);
            return;
        }
        if(++pending==capacity)publish();
    }
    void drain(){
        if(pending)publish();
        while(in_flight)collect();
    }
#ifdef __vita__
    void begin_measurement(){measure=true;}
    std::uint64_t queue_wait_us() const{return wait_us;}
    int thread_id(unsigned lane) const{return workers[lane].thread_id.load(std::memory_order_acquire);}
    int affinity_result(unsigned lane) const{return workers[lane].affinity_result;}
#endif
    void close(){
        drain();
        for(unsigned i=0;i<active;++i){
            const unsigned slot=(write_slot+i)%slots;
            blocks[slot].count=0;
            SDL_SemPost(workers[slot%active].ready);
        }
        for(auto& lane:workers){
            if(lane.worker)SDL_WaitThread(lane.worker,nullptr);
            if(lane.ready)SDL_DestroySemaphore(lane.ready);
            lane.worker=nullptr;
            lane.ready=nullptr;
        }
        for(auto& block:blocks){
            if(block.done)SDL_DestroySemaphore(block.done);
            block.done=nullptr;
        }
        active=0;
    }
};
