"""Translate the PC port's 24-voice ADPCM, ADSR, Gaussian interpolation and reverb."""
import re
from translate import RUNTIME,cpp_types,write

def optimize_mix(s):
    """Keep the mixer lock and sample order. Keys cannot change inside Render."""
    def patch(before, after):
        nonlocal s
        if s.count(before)!=1:
            raise ValueError('Unexpected mixer source near '+before[:55])
        s=s.replace(before,after)
    # Avoid a software remainder for the common single wrap on Cortex-A9.
    # A reverb offset may still span multiple filter lengths.
    patch("""            a %= size;
            if (a < 0) a += size;""","""            a += a < 0 ? size : -size;
            if ((u32)a >= (u32)size){
                a %= size;
                if (a < 0) a += size;
            }""")
    patch('auto xaCount = xa_take(_xaL, _xaR, frames);',"""auto xaCount = xa_take(_xaL, _xaR, frames);
        if(frames<=0)return;
        ResolveKeys();
        u32 active=0;
        for(unsigned i=0;i<24;++i)
            if(_v[i].Phase!=AdsrPhase::Off)active|=1u<<i;""")
    patch('auto [l,r]=Tick();','auto [l,r]=Tick(active);')
    patch('''std::pair<int16_t,int16_t> Tick()
    {
        ResolveKeys();''','''std::pair<int16_t,int16_t> Tick(u32& active)
    {''')
    patch("""        for (auto i = 0; i < 24; i++)
        {
            auto& v = _v[i];
            if (v.Phase == AdsrPhase::Off)
            {
                prevOutx = 0;
                continue;
            }""","""        for(u32 pending=active;pending;pending&=pending-1){
            const int i=__builtin_ctz(pending);
            auto& v=_v[i];
            if(v.Phase==AdsrPhase::Off){
                active &= ~(1u<<i);
                prevOutx=0;
                continue;
            }
            // An inactive neighbour produces zero pitch modulation.
            if(i && !(active&(1u<<(i-1))))prevOutx=0;""")
    return s


def stream_sectors(s):
    """Let in-flight ADPCM reads finish before exposing the following ring turn."""
    def patch(before,after):
        nonlocal s
        assert s.count(before)==1,before
        s=s.replace(before,after)
    patch('Voice _v[24]{};', '''Voice _v[24]{};
    audio::StreamRing ring[2]{};
    audio::StreamRing::Prefill prefill{};
    audio::StreamStats stream{};
    void BeforeUpload(u32 addr,int bytes)
    {
        if(bytes!=audio::StreamRing::sector){
            if(bytes>0)prefill.clear();
            return;
        }
        const unsigned span=unsigned(_v[1].StartAddr-_v[0].StartAddr)*8;
        // The game parks both voices on the same silent block while
        // priming a song. They can remain keyed throughout that DMA.
        if(!span || (_konPending&3)==3 ||
           (_v[0].Phase==AdsrPhase::Off && _v[1].Phase==AdsrPhase::Off))
            prefill.push(addr&(RamSize-1));
        for(unsigned i=0;i<2;++i){
            const auto& v=_v[i];
            if(v.Phase==AdsrPhase::Off || v.Pitch!=0x800)continue;
            if(ring[i].select(unsigned(v.StartAddr)*8,span))
                ring[i].upload(Ram,addr&(RamSize-1),v.CurAddr,stream);
        }
    }''')
    patch('if (_konPending == 0 && _koffPending == 0) return;', """if (_konPending == 0 && _koffPending == 0) return;
        if(_konPending&3){
            waiting=false;streamGain=128;
            const unsigned start=unsigned(_v[0].StartAddr)*8;
            const unsigned span=unsigned(_v[1].StartAddr)*8-start;
            const bool stereo=(_konPending&3)==3 && _v[0].Pitch==0x800 && _v[1].Pitch==0x800 &&
                (span==20*audio::StreamRing::sector || span==24*audio::StreamRing::sector) &&
                start<RamSize && span<=(RamSize-start)/2;
            for(unsigned ch=0;ch<2;++ch)if(_konPending&(1u<<ch)){
                ring[ch].reset();
                const unsigned base=start+ch*span;
                const unsigned mask=stereo?prefill.prefix(base,span):0;
                if(mask && ring[ch].select(base,span))ring[ch].loaded=mask;
            }
            if(stereo){
                ++stream.starts;
                stream.primed+=__builtin_popcount(ring[0].loaded&ring[1].loaded);
            }
            prefill.clear();
        }""")
    # A menu transition may hold up the next pair of sector uploads.
    # Keep both music voices aligned and let effects, ADSR and IRQs run.
    patch('    audio::StreamStats stream{};', '''    audio::StreamStats stream{};
    bool waiting=false;
    int streamGain=128;
    bool music_wait(){
        const auto& l=_v[0];
        const auto& r=_v[1];
        if(l.PitchCounter+0x800<(28u<<12) || l.Pitch!=0x800 || r.Pitch!=0x800 ||
           !l.HasBlock || !r.HasBlock || r.PitchCounter!=l.PitchCounter ||
           l.Phase==AdsrPhase::Off || r.Phase==AdsrPhase::Off ||
           l.Phase==AdsrPhase::Release || r.Phase==AdsrPhase::Release)return false;
        if(!ring[0].exhausted(l.CurAddr)&&!ring[1].exhausted(r.CurAddr))return false;
        // The IRQ can be the very event that requests the missing DMA.
        if(!waiting){
            ++stream.stalls;
            stream.lastSlot=(l.CurAddr-ring[0].base)/audio::StreamRing::sector;
            stream.lastLoaded=ring[0].loaded & ring[1].loaded;
            stream.lastSaved=ring[0].saved & ring[1].saved;
            CheckIrq(l.CurAddr,16);
            CheckIrq(r.CurAddr,16);
        }
        ++stream.starvedFrames;
        return true;
    }''')
    patch('        auto prevOutx = 0;', '''        auto prevOutx = 0;
        waiting=music_wait();
        if(waiting){if(streamGain>0)--streamGain;}
        else if(streamGain<128)++streamGain;''')
    patch('            auto amp = (sample * v.AdsrVol) >> 15;', '''            auto amp = (sample * v.AdsrVol) >> 15;
            if(i<2 && streamGain<128)amp=amp*streamGain/128;''')
    patch('            v.PitchCounter += (u32)step;', '''            if(i>=2||!waiting)v.PitchCounter += (u32)step;''')
    patch('auto hdr = Ram[addr];', '''const u8* saved=nullptr;
        if(index<2 && v.Pitch==0x800)
            saved=ring[index].read(addr,stream);
        auto hdr = saved?saved[0]:Ram[addr];''')
    patch('auto flags = Ram[(addr + 1) & (RamSize - 1)];', '''auto flags = saved?saved[1]:Ram[(addr + 1) & (RamSize - 1)];
        if(index>=2){
            ++stream.effects;
            stream.invalid+=((hdr&15)>12 || (hdr>>4)>4 || (flags&~7));
        }''')
    patch('auto b = Ram[(addr + 2 + (u32)i) & (RamSize - 1)];',
          'auto b = saved?saved[2+i]:Ram[(addr + 2 + (u32)i) & (RamSize - 1)];')
    patch('mixL = (std::clamp(mixL,', '''stream.clipped+=(mixL>32767 || mixL< -32768 || mixR>32767 || mixR< -32768);
            mixL = (std::clamp(mixL,''')
    return s


