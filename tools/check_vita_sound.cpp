// Run via check_vita_sound.py to generate both versions from the same source.
#include "sound.hpp"
#include "sound_transfer.hpp"
#include "audio_output.hpp"
#include <atomic>
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <utility>
namespace nfs4vita {
void select_overlay(Overlay){std::abort();}
struct NoIO : Memory::Bus {
    u32 read(u32,unsigned) override {std::abort();}
    void write(u32,unsigned,u32) override {std::abort();}
};
static int xa_position=0,xa_limit=0;
int xa_take(int16_t* l,int16_t* r,int n){
    const int count=std::min(n,xa_limit-xa_position);
    for(int i=0;i<count;++i,++xa_position){
        l[i]=int16_t(xa_position*3053);
        r[i]=int16_t(xa_position*1459-10000);
    }
    return count;
}
#include "Reference.inc"
#include "Candidate.inc"
static Reference ref{};
static Candidate test{};
static u32 rng(){
    static u32 state=301;
    return state=state*1664525u+1013904223u;
}
static void check_output(){
    audio::Output player{};
    int16_t source[2*audio::Output::input];
    audio::Output::Stereo saved[audio::Output::frames];
    const audio::Output::Stereo* last=nullptr;
    // Absolute positions provide an independent continuous-stream reference.
    auto sample=[](int64_t n,int ch){
        if(n<0)return 0;
        return int(int16_t(uint64_t(n)*314159u+ch*23117u));
    };
    for(int block=0;block<9000;++block){
        for(int i=0;i<audio::Output::input;++i)
            for(int ch=0;ch<2;++ch)
                source[2*i+ch]=int16_t(sample(block*audio::Output::input+i,ch));
        const auto* current=player.prepare(source);
        if(last){
            assert(last!=current);
            assert(!std::memcmp(last,saved,sizeof(saved)));
        }
        for(int i=0;i<audio::Output::frames;++i){
            const int64_t t=int64_t(block*audio::Output::frames+i)*44100;
            const auto n=t/48000;
            for(int ch=0;ch<2;++ch){
                const int a=sample(n-1,ch),b=sample(n,ch);
                const int expected=int(a+((b-a)*(t%48000))/48000);
                assert((ch?current[i].right:current[i].left)==expected);
            }
        }
        last=current;
        std::memcpy(saved,current,sizeof(saved));
    }
    {
        audio::Output gate{};
        int16_t pcm[2*audio::Output::input]{};
        int calls=0;
        auto mix=[&](int16_t* p,int count){
            ++calls;
            for(int i=0;i<count;++i){p[i*2]=16000;p[i*2+1]=-16000;}
        };
        gate.period(false,pcm,mix);
        const auto* down=gate.period(true,pcm,mix);
        assert(down[0].left>15000&&down[0].right< -15000&&down[159].left==0);
        for(int i=0;i<15000;++i){
            const auto* silent=gate.period(true,pcm,mix);
            for(int j=0;j<320;++j)assert(!silent[j].left&&!silent[j].right);
        }
        assert(calls==1&&gate.prior.left==16000&&gate.prior.right==-16000);
        const auto* up=gate.period(false,pcm,mix);
        assert(calls==2&&up[0].left==100&&up[159].left==16000&&up[319].right==-16000);
        const auto* next=gate.period(false,pcm,mix);
        assert(calls==3&&next[0].left==16000&&next[0].right==-16000);
    }
    audio::OutputWindow stats{};
    unsigned previous=0xfffff001;
    for(unsigned i=0;i<750;++i){
        const unsigned next=previous+6666+(i%3!=0);
        stats.record(next-previous,600,248);
        previous=next;
    }
    assert(stats.periods==stats.window&&stats.elapsed==5000000&&!stats.late&&!stats.overruns);
    stats.record(13500,9000,0);
    stats.record(6667,32,-1);
    assert(stats.maxGap==13500&&stats.maxMix==9000&&stats.late==1&&stats.overruns==1);
    assert(stats.empty==1&&stats.errors==1);
    audio::VoiceEvents voices{};
    voices.write(0x188,0x8003,1);
    voices.write(0x18a,0xff80,0x800000);
    voices.write(0x18c,0x8000,0x8000);
    voices.write(0x18e,0xff03,0x20000);
    voices.write(0x190,0xffff,0xffff);
    assert(voices.starts==4&&voices.stops==3&&voices.restarts==2&&voices.stopWhileStarting==2);
    audio::Output::Stereo current[320]{},preceding[320]{};
    stats.inspect(current,preceding);
    current[319].right=5;
    stats.inspect(current,preceding);
    preceding[319].right=5;
    stats.inspect(current,preceding);
    assert(stats.silent==1&&stats.repeated==1);
    std::puts("PASS 2880000 continuous stereo frames, alternating buffers, clock wrap, voice and PCM counters");
}
static void check_mix(){
    static_assert(sizeof(ref)==sizeof(test));
    int16_t a[1024],b[1024];
    auto put=[](u32 offset,u16 value){
        ref.WriteReg(Reference::Base+offset,value);
        test.WriteReg(Candidate::Base+offset,value);
    };
    for(unsigned i=0;i<Reference::RamSize;++i)ref.Ram[i]=test.Ram[i]=u8(rng()>>24);
    for(unsigned i=0;i<0x180;i+=2)put(i,u16(rng()>>5));
    unsigned frames=0;
    for(unsigned j=0;j<1200;++j){
        for(unsigned i=0;i<4;++i)put((rng()%192)*2,u16(rng()>>8));
        for(unsigned i=0;i<32;++i)put(0x1c0+2*i,u16(rng()>>13));
        for(unsigned reg:{0x180,0x182,0x184,0x186,0x190,0x192,0x194,0x196,0x198,0x19a,0x1b0,0x1b2})
            put(reg,u16(rng()>>13));
        put(0x1a2,j%3?u16(rng()>>6):0xffff); // include one-word wrap and large offsets
        put(0x1aa,u16(rng()>>9));
        put(0x188,j<80?0x425:u16(rng()>>8));
        put(0x18a,j<80?0x82:u16(rng()>>13));
        put(0x18c,u16(rng()>>8));
        put(0x18e,u16(rng()>>13));
        if(j%8==0)put(0x1a4,u16(rng()>>9));
        int count=j%3?294:int(rng()%513);
        xa_limit=count*3/4;
        xa_position=0;
        ref.Render(a,count);
        assert(xa_position==xa_limit);
        xa_position=0;
        unsigned slices=0;
        audio::render_slices(b,count,[&](int16_t* dst,int n){
            assert(n>0 && n<=21);
            test.Render(dst,n);
            ++slices;
        });
        assert(xa_position==xa_limit);
        assert(slices==(count+20u)/21);
        assert(!std::memcmp(a,b,4*count));
        assert(!std::memcmp(&ref,&test,sizeof(test)));
        frames+=count;
    }
    std::printf("PASS %u stereo frames, 1200 SPU states and RAM images\n",frames);
}
static unsigned locks=0,unlocks=0;
struct TestLock {
    TestLock(){assert(locks==unlocks);++locks;}
    ~TestLock(){assert(locks==unlocks+1);++unlocks;}
};
static void check_dispatch(){
    using Scope=SoundDispatchScope<TestLock>;
    {Scope idle;}
    assert(!locks);
    {Scope::Access immediate;}
    assert(locks==1&&unlocks==1);
    {
        Scope burst;
        for(int i=0;i<256;++i){Scope::Access reg;}
        assert(locks==2&&unlocks==1);
        {Scope nested;Scope::Access dma;}
        assert(locks==2&&unlocks==1);
        Scope::flush();
        assert(locks==2&&unlocks==2);
        Scope::Access next;
        assert(locks==3&&unlocks==2);
    }
    assert(locks==3&&unlocks==3);
    {Scope disabled(false);{Scope::Access standalone;}assert(unlocks==4);}
    assert(locks==unlocks);
    std::puts("PASS lazy SPU lock, 256 register accesses, nested dispatch, poll release and standalone access");
}
// Cross the read cursor in both directions as in the on-device trace.
// Give every sector a sequence number. It must be delivered exactly once,
// even during an entire turn when the producer is ahead of the reader.
static void check_stream_lead(){
    static uint8_t ram[512*1024]{};
    static audio::StreamRing ring{};
    constexpr unsigned base=0x1040,sector=audio::StreamRing::sector;
    for(unsigned count:{20u,24u}){
        audio::StreamStats stats{};
        ring.reset();
        assert(ring.select(base,count*sector));
        unsigned produced=0;
        for(unsigned sequence=0;sequence<8*count;++sequence){
            const auto cursor=base+(sequence%count)*sector;
            const auto lead=(sequence/count)%2?count+3:count-4;
            while(produced<sequence+lead){
                auto addr=base+(produced%count)*sector;
                ring.upload(ram,addr,cursor,stats);
                std::memset(ram+addr,++produced,sector);
            }
            for(unsigned k=0;k<sector;k+=16){
                const auto* p=ring.read(cursor+k,stats);
                if(!p)p=ram+cursor+k;
                for(unsigned j=0;j<16;++j)assert(p[j]==sequence+1);
            }
        }
        assert(stats.protectedBlocks && !stats.overruns && !stats.repeated);
    }
    std::puts("PASS 20/24 sector streams with variable lead across the read cursor");
}
static void check_stream(){
    static Candidate player{};
    static Reference ontime{};
    constexpr unsigned base=0x4a080,sector=audio::StreamRing::sector,span=20*sector;
    static_assert(audio::StreamRing::block==16);
    audio::StreamRing ring{};
    audio::StreamStats stats{};
    assert(!ring.select(0,1));
    assert(!ring.select(512*1024-16,span));
    assert(!ring.select(1,span));
    assert(ring.select(0x1040,24*sector));
    assert(ring.select(base,span));
    ring.upload(player.Ram,base+sector,base+16,stats); // first fill ahead
    assert(!stats.queued);
    ring.upload(player.Ram,base+sector,base+32,stats);
    assert(stats.queued==1);
    // A complete future sector must be delivered in order, including the
    // final ADPCM block. Reading an old copy must not consume the new one.
    std::memset(player.Ram+base+sector,51,sector);
    for(unsigned pos=0;pos<sector;pos+=16){
        const auto* p=ring.read(base+sector+pos,stats);
        assert(p&&p[0]==0&&p[15]==0);
    }
    for(unsigned pos=0;pos<sector;pos+=16)assert(!ring.read(base+sector+pos,stats));
    assert(!stats.repeated && stats.protectedBlocks==128);
    assert(!ring.read(base+sector,stats) && stats.repeated==1);
    ring.upload(player.Ram,base+sector,base+sector+16,stats);
    assert(stats.queued==1);
    ring.upload(player.Ram,base+sector,base+sector+16,stats);
    assert(stats.queued==2);
    ring.upload(player.Ram,base+sector,base+sector+16,stats);
    assert(stats.overruns==1);
    ring.reset();
    assert(!ring.read(base+sector,stats));
    auto write_sector=[](auto& chip,unsigned addr,unsigned id){
        for(unsigned i=0;i<sector;i+=16){
            chip.Ram[addr+i]=0x24;
            chip.Ram[addr+i+1]=i+16==sector && (addr-base)%span==span-sector ? 3:0;
            for(unsigned j=2;j<16;++j)chip.Ram[addr+i+j]=uint8_t(id*53+i*3+j*5);
        }
    };
    for(unsigned i=0;i<2;++i){
        const unsigned start=base+span*i;
        auto setup=[&](auto& chip){
            auto& v=chip._v[i];
            v.StartAddr=v.RepeatAddr=start/8;
            v.CurAddr=start;v.Pitch=0x800;
            v.Phase=decltype(v.Phase)::Sustain;
            for(unsigned j=0;j<20;++j)write_sector(chip,start+j*sector,j);
        };
        setup(player);setup(ontime);
    }
    for(unsigned turn=0;turn<12;++turn)for(unsigned j=0;j<20;++j){
        unsigned pos=j*sector,at=16*((turn*23+j*7)%127+1);
        for(unsigned k=0;k<sector;k+=16)for(unsigned i=0;i<2;++i){
            unsigned dst=base+span*i+pos;
            if(k==at){
                player.BeforeUpload(dst,sector);
                write_sector(player,dst,(turn+1)*20+j);
            }
            auto& a=player._v[i];
            auto& b=ontime._v[i];
            player.DecodeBlock(a,i);ontime.DecodeBlock(b,i);
            assert(a.CurAddr==b.CurAddr && a.RepeatAddr==b.RepeatAddr);
            assert(!std::memcmp(a.Buf,b.Buf,sizeof(a.Buf)));
            if(k+16==sector)write_sector(ontime,dst,(turn+1)*20+j);
        }
    }
    assert(player.stream.early==480 && player.stream.queued==480);
    assert(!player.stream.repeated && !player.stream.overruns);
    assert(!std::memcmp(player.Ram,ontime.Ram,sizeof(player.Ram)));
    // DMA can start before the next pair is keyed. A second upload to
    // a prefilled, not-yet-read sector is already part of the next turn.
    static Candidate startup{};
    for(unsigned count:{20u,24u}){
        const unsigned size=count*sector,origin=0x30080;
        for(unsigned ch=0;ch<2;++ch)startup._v[ch].Phase=decltype(startup._v[ch].Phase)::Off;
        for(unsigned ch=0;ch<2;++ch){
            auto& voice=startup._v[ch];
            voice.StartAddr=voice.RepeatAddr=(origin+ch*size)/8;
            voice.Pitch=0x800;
            for(unsigned id:{0u,1u,3u}){
                const unsigned dst=origin+ch*size+id*sector;
                startup.BeforeUpload(dst,sector);
                std::memset(startup.Ram+dst,id+ch*32,sector);
            }
        }
        startup.BeforeUpload(origin+size+sector*2,sector); // partial pair
        startup._konPending=3;
        startup.ResolveKeys();
        assert(startup.ring[0].loaded==3 && startup.ring[1].loaded==15);
        startup.BeforeUpload(origin+sector*2,sector);
        assert(startup.ring[0].loaded==7 && !startup.ring[0].saved);
        for(unsigned ch=0;ch<2;++ch){
            auto& channel=startup.ring[ch];
            assert(channel.saved==0);
            const auto dst=origin+ch*size+sector;
            startup.BeforeUpload(dst,sector);
            std::memset(startup.Ram+dst,77+ch,sector);
            for(unsigned k=0;k<sector;k+=16){
                const auto* first=channel.read(dst+k,startup.stream);
                assert(first && *first==1+ch*32);
            }
            assert(!channel.exhausted(dst));
            assert(!channel.read(dst,startup.stream) && startup.Ram[dst]==77+ch);
        }
        startup._konPending=3;
        startup.ResolveKeys();
        assert(!startup.ring[0].length && !startup.ring[1].length);
    }
    assert(startup.stream.primed==4 && !startup.stream.overruns && !startup.stream.repeated);
    for(unsigned ch=0;ch<2;++ch){
        auto& voice=startup._v[ch];
        voice.Phase=decltype(voice.Phase)::Sustain;
        voice.StartAddr=0x1000/8;
        voice.CurAddr=0x1000;
    }
    for(unsigned offset:{0u,span,sector,span+sector})startup.BeforeUpload(base+offset,sector);
    for(unsigned ch=0;ch<2;++ch)startup._v[ch].StartAddr=(base+ch*span)/8;
    startup._konPending=3;
    startup.ResolveKeys();
    assert(startup.stream.primed==6 && startup.ring[0].loaded==3 && startup.ring[1].loaded==3);
    std::puts("PASS stereo DMA before key-on, partial pairs, gaps, first wrap and restart");
    // A late left or right sector must never replay the old turn or
    // change the relative phase of the two streaming channels.
    static Candidate stalled{};
    for(unsigned ch=0;ch<2;++ch){
        auto& voice=stalled._v[ch];
        const unsigned start=base+span*ch;
        assert(stalled.ring[ch].select(start,span));
        stalled.ring[ch].read(start+sector-16,stalled.stream);
        voice.CurAddr=start;
        voice.StartAddr=voice.RepeatAddr=start/8;
        voice.Pitch=0x800;
        voice.HasBlock=true;
        voice.Phase=decltype(voice.Phase)::Sustain;
        voice.PitchCounter=(28u<<12)-0x800;
    }
    auto& effect=stalled._v[2];
    effect.HasBlock=true;effect.Pitch=0x1000;
    effect.Phase=decltype(effect.Phase)::Sustain;
    int16_t silence[512]{};
    stalled.Render(silence,200);
    assert(effect.CurAddr&&stalled.stream.starvedFrames==200&&stalled.streamGain==0);
    stalled.BeforeUpload(base,sector);
    stalled.Render(silence,200);
    assert(stalled.stream.starvedFrames==400&&stalled._v[0].CurAddr==base&&stalled._v[1].CurAddr==base+span);
    stalled.BeforeUpload(base+span,sector);
    stalled.Render(silence,1);
    assert(stalled._v[0].CurAddr==base+16&&stalled._v[1].CurAddr==base+span+16);
    stalled.Render(silence,128);
    assert(stalled.streamGain==128&&!stalled.stream.repeated);
    player.BeforeUpload(base,sector);
    player.BeforeUpload(base,sector);
    assert(player.ring[0].saved);
    player._konPending=1;
    player.ResolveKeys();
    assert(!player.ring[0].saved && !player.ring[0].length);
    std::printf("PASS 12 stereo ring turns, 480 early uploads, %u protected blocks, sample and RAM parity\n",player.stream.protectedBlocks);
}
static void check_dma(){
    static NoIO io;
    static Memory m(io);
    static u8 buffer[Reference::RamSize],expected[Reference::RamSize];
    constexpr u32 mask=Reference::RamSize-1;
    unsigned cases=0;
    for(bool upload:{false,true})for(auto start:{0u,62u,mask-1,mask-9,0xfffffffeu})
        for(u32 words:{1u,2u,5u,512u,0x20001u,0x60002u}){
            auto* ram=m.mapped_span(0x80012000,4*words,true);
            assert(ram);
            for(unsigned i=0;i<sizeof(buffer);++i)expected[i]=buffer[i]=u8(rng()>>8);
            for(unsigned i=0;i<words*4;++i){
                ram[i]=u8(rng()>>16);
                if(upload)expected[(start+i)&mask]=ram[i];
            }
            u32 cursor=start;
            assert(audio::copy_dma(m,0x80012000,words,buffer,cursor,upload));
            assert(cursor==start+4*words);
            assert(!std::memcmp(expected,buffer,sizeof(buffer)));
            if(!upload)for(unsigned i=0;i<words*4;++i)assert(ram[i]==expected[(start+i)&mask]);
            ++cases;
        }
    u32 cursor=42;
    assert(!audio::copy_dma(m,0x801ffffe,3,buffer,cursor,true));
    assert(!audio::copy_dma(m,0x1f801000,1,buffer,cursor,true));
    assert(!audio::copy_dma(m,0,0xffffffff,buffer,cursor,false));
    m.stage_overlay(42);
    assert(!audio::copy_dma(m,0x80010010,2,buffer,cursor,false));
    assert(cursor==42);
    unsigned checked=0;
    for(unsigned rate:{18900u,37800u}){
        unsigned phase=0;
        for(int i=0;i<6;++i){
            while(phase<44100){
                for(int delta=-65535;delta<=65535;++delta){
                    const int a=delta<0?32767:-32768;
                    assert(audio::interpolate(int16_t(a),int16_t(a+delta),phase)==a+int64_t(delta)*phase/44100);
                    ++checked;
                }
                phase+=rate;
            }
            phase-=44100;
        }
    }
    std::printf("PASS %u DMA ring transfers, invalid spans, %u XA sample pairs\n",cases,checked);
}
}
int main(){nfs4vita::check_stream_lead();nfs4vita::check_stream();nfs4vita::check_output();nfs4vita::check_dispatch();nfs4vita::check_dma();nfs4vita::check_mix();}
