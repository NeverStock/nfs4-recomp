#include "devices.hpp"
#include "platform.hpp"
#include "raster.hpp"
#include "sound.hpp"
#include "sound_transfer.hpp"
#include <cstring>
#include <chrono>
#include <algorithm>
namespace nfs4vita {
void gpu_boot_command(u32,u32*);
void gpu_boot_reset();
void gpu_display_control(unsigned op,u32 bits);
u32 gpu_read_data(u32 previous);
u32 mdec_read(bool);
void mdec_write(bool,u32);
u32 irq_status=0,irq_mask=0x7ff;
namespace {
struct Timer { double base=0; u16 mode=0,target=0; int64_t counted=0,owed=0; };
Timer timers[3];
double seconds(){
    using namespace std::chrono;
    static auto start=steady_clock::now();
    return duration<double>(steady_clock::now()-start).count();
}
double rate(unsigned t){
    if(t==0 && (timers[t].mode&0x100))return 5322240;
    if(t==1 && (timers[t].mode&0x100))return 15780;
    if(t==2 && (timers[t].mode&0x200))return 4233600;
    return 33868800;
}
unsigned period(const Timer& t){return (t.mode&8)&&t.target?unsigned(t.target)+1:65536;}
}
bool poll_timers(){
    const double now=seconds();
    bool pending=false;
    for(unsigned i=0;i<3;++i){
        Timer& t=timers[i];
        if(!(t.mode&0x30))continue;
        const double hz=rate(i)/period(t);
        const auto laps=int64_t((now-t.base)*hz);
        if(laps>t.counted){
            if(t.mode&0x40)t.owed=std::min(t.owed+laps-t.counted,std::max(int64_t(1),int64_t(hz)));
            else if(!t.counted)t.owed=1;
            t.counted=laps;
        }
        const u32 bit=1u<<(4+i);
        if(t.owed && !(irq_status&bit)){irq_status|=bit;--t.owed;}
        pending|=t.owed>0 && (irq_mask&bit)!=0;
    }
    return pending;
}
void Devices::update_dicr(){
    bool active=(dicr&0x8000) || ((dicr&0x800000) && ((dicr>>24)&(dicr>>16)&127));
    dicr=(dicr&0x7fffffff)|(u32(active)<<31);
}
void Devices::transfer(unsigned channel,u32 address,u32 size,u32 control){
    if(!ram)unavailable("DMA bus");
    u32 words=(size&65535)*std::max(1u,size>>16);
    if(!words)words=65536;
    if(channel==0 || channel==1){
        for(u32 i=0;i<words;++i){
            if(channel==0)mdec_write(false,ram->ReadU32(address+i*4));
            else ram->WriteU32(address+i*4,mdec_read(false));
        }
    }else if(channel==4){
        spu_step();GameSoundLock lock;
        auto sound_ram=spu_ram();
        spu_touched(sound_cursor,words*4,(control&1)!=0);
        // Wrapped host RAM, bus registers and overlay writes keep their
        // scalar bus behaviour. Neither route skips the completion IRQ.
        if(!audio::copy_dma(*ram,address,words,sound_ram,sound_cursor,(control&1)!=0)){
            for(u32 i=0;i<words;++i){
                if(control&1){
                    u32 v=ram->ReadU32(address+4*i);
                    for(int j=0;j<4;++j)sound_ram[sound_cursor++&0x7ffff]=v>>(8*j);
                }else{
                    u32 v=0;
                    for(int j=0;j<4;++j)v|=u32(sound_ram[sound_cursor++&0x7ffff])<<(8*j);
                    ram->WriteU32(address+4*i,v);
                }
            }
        }
    }else if(channel==2){
        if(((control>>9)&3)==2){
            RaceWorkScope measure(RaceWork::CommandList);
            submit_gpu_ordering_table(*ram,address,false);
        }else if(control&1){
            const auto* bytes=words<=UINT32_MAX/4?ram->mapped_span(address,4*words,false):nullptr;
            for(u32 i=0;i<words;){
                const unsigned copied=bytes?upload_vram_words(bytes+4*i,words-i):0;
                if(copied){i+=copied;continue;}
                write(0x1f801810,4,ram->ReadU32(address+4*i));++i;
            }
        }else for(u32 i=0;i<words;++i)ram->WriteU32(address+4*i,read(0x1f801810,4));
    }else if(channel==6){
        u32 count=size&65535;if(!count)return;
        for(u32 i=1;i<count;++i){ram->WriteU32(address,(address-4)&0xffffff);address-=4;}
        ram->WriteU32(address,0xffffff);
    }else unavailable("DMA channel",channel);
    if((dicr&0x800000)&&(dicr&(1u<<(16+channel)))){
        dicr|=1u<<(24+channel);update_dicr();irq_status|=8;
    }
}
u32 Devices::read(u32 p,unsigned bytes){
    if(p==0x1f801820||p==0x1f801824)return mdec_read(p==0x1f801824);
    if(p>=0x1f801100 && p<0x1f801130){
        const unsigned i=(p-0x1f801100)/16;const auto& timer=timers[i];
        if((p&15)==0)return uint64_t((seconds()-timer.base)*rate(i))%period(timer);
        return (p&15)==4?timer.mode:(p&15)==8?timer.target:0;
    }
    if(p==0x1f801070)return irq_status;
    if(p==0x1f801074)return irq_mask;
    if(p==0x1f8010f4)return dicr;
    if(p==0x1f801814){gpustat^=0x80000000u;return gpustat;}
    if(p==0x1f801810)return gpu_read_data(gpuinfo);
    if(p>=0x1f801c00 && p+bytes<=0x1f801e80 && !(p&1) && bytes>=2){
        if(bytes==4)return read(p,2)|(read(p+2,2)<<16);
        return spu_read(p);
    }
    if(p>=0x1f801000 && p+bytes<=0x1f801100){
        u32 value=0;std::memcpy(&value,registers+(p-0x1f801000),bytes);return value;
    }
    unavailable("peripheral read",p);
}
void Devices::write(u32 p,unsigned bytes,u32 value){
    if(p==0x1f801820||p==0x1f801824){mdec_write(p==0x1f801824,value);return;}
    if(p>=0x1f801100 && p<0x1f801130){
        auto& timer=timers[(p-0x1f801100)/16];
        if((p&15)==0 || (p&15)==4)timer.base=seconds();
        if((p&15)==4)timer.mode=value;
        if((p&15)==8)timer.target=value;
        timer.counted=timer.owed=0;return;
    }
    if(p==0x1f801070){irq_status&=value&0x7ff;return;}
    if(p==0x1f801074){irq_mask=value&0x7ff;return;}
    if(p==0x1f8010f4){dicr=(value&0xffffff)|(dicr&~value&0x7f000000);update_dicr();return;}
    if(p==0x1f801814){
        const u32 op=value>>24, bits=value&0xffffff;
        switch(op){
            case 0: gpustat=0x1c802400;gpuinfo=0;std::fill_n(gpu_draw_env,7,0);gpu_draw_env[4]=0x7ffff;gpu_boot_reset();return;
            case 1: gpu_boot_reset();return;
            case 2: return;
            case 3: gpustat=(gpustat&~(1u<<23))|((bits&1)<<23);return;
            case 4: gpustat=(gpustat&~0x62000000u)|((bits&3)<<29)|((bits&3)==1?0x02000000u:0);return;
            case 5:case 6:case 7:case 8:
                gpu_display_control(op,bits);
                if(op==8)gpustat=(gpustat&~0x7f0000u)|((bits&0x3f)<<17)|((bits&0x40)<<10);
                if(op==5&&Display_RaceActive)present_boot_image();
                return;
            case 0x10: gpuinfo=(bits&255)>=3 && (bits&255)<=5?gpu_draw_env[bits&255]:0;return;
        }
        unavailable("GPU GP1",value);
    }
    if(p==0x1f801810){gpu_boot_command(value,gpu_draw_env);return;}
    if(p>=0x1f801c00 && p+bytes<=0x1f801e80 && !(p&1) && bytes>=2){
        if(bytes==4){write(p,2,value&65535);write(p+2,2,value>>16);return;}
        if(p==0x1f801da6)sound_cursor=u32(u16(value))<<3;
        if(p==0x1f801da8){
            spu_step();GameSoundLock lock;auto sound_ram=spu_ram();spu_touched(sound_cursor,2,true);
            sound_ram[sound_cursor++&0x7ffff]=value;
            sound_ram[sound_cursor++&0x7ffff]=value>>8;
        }
        spu_write(p,u16(value));return;
    }
    if(p>=0x1f801000 && p+bytes<=0x1f801100){
        if(p>=0x1f801080 && p<=0x1f8010e8 && (p&15)==8 && (value&0x01000000)){
            transfer((p-0x1f801080)/16,read(p-8,4),read(p-4,4),value);value&=~0x01000000u;
        }
        std::memcpy(registers+(p-0x1f801000),&value,bytes);return;
    }
    unavailable("peripheral write",p);
}
}