def generate(out, *, optimize=True):
    s=(RUNTIME/'Hardware/Spu.cs').read_text().split('public sealed class Spu',1)[1]
    def cut(a,b):
        nonlocal s
        x=s.index(a);y=s.index(b,x);s=s[:x]+s[y:]
    cut('private const int MaxAdvance','private const uint Base')
    cut('public struct VoiceDebug','private sealed class Voice')
    cut('public float VoiceGain','private ushort _reverbStartAddr')
    cut('public Spu()','private ushort ReadReg(')
    cut('public void WriteReg16(','private void WriteReg(')
    cut('public uint TransferAddrBytes','public void CdInitVolume')
    cut('private short[] _xaL','private void CheckIrq(')
    cut('private void Advance()','private void Render(')
    cut('if (_xaL.Length','var xaCount')
    s=s.replace('var xaCount = XaAudio.NextBlock','int16_t _xaL[512],_xaR[512];\n        var xaCount = xa_take')
    s=s.replace('public enum AdsrPhase','enum class AdsrPhase').replace('Release\n    }','Release\n    };')
    s=s.replace('private sealed class Voice','struct Voice').replace('new short[31];\n    }','new short[31];\n    };')
    s=re.sub(r'(?:public|private) readonly (\w+)\[\] (\w+) = new \w+\[([^]]+)\];',r'\1 \2[\3]{};',s)
    s=re.sub(r'private static readonly (\w+)\[\] (\w+) =',r'inline static constexpr \1 \2[] =',s)
    s=s.replace('private readonly object _sync = new();','').replace('lock (_sync)','').replace('Advance();','')
    s=s.replace('private uint RevBase => (uint)_reverbStartAddr << 3;', 'uint RevBase(){return (uint)_reverbStartAddr << 3;}').replace('RevBase;','RevBase();')
    s=s.replace('var v = _v[','auto& v = _v[').replace('(Voice v,','(Voice& v,').replace('(Voice v)','(Voice& v)')
    s=s.replace('AdsrPhase.', 'AdsrPhase::').replace('Array.Clear(v.Buf);','std::fill_n(v.Buf,31,0);')
    s=s.replace('short[] dst','short* dst').replace('private (short L, short R) Tick()', 'std::pair<short,short> Tick()')
    s=s.replace('var (l, r) = Tick();','auto [l,r]=Tick();').replace('return ((short)sumL, (short)sumR);','return {(short)sumL,(short)sumR};')
    def reg_switch(m):
        sel,body=m.groups(); lines=['switch('+sel+') {']
        for label,v in re.findall(r'([^,{}]+?)\s*=>\s*([^,}]+)',body):
            label=label.strip()
            if label.startswith('>='):
                lines.insert(0,'if(off>=0x1c0 && off<=0x1fe)return '+v.strip()+';')
            else:lines.append(('default' if label=='_' else 'case '+label)+':return '+v.strip()+';')
        return '\n'.join(lines+['}'])
    s=re.sub(r'return (r|off) switch\s*\{(.*?)\};',reg_switch,s,flags=re.S)
    def phases(m):
        body=m[1]
        assignments=['bool decrease,exp; int shift,stepIdx;','switch(v.Phase){']
        for phase,tup in re.findall(r'(AdsrPhase::\w+|_) => \(([^)]+)\)',body):
            args=tup.split(', ')
            assignments.append(('default' if phase=='_' else 'case '+phase)+': '+''.join(k+'='+v+';' for k,v in zip(['decrease','shift','stepIdx','exp'],args))+'break;')
        return '\n'.join(assignments+['}'])
    s=re.sub(r'var \(decrease, shift, stepIdx, exp\) = v.Phase switch\s*\{(.*?)\};',phases,s,flags=re.S)
    s=re.sub(r'\[MethodImpl\([^\n]+\]\s*','',s)
    s=s.replace('Math.Clamp','std::clamp').replace('Math.Max','std::max').replace('Math.Min','std::min')
    s=s.replace('private const ', 'static constexpr ').replace('public const ', 'static constexpr ')
    s=s.replace('private ','').replace('public ','')
    s=re.sub(r'(?<!\w)ref (?=[\w.]+\s*[,)]|v\.)','',s)
    s=cpp_types(s)
    # The mixer raises a one-bit latch which the game thread consumes. Polling
    # a clear latch must not make world geometry wait for a complete audio mix.
    assert s.count('volatile bool _irqRaised;')==1 and s.count('_irqRaised = true;')==1
    s=s.replace('volatile bool _irqRaised;', 'std::atomic<bool> _irqRaised{false};')
    s=s.replace('_irqRaised = true;', '_irqRaised.store(true,std::memory_order_relaxed);')
    if optimize:s=optimize_mix(s)
    s=stream_sectors(s)
    code=['#include "sound.hpp"','#include <algorithm>','#include <chrono>','#include <atomic>','#include <utility>',
          'namespace nfs4vita {','struct Sound '+s.strip()+';','static Sound synth{};',
          'void render_sound_block(int16_t *samples,int frames){SoundLock lock;synth.Render(samples,frames);}',
          '#ifdef __vita__','void spu_step(){start_audio_output();}','#else',
          'void spu_step(){',
          '#ifdef __SWITCH__','if(start_audio_output())return;','#endif',
          'using namespace std::chrono;static auto start=steady_clock::now();static int64_t rendered=0;',
          'auto due=duration_cast<microseconds>(steady_clock::now()-start).count()*44100/1000000;',
          'auto left=std::min<int64_t>(44100,due-rendered);rendered=due;int16_t samples[1024];',
          'while(left>0){int n=int(std::min<int64_t>(512,left));synth.Render(samples,n);sound_submit(samples,n);left-=n;}}','#endif',
          'u16 spu_read(u32 reg){spu_step();GameSoundLock lock;return synth.ReadReg(reg);}',
          'void spu_write(u32 reg,u16 val){spu_step();GameSoundLock lock;',
          '#ifdef __vita__',
          'if(reg>=Sound::Base+0x188 && reg<=Sound::Base+0x18e){',
          '    extern void audio_keys(u32,u16,u32);audio_keys(reg-Sound::Base,val,synth._konPending);}',
          '#endif',
          'synth.WriteReg(reg,val);}',
          'u8* spu_ram(){return synth.Ram;}',
          'void spu_touched(u32 addr,int bytes,bool upload){if(upload)synth.BeforeUpload(addr,bytes);synth.CheckIrq(addr,bytes);}',
          'audio::StreamStats spu_take_stats(){SoundLock lock;return std::exchange(synth.stream,{});}',
          '#ifdef __SWITCH__',
          '''// The timer's voice estimate is corrected by the SPU interrupt.
// A small backwards correction looks like an entire lap to packetserve.
// Follow the mixer cursor so a late callback cannot refill a live buffer.
u32 switch_music_cursor(u32 estimate,u32 span){
    SoundLock lock;
    const auto& v=synth._v[0];
    if(!v.HasBlock || v.Pitch!=0x800 || (synth._konPending&3) ||
       v.Phase==Sound::AdsrPhase::Off || v.Phase==Sound::AdsrPhase::Release ||
       unsigned(v.StartAddr)*8!=synth.ring[0].base)return estimate;
    return synth.ring[0].playing_position(v.CurAddr,span,estimate,synth.stream);
}''',
          '#endif',
          'bool spu_irq(){return synth._irqRaised.load(std::memory_order_relaxed)&&synth._irqRaised.exchange(false,std::memory_order_relaxed);}',
          'void spu_cd_init(){spu_step();GameSoundLock lock;synth.CdInitVolume();}','}']
    path=out/'sound.cpp';write(path,'\n'.join(code)+'\n');return path
