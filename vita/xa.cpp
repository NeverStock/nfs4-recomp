#include "stream.hpp"
#include "platform.hpp"
#include "sound.hpp"
#include "sound_transfer.hpp"
#include "audio_output.hpp"
#include <atomic>
#include "race_latency.hpp"
#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#ifdef __SWITCH__
#include <switch.h>
#endif
#ifdef __vita__
#include <string>
#include <psp2/audioout.h>
#include <psp2/kernel/cpu.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/threadmgr.h>
#endif

namespace nfs4vita {
namespace {
struct Stereo { int16_t left, right; };
struct Predictor { int prev=0, older=0; };
Predictor left, right;
Stereo last{};
unsigned phase=0;
std::array<Stereo,32768> xa_pcm{};
unsigned xa_written=0,xa_consumed=0;
#ifdef __vita__
// 294 source samples at 44.1 kHz cover exactly 320 Vita output samples at 48 kHz.
// Keeping this clock on the audio thread avoids running a backlog of voices on
// the game thread after a slow frame.
int audio_port=-1;
SceUID mixer_thread=-1;
SceKernelLwMutexWork sound_mutex{};
void ensure_sound_mutex(){
    static const int initialized=sceKernelCreateLwMutex(&sound_mutex,"NFS4 SPU",0,0,nullptr);
    if(initialized<0)unavailable("Vita sound mutex",initialized);
}
// Only the game thread writes the journal. Publish one small window
// without ever blocking an audio deadline on storage or the log queue.
struct AudioReport {
    audio::OutputWindow window{};
    unsigned sequence=0;
    int priority=0,rc=0;
    audio::StreamStats stream{};
};
AudioReport published{},preview{};
std::atomic<bool> report_ready{},preview_ready{};
// The game thread owns the voice counters, recent history and JSON.
// Its polling and screenshots never need a round trip to the audio thread.
audio::VoiceEvents keys{};
struct Entry { AudioReport report{};audio::VoiceEvents voices{}; };
Entry history[4]{};
AudioReport partial{};
bool compare_priority=false;
std::atomic<bool> report_paused{false};
std::atomic<unsigned> held_periods{0};
int output(SceSize,void*) {
    using audio::Output;
    int16_t source[Output::input*2];
    Output out{};
    SceKernelThreadInfo info{};
    info.size=sizeof(info);
    const auto id=sceKernelGetThreadId();
    const int normal=sceKernelGetThreadInfo(id,&info)==0?info.currentPriority:0;
    int priority=normal;
    auto set_priority=[&](bool boost){
        if(normal<=1)return;
        const int wanted=normal-int(boost);
        if(priority!=wanted&&sceKernelChangeThreadPriority(id,wanted)==0)priority=wanted;
    };
    // The one-shot comparison alternates 30 s intervals for two minutes.
    // Manual play always uses the audio priority, just above the workers.
    set_priority(!compare_priority);
    auto now=[](){return unsigned(sceKernelGetProcessTimeWide());};
    unsigned last=0,sequence=0;
    bool started=false;
    audio::OutputWindow stats{};
    for(;;){
        const auto start=now();
        const bool hold=report_paused.load(std::memory_order_acquire);
        const auto* block=out.period(hold,source,[](int16_t* dst,int n){
            audio::render_slices(dst,n,render_sound_block);
        });
        if(hold)held_periods.fetch_add(1,std::memory_order_relaxed);
        const auto ready=now();
        const int left=sceAudioOutGetRestSample(audio_port);
        const int rc=sceAudioOutOutput(audio_port,block);
        if(started){
            stats.record(ready-last,ready-start,left);
            if(hold)++stats.paused;
            else stats.inspect(block,out.buffers[out.next]);
        }
        last=ready;
        started=true;
        if(stats.periods&&stats.periods%15==0&&!preview_ready.load(std::memory_order_acquire)){
            preview={stats,sequence+1,priority,rc};
            preview_ready.store(true,std::memory_order_release);
        }
        if(stats.periods==audio::OutputWindow::window||rc<0){
            ++sequence;
            if(!report_ready.load(std::memory_order_acquire)){
                published={stats,sequence,priority,rc,spu_take_stats()};
                report_ready.store(true,std::memory_order_release);
            }
            if(rc<0)return rc;
            stats={};
            if(compare_priority&&sequence<=18&&sequence%6==0)set_priority(sequence!=12);
        }
    }
}
#endif
void decode_block(const u8 *group,int index,Predictor& p,int16_t *samples){
    static constexpr int a[]={0,60,115,98}, b[]={0,0,-52,-55};
    int param=group[4+index], shift=param&15, filter=(param>>4)&3;
    if(shift>12)shift=9;
    for(unsigned i=0;i<28;++i){
        int nibble=(group[16+4*i+index/2]>>(4*(index&1)))&15;
        if(nibble>=8)nibble-=16;
        int value=((nibble*4096)>>shift)+((p.prev*a[filter]+p.older*b[filter]+32)>>6);
        p.older=p.prev;p.prev=std::clamp(value,-32768,32767);samples[i]=int16_t(p.prev);
    }
}
}
#ifdef __vita__
void report_audio_pause(bool pause){
    static unsigned start=0;
    if(pause)start=held_periods.load(std::memory_order_relaxed);
    report_paused.store(pause,std::memory_order_release);
    if(!pause)log_line("Issue audio hold %u periods",held_periods.load(std::memory_order_relaxed)-start);
}
SoundLock::SoundLock(){
    ensure_sound_mutex();
    if(sceKernelTryLockLwMutex(&sound_mutex,1)==0)return;
    const auto wait=[](){
        const int rc=sceKernelLockLwMutex(&sound_mutex,1,nullptr);
        if(rc<0)unavailable("Vita sound lock",rc);
    };
    if(sceKernelGetThreadId()==mixer_thread){wait();return;}
    NFS4_MEASURE_RACE(AudioWait);
    wait();
}
SoundLock::~SoundLock(){sceKernelUnlockLwMutex(&sound_mutex,1);}
void audio_keys(u32 offset,u16 value,u32 pending){keys.write(offset,value,pending);}
std::string audio_history_json(){
    std::string data="[";
    auto add=[&](const AudioReport& r,const audio::VoiceEvents& v){
        const auto& w=r.window;
        if(data.size()>1)data+=",";
        char line[768];
        std::snprintf(line,sizeof(line),
            "{\"sequence\":%u,\"blocks\":%u,\"priority\":%d,\"gap_us\":%u,\"mix_us\":%u,"
            "\"late\":%u,\"over_budget\":%u,\"errors\":%u,\"rc\":%d,\"silent\":%u,\"repeated\":%u,"
            "\"paused\":%u,\"stream_reads\":%u,\"stream_repeated\":%u,\"stream_overruns\":%u,\"stream_wait_frames\":%u,"
            "\"starts\":%u,\"stops\":%u,\"restarts\":%u,\"stop_while_starting\":%u}",
            r.sequence,w.periods,r.priority,w.maxGap,w.maxMix,w.late,w.overruns,w.errors,r.rc,
            w.silent,w.repeated,w.paused,r.stream.reads,r.stream.repeated,r.stream.overruns,r.stream.starvedFrames,
            v.starts,v.stops,v.restarts,v.stopWhileStarting);
        data+=line;
    };
    for(const auto& entry:history)if(entry.report.sequence)add(entry.report,entry.voices);
    if(partial.sequence>history[3].report.sequence)add(partial,keys);
    return data+"]";
}
void audio_output_poll(){
    if(preview_ready.load(std::memory_order_acquire)){
        partial=preview;
        preview_ready.store(false,std::memory_order_release);
    }
    if(!report_ready.load(std::memory_order_acquire))return;
    const auto report=published;
    report_ready.store(false,std::memory_order_release);
    const auto& w=report.window;
    for(int i=0;i<3;++i)history[i]=history[i+1];
    history[3]={report,keys};
    keys={};
    const auto& v=history[3].voices;
    const auto& s=report.stream;
    log_line("SPU stream %u uploads %u early %u queued %u protected %u reads %u repeated %u overruns %u effects %u invalid %u clipped %u",
             report.sequence,s.uploads,s.early,s.queued,s.protectedBlocks,s.reads,s.repeated,s.overruns,s.effects,s.invalid,s.clipped);
    if(s.starts||s.stalls)
        log_line("Music ring %u starts %u prefilled pairs %u stalls %u slot %u loaded %x saved %x",
                 report.sequence,s.starts,s.primed,s.stalls,s.lastSlot,s.lastLoaded,s.lastSaved);
    if(s.starvedFrames||w.paused)
        log_line("Music hold %u stalled frames %u modal periods %u",report.sequence,s.starvedFrames,w.paused);
    log_line("Audio mix %u silent %u repeated %u starts %u stops %u restarts %u stopWhileStarting %u",
             report.sequence,w.silent,w.repeated,v.starts,v.stops,v.restarts,v.stopWhileStarting);
    log_line("Audio period %u priority %d blocks %u us %u maxGap %u maxMix %u late %u overruns %u empty %u errors %u rc %d",
             report.sequence,report.priority,w.periods,w.elapsed,w.maxGap,w.maxMix,
             w.late,w.overruns,w.empty,w.errors,report.rc);
}
void start_audio_output(){
    if(audio_port>=0)return;
    ensure_sound_mutex();
    extern bool audio_comparison_enabled();
    compare_priority=audio_comparison_enabled();
    audio_port=sceAudioOutOpenPort(SCE_AUDIO_OUT_PORT_TYPE_MAIN,audio::Output::frames,audio::Output::rate,SCE_AUDIO_OUT_MODE_STEREO);
    if(audio_port<0)unavailable("Vita audio output",audio_port);
    int thread=sceKernelCreateThread("NFS4 audio mixer",output,0x10000100,0x10000,0,SCE_KERNEL_CPU_MASK_USER_ALL,nullptr);
    mixer_thread=thread;
    if(thread<0||sceKernelStartThread(thread,0,nullptr)<0)unavailable("Vita audio thread");
}
#elif defined(__SWITCH__)
namespace {
// audout owns each page until it returns that exact descriptor. Output's
// resampler has two scratch buffers, so copy each period to a separate page.
constexpr unsigned page_bytes=0x1000,periods=4;
constexpr unsigned samples_bytes=audio::Output::frames*sizeof(audio::Output::Stereo);
static_assert(samples_bytes<=page_bytes);
alignas(page_bytes) u8 pcm[periods][page_bytes]{};
AudioOutBuffer buffers[periods]{};
Mutex sound_mutex{};
Thread mixer{};
std::atomic<bool> stopping{false};
std::atomic<Result> output_failure{0};
std::atomic<unsigned> output_periods{0};
std::atomic<unsigned> longest_gap_us{0};
bool running=false,disabled=false;

void switch_mixer(void*){
    audio::Output out{};
    int16_t source[audio::Output::input*2];
    unsigned primed=0;
    u64 last=0;
    while(!stopping.load(std::memory_order_acquire)){
        AudioOutBuffer* dst=nullptr;
        if(primed<periods){
            dst=&buffers[primed++];
        }else{
            u32 count=0;
            // A single wake can cover several returned descriptors. Drain
            // them before sleeping again, including after a suspend.
            Result rc=audoutGetReleasedAudioOutBuffer(&dst,&count);
            if(R_SUCCEEDED(rc)&&!count)
                rc=audoutWaitPlayFinish(&dst,&count,20000000ULL);
            if(rc==KERNELRESULT(TimedOut))continue;
            if(R_FAILED(rc)){output_failure.store(rc);return;}
            if(!count||!dst)continue;
        }
        if(stopping.load(std::memory_order_acquire))break;
        const auto* block=out.period(false,source,[](int16_t* data,int frames){
            audio::render_slices(data,frames,render_sound_block);
        });
        std::memcpy(dst->buffer,block,samples_bytes);
        armDCacheFlush(dst->buffer,samples_bytes);
        Result rc=audoutAppendAudioOutBuffer(dst);
        if(R_FAILED(rc)){output_failure.store(rc);return;}
        const u64 now=armGetSystemTick();
        if(last){
            unsigned gap=unsigned(armTicksToNs(now-last)/1000);
            auto peak=longest_gap_us.load(std::memory_order_relaxed);
            while(peak<gap&&!longest_gap_us.compare_exchange_weak(peak,gap,std::memory_order_relaxed)){}
        }
        last=now;
        output_periods.fetch_add(1,std::memory_order_relaxed);
    }
}
}
SoundLock::SoundLock(){mutexLock(&sound_mutex);}
SoundLock::~SoundLock(){mutexUnlock(&sound_mutex);}
unsigned switch_periods(){return output_periods.load(std::memory_order_relaxed);}

// Run all logging on the game thread. Distinguish an output deadline
// miss from a late music sector inside an otherwise healthy audio stream.
void switch_audio_report(Memory& m){
    static unsigned previous=0,last_tick=0;
    const auto now=switch_periods();
    if(now-previous<500)return;
    const auto stats=spu_take_stats();
    const unsigned tick=m.ReadU32(0x8013ef8c);
    log_line("Audio %u periods max gap %u us, music uploads %u reads %u stalls %u starved %u repeated %u overruns %u",
             now-previous,longest_gap_us.exchange(0),stats.uploads,stats.reads,stats.stalls,
             stats.starvedFrames,stats.repeated,stats.overruns);
    if(Display_RaceActive)
        log_line("Music ticks %u cursor reads %u starts %u queued %u",tick-last_tick,
                 stats.cursorReads,stats.starts,stats.queued);
    last_tick=tick;
    previous=now;
}

void stop_audio_output(){
    disabled=true;
    if(!running)return;
    stopping.store(true,std::memory_order_release);
    threadWaitForExit(&mixer);
    threadClose(&mixer);
    audoutStopAudioOut();
    audoutExit();
    running=false;
}

bool start_audio_output(){
    // Only the game thread starts and tears down audout. On failure spu_step
    // keeps advancing the emulated SPU and its IRQs on the silent host clock.
    if(disabled)return false;
    auto fail=[](const char* stage,Result rc){
        disabled=true;
        log_line("Switch audio %s failed (%08x), continuing silently",stage,unsigned(rc));
        return false;
    };
    if(running){
        const Result rc=output_failure.load(std::memory_order_acquire);
        if(R_SUCCEEDED(rc))return true;
        stop_audio_output();
        return fail("playback",rc);
    }
    Result rc=audoutInitialize();
    if(R_FAILED(rc))return fail("initialization",rc);
    const auto channels=audoutGetChannelCount();
    if(audoutGetSampleRate()!=audio::Output::rate||audoutGetPcmFormat()!=PcmFormat_Int16||
       (channels!=2&&channels!=(2u<<16))){
        audoutExit();
        return fail("format",channels);
    }
    for(unsigned i=0;i<periods;++i)
        buffers[i]={nullptr,pcm[i],page_bytes,samples_bytes,0};
    rc=audoutStartAudioOut();
    if(R_FAILED(rc)){audoutExit();return fail("start",rc);}
    // The high-priority 10 ms mixer can preempt the render thread while
    // EGL is handing a buffer to the compositor. Prefer another permitted
    // application core. A restricted applet must still be able to play audio.
    u64 allowed=0;
    const int game_core=svcGetCurrentProcessorNumber();
    int audio_core=-2;
    if(R_SUCCEEDED(svcGetInfo(&allowed,InfoType_CoreMask,CUR_PROCESS_HANDLE,0))){
        for(int i=2;i>=0;--i)if(i!=game_core&&(allowed&(1ULL<<i))){
            audio_core=i;
            break;
        }
    }
    rc=threadCreate(&mixer,switch_mixer,nullptr,nullptr,0x10000,0x25,audio_core);
    if(R_FAILED(rc)&&audio_core!=-2){
        audio_core=-2;
        rc=threadCreate(&mixer,switch_mixer,nullptr,nullptr,0x10000,0x25,audio_core);
    }
    log_line("Switch game core %d, audio core %d, process mask %llx",
             game_core,audio_core,static_cast<unsigned long long>(allowed));
    if(R_SUCCEEDED(rc)){
        rc=threadStart(&mixer);
        if(R_FAILED(rc))threadClose(&mixer);
    }
    if(R_FAILED(rc)){
        audoutStopAudioOut();
        audoutExit();
        return fail("worker",rc);
    }
    running=true;
    log_line("Switch audout 48000 Hz stereo, %u periods of %d frames",periods,audio::Output::frames);
    return true;
}
#endif
void xa_reset() {
    GameSoundLock lock;
    left={};right={};last={};phase=0;xa_consumed=xa_written=0;
}
void xa_sector(const u8 *raw,bool muted){
    const bool stereo=(raw[19]&1)!=0;
    const unsigned rate=raw[19]&4 ? 18900:37800;
    if(raw[19]&0x30)unavailable("unsupported XA sample encoding",raw[19]);
    GameSoundLock lock;
    for(int g=0;g<18;++g){
        const u8 *group=raw+24+g*128;
        for(int i=0;i<8;i+=stereo?2:1){
            int16_t l[28],r[28];
            decode_block(group,i,left,l);
            if(stereo)decode_block(group,i+1,right,r);
            for(int j=0;j<28;++j){
                Stereo cur{l[j],stereo?r[j]:l[j]};
                while(phase<44100){
                    auto mix=[&](int16_t a,int16_t b){return audio::interpolate(a,b,phase);};
                    if(xa_written-xa_consumed==xa_pcm.size())++xa_consumed;
                    xa_pcm[xa_written++%xa_pcm.size()]=muted?Stereo{}:Stereo{mix(last.left,cur.left),mix(last.right,cur.right)};
                    phase+=rate;
                }
                phase-=44100;last=cur;
            }
        }
    }
}
int xa_take(int16_t *l,int16_t *r,int count){
    count=std::min(unsigned(count),xa_written-xa_consumed);
    for(int i=0;i<count;++i){auto p=xa_pcm[xa_consumed++%xa_pcm.size()];l[i]=p.left;r[i]=p.right;}
    return count;
}
#ifndef __vita__
void sound_submit(const int16_t *pcm,int count){
    static FILE *trace=[](){auto p=std::getenv("NFS4_TRACE_AUDIO");return p?std::fopen(p,"wb"):nullptr;}();
    if(trace)std::fwrite(pcm,sizeof(int16_t)*2,count,trace);
}
#endif
}
