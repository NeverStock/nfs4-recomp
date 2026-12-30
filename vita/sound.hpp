#pragma once
#include "runtime.hpp"
#include "audio_stream.hpp"
#include <optional>
namespace nfs4vita {
// CPU register writes, DMA transfers and the hardware audio worker share one SPU.
class SoundLock {
public:
#if defined(__vita__) || defined(__SWITCH__)
    SoundLock();
    ~SoundLock();
#else
    SoundLock() = default;
#endif
    SoundLock(const SoundLock&)=delete;
    SoundLock& operator=(const SoundLock&)=delete;
};
// Only the game thread enters a dispatch. The mixer always takes the
// underlying mutex directly, without reading this game-thread state.
// Acquire lazily so interrupts without SPU traffic cannot stall the mixer.
template<class Lock> class SoundDispatchScope {
    std::optional<Lock> held;
    static inline SoundDispatchScope* current=nullptr;
    SoundDispatchScope* previous;
public:
    explicit SoundDispatchScope(bool enable=true):previous(current){
        if(enable&&!current)current=this;
    }
    ~SoundDispatchScope(){current=previous;}
    SoundDispatchScope(const SoundDispatchScope&)=delete;
    SoundDispatchScope& operator=(const SoundDispatchScope&)=delete;
    // A handler may re-enter the polling loop. Do not hold the mutex
    // across another timer poll, especially if waiting for an SPU IRQ.
    static void flush(){if(current)current->held.reset();}
    class Access {
        std::optional<Lock> local;
    public:
        Access(){
            if(!current)local.emplace();
            else if(!current->held)current->held.emplace();
        }
        Access(const Access&)=delete;
        Access& operator=(const Access&)=delete;
    };
};
#if defined(__vita__) && defined(NFS4_DIRECT_DRAWS)
using SoundDispatch=SoundDispatchScope<SoundLock>;
using GameSoundLock=SoundDispatch::Access;
#else
using GameSoundLock=SoundLock;
#endif
#ifdef __SWITCH__
bool start_audio_output();
void stop_audio_output();
#else
void start_audio_output();
#endif
#ifdef __vita__
void report_audio_pause(bool pause);
#endif
void render_sound_block(int16_t *samples,int frames);
void spu_step();
u16 spu_read(u32 reg);
void spu_write(u32 reg,u16 value);
u8 *spu_ram();
void spu_touched(u32 addr,int bytes,bool upload);
audio::StreamStats spu_take_stats();
bool spu_irq();
void spu_cd_init();
int xa_take(int16_t *left,int16_t *right,int count);
void sound_submit(const int16_t *interleaved,int count);
}
