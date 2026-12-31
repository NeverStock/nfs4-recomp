#include <switch.h>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <sys/stat.h>
#include "controls.hpp"
#include "lan.hpp"
#include "sound.hpp"
#include "heap.hpp"
#include "../shared/update/menu.hpp"

namespace nfs4_update_ui {
void prepare(const char* self,bool home);
void start();
void shutdown();
unsigned query(int action,char* version);
}

namespace nfs4vita { void log_line(const char*,...); }
#include "../shared/graphics/display_options.inc"

namespace nfs4vita {
#ifdef NFS4_SWITCH_FINI_ARRAY
extern "C" void __libc_fini_array();
#endif
extern "C" void* __real_envGetHeapOverrideAddr();
extern "C" u64 __real_envGetHeapOverrideSize();
namespace {
heap::Layout initial_heap;
bool heap_checked=false;
heap::Layout check_pages(heap::Span span){
    return heap::select(span,[](heap::Address pos,heap::Address& next,
                                unsigned& attr,unsigned& perm,bool& usable){
        MemoryInfo info{};
        u32 page=0;
        if(R_FAILED(svcQueryMemory(&info,&page,pos))||info.addr>pos)return false;
        next=info.addr+info.size;
        attr=info.attr;
        perm=info.perm;
        usable=perm==Perm_Rw && attr==0 && !info.device_refcount && !info.ipc_refcount;
        return true;
    });
}
heap::Span applet_heap(){
    if(!heap_checked){
        auto start=reinterpret_cast<uintptr_t>(__real_envGetHeapOverrideAddr());
        initial_heap=check_pages({start,__real_envGetHeapOverrideSize()});
        heap_checked=true;
        // An empty range has no writable storage even for the runtime.
        if(!initial_heap.usable.bytes)envGetExitFuncPtr()(1);
    }
    return initial_heap.usable;
}
}
// Only the loader-supplied heap uses these two getters. Leave the ordinary
// libnx heap setup, newlib locking and its allocation limit intact.
extern "C" void* __wrap_envGetHeapOverrideAddr(){
    return reinterpret_cast<void*>(applet_heap().begin);
}
extern "C" u64 __wrap_envGetHeapOverrideSize(){
    return applet_heap().bytes;
}

// A HOME overlay or resume can put seconds of inactive time between swaps.
// Discard that interval without altering the simulation or audio clock.
static unsigned display_epoch=0;
unsigned switch_display_epoch(){return display_epoch;}

namespace {
// Horizon denies the bridge a reader while another process holds a writer.
// Only the serialized writer opens the SD handle, once per batch.
size_t write_log(const char* data,size_t size){
    static bool published=false;
    auto* file=std::fopen("sdmc:/switch/nfs4hs/startup.log",published?"ab":"wb");
    if(!file)return 0; // A bridge read can briefly overlap the next checkpoint.
    published=true;
    std::setvbuf(file,nullptr,_IONBF,0);
    const size_t written=std::fwrite(data,1,size,file);
    std::fclose(file);
    return written;
}
#include "log_writer.inc"
}
void switch_log_flush(){
    // Wait for any active batch. On a short write, retry only the suffix.
    if(!publish_log())publish_log();
}
void switch_log_line(const char* line){
    append_log(line);
}
static void report_heap(const char* phase,const heap::Layout& state){
    char line[200];
    std::snprintf(line,sizeof(line),
        "Heap %s usable %llu KiB, excluded %llu KiB in %u ranges, first +%llu KiB size %llu KiB attr %x perm %x incomplete %d",
        phase,(unsigned long long)(state.usable.bytes>>10),(unsigned long long)(state.skipped>>10),
        state.holes,(unsigned long long)(state.first_offset>>10),(unsigned long long)(state.first_size>>10),
        state.first_attr,state.first_perm,int(state.incomplete));
    switch_log_line(line);
}
static bool sockets_ready=false;
static Mutex socket_lock{};
extern "C" u32 __nx_applet_exit_mode;
static bool nfs_home_shortcut(){
    // Sphaira's dedicated shortcut for /switch/nfs4hs/nfs4.nro.
    // Do not take over exit from hbmenu or a title override.
    constexpr u64 nfs_program_id=0x056F4AA9E2F69000ULL;
    u64 id=0;
    return appletGetAppletType()==AppletType_Application
        && R_SUCCEEDED(svcGetInfo(&id,InfoType_ProgramId,CUR_PROCESS_HANDLE,0))
        && id==nfs_program_id;
}
void switch_close_list_worker();
void switch_report_frames();
bool switch_register_workers(){
    // Reserve the slot before lazy renderer statics can exhaust newlib's
    // exit table. The disc reader must outlive both game workers.
    if(std::atexit([]{
        switch_report_frames();
        stop_audio_output();
        switch_close_list_worker();
        nfs4_update_ui::shutdown();
        if(sockets_ready){
            // Notify the other drivers while libnx can still send Leave.
            nfs4lan::shutdown();
            socketExit();
            sockets_ready=false;
        }
    })!=0)return false;
    nfs4_update_ui::start();
    nfs4_set_update_provider(&nfs4_update_ui::query);
    return true;
}
void switch_log(const char* self){
#ifdef NFS4_SWITCH_FINI_ARRAY
    // With newlib's full __call_exitprocs, exit() only walks registered
    // handlers. Run the global destructors last, after workers, EGL, Disc
    // and the log writer. Function-local statics retain their own ordering.
    if(std::atexit(__libc_fini_array)!=0){
        switch_log_line("Stopped at Switch global cleanup registration");
        switch_log_flush();
        std::exit(3);
    }
#endif
    // The forwarder can fail reopening the application proxy after libnx
    // teardown (2001-0132). Let libnx exit with the existing session.
    const bool home=nfs_home_shortcut();
    if(home)__nx_applet_exit_mode=1;
    static AppletHookCookie hook;
    appletHook(&hook,[](AppletHookType event,void*){
        if(event==AppletHookType_OnFocusState||event==AppletHookType_OnResume){
            set_rumble({});
            ++display_epoch;
        }
    },nullptr);
    mkdir("sdmc:/switch",0777);
    mkdir("sdmc:/switch/nfs4hs",0777);
    nfs4::graphics::load_graphics("sdmc:/switch/nfs4hs/graphics.cfg");
    // Registered before Disc, audio and EGL. Unmap the logger's stack
    // before measuring the applet heap, then publish the exit record.
    can_start_writer=std::atexit([]{
        set_rumble({});
        appletUnhook(&hook);
        stop_log_writer();
        if(heap_checked)report_heap("exit",check_pages(initial_heap.usable));
        switch_log_flush();
    })==0;
    pending.reserve(log_batch+256);
    outgoing.reserve(log_batch+256);
    u64 total=0;
    svcGetInfo(&total,InfoType_TotalMemorySize,CUR_PROCESS_HANDLE,0);
    char header[96];
    std::snprintf(header,sizeof(header),"Applet type %d, process memory %u MiB%s",
                  int(appletGetAppletType()),unsigned(total>>20),home?", HOME exit":"");
    switch_log_line(header);
    if(heap_checked)report_heap("launch",initial_heap);
    nfs4_update_ui::prepare(self,home);
    switch_log_flush();
}

void switch_disc_error(const char* reason){
    consoleInit(nullptr);
    std::printf("\n  Need for Speed 4: High Stakes\n\n"
                "  %s\n"
                "  Copy your original US BIN (SLUS-00826, 733,165,440 bytes) to\n"
                "  sdmc:/switch/nfs4hs/disc.bin\n\n"
                "  Press A or Plus to return.\n",reason);
    padConfigureInput(1,HidNpadStyleSet_NpadFullCtrl);
    PadState pad{};
    padInitializeDefault(&pad);
    padUpdate(&pad);
    while(appletMainLoop()){
        padUpdate(&pad);
        if(padGetButtonsDown(&pad)&(HidNpadButton_A|HidNpadButton_Plus))break;
        consoleUpdate(nullptr);
    }
    consoleExit(nullptr);
}

static const auto ticks_per_field=armGetSystemTickFreq()/60;
static const auto origin=armGetSystemTick();
u32 switch_fields(){
    return u32((armGetSystemTick()-origin)/ticks_per_field);
}
static bool gpu_lost=false;
void switch_transition(const char* stage){
    char line[80];
    std::snprintf(line,sizeof(line),"Transition %s field %u",stage,switch_fields());
    switch_log_line(line);
}
void switch_audio_yield(){
    svcSleepThread(150000);
    extern unsigned poll_countdown;
    poll_countdown=1;
}
void switch_checkpoint(const char* fmt,...){
    va_list args,copy;
    va_start(args,fmt);
    va_copy(copy,args);
    const int length=std::vsnprintf(nullptr,0,fmt,copy);
    va_end(copy);
    mutexLock(&log_lock);
    if(length>=0){
        char prefix[24];
        std::snprintf(prefix,sizeof(prefix),"[%u] ",switch_fields());
        pending.append(prefix);
        const size_t start=pending.size();
        pending.resize(start+length+1);
        std::vsnprintf(pending.data()+start,length+1,fmt,args);
        pending.back()='\n';
    }
    va_end(args);
    const bool background=!gpu_lost&&request_log_locked(true);
    mutexUnlock(&log_lock);
    if(!background)switch_log_flush();
}
void switch_wait(){
    const auto elapsed=(armGetSystemTick()-origin)%ticks_per_field;
    svcSleepThread(armTicksToNs(ticks_per_field-elapsed));
}
void switch_poll();
void switch_wait_until(u32 target){
    switch_poll();
    const auto now=armGetSystemTick()-origin;
    // A poll can cross the original field boundary. Reuse the deadline
    // even then, and service interrupts once per field for multi-field waits.
    if(int32_t(target-u32(now/ticks_per_field))>0)
        svcSleepThread(armTicksToNs(ticks_per_field-now%ticks_per_field));
}
void switch_idle_until(u32 target){
    const auto start=armGetSystemTick()-origin;
    if(int32_t(target-u32(start/ticks_per_field))<=0)return;
    // Keep CD, sound and timer polling live. Leave the final quarter
    // millisecond for scheduler latency and the next input interrupt.
    const auto left=armTicksToNs(ticks_per_field-start%ticks_per_field);
    if(left<=250000)return;
    svcSleepThread(left>450000?200000:left-250000);
    void switch_add_wait(double);
    switch_add_wait(armTicksToNs(armGetSystemTick()-origin-start)*1e-6);
}
bool switch_gpu_lost(){return gpu_lost;}

// libdrm_nouveau 1.0.1 spins in pushbuf_dump on a rejected submission.
// Do not retry it, or try to flush the lost context during normal cleanup.
extern "C" Result __real_nvGpuChannelKickoff(NvGpuChannel*);
[[noreturn]] static void retire_failed_applet(){
    // std::_Exit skips the normal shutdown hook.
    stop_log_writer();
    switch_log_flush();
    // Ask libnx to notify the applet manager before termination. A raw
    // process exit is treated as an abnormal applet death by HOME. The
    // normal loader return would instead reuse the lost graphics channel.
    __nx_applet_exit_mode=1;
    std::_Exit(0);
}
extern "C" Result __wrap_nvGpuChannelKickoff(NvGpuChannel* channel){
    const Result rc=__real_nvGpuChannelKickoff(channel);
    if(R_SUCCEEDED(rc))return rc;
    if(gpu_lost)retire_failed_applet();
    gpu_lost=true;
    NvError error{};
    const Result info=nvGpuChannelGetErrorInfo(channel,&error);
    NvNotification event{};
    if(R_SUCCEEDED(eventWait(&channel->error_event,0)))
        nvGpuChannelGetErrorNotification(channel,&event);
    switch_checkpoint("GPU submission failed %08x, query %08x type %u notification %u, queued %u, info %08x %08x %08x %08x %08x",
                      unsigned(rc),unsigned(info),error.type,event.info32,channel->num_entries,
                      error.info[0],error.info[1],error.info[2],error.info[3],error.info[4]);
    retire_failed_applet();
}
void switch_poll(){
    static u32 last=~0u;
    const auto now=switch_fields();
    if(last==now)return;
    last=now;
    if(!appletMainLoop()||switch_exit_requested()){
        stop_audio_output();
        std::exit(0);
    }
}
bool switch_socket_init(){
    // LAN and the asynchronous updater share the process-wide BSD service.
    // Only the process shutdown callback releases it, after joining the worker.
    mutexLock(&socket_lock);
    if(!sockets_ready){
        const Result rc=socketInitializeDefault();
        sockets_ready=R_SUCCEEDED(rc);
        char message[80];
        std::snprintf(message,sizeof(message),"LAN socket initialization failed %08x",unsigned(rc));
        switch_log_line(sockets_ready?"LAN sockets ready":message);
    }
    const bool ready=sockets_ready;
    mutexUnlock(&socket_lock);
    return ready;
}
bool switch_cancel_lan(){
    switch_poll();
    poll_switch_pad(false);
    constexpr unsigned cancel=(1u<<0)|(1u<<6); // Select + Down
    return !(pad_sample(0).buttons&cancel);
}
}
