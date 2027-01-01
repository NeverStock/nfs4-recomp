#pragma once
// The main thread owns the directory of immutable blocks. Only the worker
// touches the contents between publication of a request and its completion.
#include <atomic>
#include <cstdio>
#include <cstring>
#include <string>
#ifdef __vita__
#include <psp2/kernel/threadmgr.h>
#include <psp2/io/fcntl.h>
#else
#include <condition_variable>
#include <mutex>
#include <thread>
#endif

namespace nfs4vita {
// Effect banks are loaded again when the results view initializes. Keep
// their immutable sectors apart from the rolling music buffer. A caller
// consumes the returned bytes before requesting another sector.
struct BankCache {
    static constexpr unsigned slots=96,bytes=2352;
    unsigned keys[slots],used=0,next=0,last=0;
    unsigned char sectors[slots][bytes];

    template<class Read>
    const unsigned char* fetch(unsigned lba,Read read,unsigned& fills){
        if(used&&keys[last]==lba)return sectors[last];
        for(unsigned i=0;i<used;++i)if(keys[i]==lba){
            last=i;
            return sectors[i];
        }
        unsigned char data[bytes];
        if(!read(lba,data))return nullptr;
        ++fills;
        last=next;
        if(used<slots)++used;
        next=(next+1)%slots;
        keys[last]=lba;
        std::memcpy(sectors[last],data,bytes);
        return sectors[last];
    }
};

template<unsigned Sectors,unsigned SectorBytes,unsigned Slots=8>
struct DiscCache {
    static constexpr unsigned slots=Slots, parts=1024;
    static_assert(parts%Sectors==0 && !(Sectors&(Sectors-1)));
    enum State:unsigned { Empty,Requested,Reading,Ready };
    struct Entry {
        std::atomic<unsigned> state{Empty};
        unsigned first=0,length=0;
        unsigned char data[Sectors*SectorBytes];
    };
    Entry items[slots];
    unsigned cursor=0;
    std::atomic<bool> stopping{false};
    std::string path;
    bool split=false;
    unsigned accepted=0,served=0,missed=0;
#ifdef __vita__
    SceUID ready=-1,thread=-1;
    static int run(SceSize,void* data){
        auto& self=**static_cast<DiscCache**>(data);
        while(sceKernelWaitSema(self.ready,1,nullptr)>=0){
            if(self.stopping.load(std::memory_order_acquire))break;
            self.read_one();
        }
        return 0;
    }
    bool signal(){return sceKernelSignalSema(ready,1)>=0;}
#else
    std::mutex lock;
    std::condition_variable wake;
    unsigned pending=0;
    std::thread thread;
    bool signal(){
        {std::lock_guard<std::mutex> guard(lock);++pending;}
        wake.notify_one();
        return true;
    }
#endif
    bool start(const std::string& file,bool multipart){
        path=file;split=multipart;
#ifdef __vita__
        ready=sceKernelCreateSema("NFS4 read ahead",0,0,slots+1,nullptr);
        if(ready<0)return false;
        thread=sceKernelCreateThread("NFS4 read ahead",run,0x10000100,0x8000,0,SCE_KERNEL_CPU_MASK_USER_ALL,nullptr);
        if(thread<0)return false;
        auto* arg=this;
        if(sceKernelStartThread(thread,sizeof(arg),&arg)<0){
            sceKernelDeleteThread(thread);thread=-1;return false;
        }
#else
        thread=std::thread([this]{
            for(;;){
                std::unique_lock<std::mutex> guard(lock);
                wake.wait(guard,[this]{return pending!=0;});
                if(stopping.load(std::memory_order_acquire))return;
                --pending;guard.unlock();
                read_one();
            }
        });
#endif
        return true;
    }
    ~DiscCache(){
        stopping.store(true,std::memory_order_release);
#ifdef __vita__
        if(thread>=0){
            signal();sceKernelWaitThreadEnd(thread,nullptr,nullptr);sceKernelDeleteThread(thread);
        }
        if(ready>=0)sceKernelDeleteSema(ready);
#else
        if(thread.joinable()){signal();thread.join();}
#endif
        close_input();
    }
    // Only the directory owner changes first. A worker publishes Ready
    // (or Empty on failure) without exposing partially read data.
    bool in_flight(unsigned lba)const{
        for(const auto& slot:items){
            if(lba-slot.first>=Sectors)continue;
            const auto state=slot.state.load(std::memory_order_acquire);
            if(state==Requested||state==Reading)return true;
        }
        return false;
    }
    bool get(unsigned lba,unsigned offset,unsigned count,unsigned char* output){
        for(auto& slot:items){
            if(lba-slot.first>=Sectors || slot.state.load(std::memory_order_acquire)!=Ready)continue;
            if(lba-slot.first>=slot.length)return false;
            std::memcpy(output,slot.data+(lba-slot.first)*SectorBytes+offset,count);
            ++served;return true;
        }
        return false;
    }
    // A seek can land on the oldest ready block. Keep the entire playback
    // window resident while filling its holes, even if the cursor wraps.
    void hint_stream(unsigned lba){
        if(lba>0x7fffffffu/SectorBytes)return;
        const auto first=lba&~(Sectors-1);
        const unsigned count=lba-first>=Sectors/2?3:2;
        for(unsigned i=0;i<count;++i)
            request(first+i*Sectors,first,count*Sectors);
    }
    void request(unsigned first,unsigned keep=0,unsigned span=0){
        if(first%Sectors||first>0x7fffffffu/SectorBytes)return;
        for(auto& slot:items)if(slot.first==first&&slot.state.load(std::memory_order_acquire)!=Empty)return;
        for(unsigned i=0;i<slots;++i){
            auto& slot=items[(cursor+i)%slots];
            const auto state=slot.state.load(std::memory_order_acquire);
            if(state!=Ready&&state!=Empty)continue;
            if(state==Ready&&slot.first-keep<span)continue;
            slot.first=first;
            cursor=(cursor+i+1)%slots;
            slot.state.store(Requested,std::memory_order_release);
            if(signal())++accepted;
            else {
                unsigned expected=Requested;
                slot.state.compare_exchange_strong(expected,Empty);
            }
            return;
        }
    }
private:
#ifdef __vita__
    SceUID input=-1;
    void close_input(){if(input>=0)sceIoClose(input);input=-1;}
#else
    std::FILE* input=nullptr;
    void close_input(){if(input)std::fclose(input);input=nullptr;}
#endif
    int current_part=-1;
    unsigned next=0;
    void read_one(){
        for(unsigned i=0;i<slots;++i){
            auto& slot=items[(next+i)%slots];
            unsigned expected=Requested;
            if(!slot.state.compare_exchange_strong(expected,Reading,std::memory_order_acquire))continue;
            next=(next+i+1)%slots;
            const auto first=slot.first;
            const int part=split?int(first/parts):0;
            if(part!=current_part){
                close_input();
                char suffix[20]{};
                if(split)std::snprintf(suffix,sizeof(suffix),".%03d",part);
#ifdef __vita__
                input=sceIoOpen((path+suffix).c_str(),SCE_O_RDONLY,0);
                if(input>=0)current_part=part;
                else current_part=-1;
#else
                input=std::fopen((path+suffix).c_str(),"rb");
                current_part=input?part:-1;
#endif
            }
            const auto offset=(split?first%parts:first)*SectorBytes;
#ifdef __vita__
            const int bytes=input<0?0:sceIoPread(input,slot.data,sizeof(slot.data),offset);
            slot.length=bytes>0?unsigned(bytes)/SectorBytes:0;
#else
            slot.length=input && !std::fseek(input,long(offset),SEEK_SET)
                ?unsigned(std::fread(slot.data,SectorBytes,Sectors,input)):0;
#endif
            slot.state.store(slot.length?Ready:Empty,std::memory_order_release);
            return;
        }
    }
};
}

