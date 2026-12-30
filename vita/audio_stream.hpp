#pragma once
#include <cstdint>
#include <cstring>

namespace nfs4vita::audio {
struct StreamStats {
    unsigned uploads=0,early=0,queued=0,protectedBlocks=0,reads=0,repeated=0,overruns=0;
    unsigned effects=0,invalid=0,clipped=0,starvedFrames=0;
    unsigned starts=0,primed=0,stalls=0,lastSlot=0,lastLoaded=0,lastSaved=0;
#ifdef __SWITCH__
    unsigned cursorReads=0;
#endif
};

// The game feeds voices 0/1 in 2 KiB sectors, currently 20 per channel in a
// race and 24 in the frontend. The producer uses timer interrupts, whereas
// the consumer advances in audio periods. A mutex alone can't keep the next
// turn of the ring from replacing the end of the current one.
struct StreamRing {
    static constexpr unsigned sector=2048,block=16,capacity=24*sector;
    unsigned base=0,length=0,loaded=0,finished=0,saved=0;
    uint8_t previous[capacity]{};

    void reset(){
        length=loaded=finished=saved=0;
    }
    bool select(unsigned start,unsigned span){
        if((span!=20*sector && span!=24*sector) || start>512*1024-span || start%block){
            reset();
            return false;
        }
        if(start!=base||span!=length){
            reset();
            base=start;
            length=span;
        }
        return true;
    }
    // At key-on some pairs have already been written by DMA. They must
    // participate in the first wrap just like sectors written after key-on.
    // A key-on may split a left/right DMA pair. Retain the contiguous
    // prefix for each channel, never treating a hole as a loaded sector.
    struct Prefill {
        unsigned addr[2*capacity/sector]{},next=0,count=0;
        void clear(){next=count=0;}
        void push(unsigned dst){
            constexpr unsigned size=2*capacity/sector;
            addr[next]=dst;
            if(++next==size)next=0;
            if(count<size)++count;
        }
        unsigned prefix(unsigned start,unsigned span)const{
            if(span!=20*sector && span!=24*sector)return 0;
            unsigned mask=0;
            for(unsigned i=0;i<count;++i){
                const unsigned delta=addr[i]-start;
                if(delta<span && !(delta%sector))mask|=1u<<(delta/sector);
            }
            return mask&~(mask+1u);
        }
    };
    void upload(const uint8_t* ram,unsigned dst,unsigned cursor,StreamStats& stats){
        const unsigned offset=dst-base;
        if(offset>=length || offset%sector || cursor-base>=length)return;
        const unsigned bit=1u<<(offset/sector);
        ++stats.uploads;
        const bool inside=cursor-dst<sector;
        stats.early+=inside;
        // The first fill continues *after* key-on. Never save uninitialised
        // sectors. A partial read proves that this sector is already live.
        if((loaded&bit) || (inside && cursor!=dst && !(finished&bit))){
            if(saved&bit)++stats.overruns;
            else{
                std::memcpy(previous+offset,ram+dst,sector);
                saved|=bit;
                ++stats.queued;
            }
        }
        finished&=~bit;
        loaded|=bit;
    }
    bool exhausted(unsigned addr)const{
        const unsigned offset=addr-base;
        return offset<length && offset%sector==0 && (finished&(1u<<(offset/sector)));
    }
#ifdef __SWITCH__
    // CurAddr points to the next ADPCM block, including at a loop point.
    // Only replace the driver's estimate for a matching active music ring.
    unsigned playing_position(unsigned next,unsigned span,unsigned estimate,StreamStats& stats)const{
        const unsigned offset=next-base;
        if(offset>=length || offset%block || length/block*28!=span)return estimate;
        ++stats.cursorReads;
        return (offset?offset:length)/block*28-28;
    }
#endif
    const uint8_t* read(unsigned addr,StreamStats& stats){
        const unsigned offset=addr-base;
        if(offset>=length || offset%block)return nullptr;
        const unsigned bit=1u<<(offset/sector);
        ++stats.reads;
        const bool old=saved&bit;
        stats.protectedBlocks+=old;
        stats.repeated+=(finished&bit)!=0;
        if((offset+block)%sector==0){
            if(old)saved&=~bit;
            else{
                loaded&=~bit;
                finished|=bit;
            }
        }
        return old?previous+offset:nullptr;
    }
};
}
