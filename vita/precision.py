"""Generate native implementations from the PC port's precision-tracking code."""
import re
from translate import RUNTIME, cpp_types, write
from projected_cpu import generate as generate_projected_cpu

def generate(out):
    folder=RUNTIME/'Gpu/Pgxp'
    parts=['#include "game.hpp"','#include "precision.hpp"','#include "projection.hpp"','#include "draw_packet.hpp"','#include <cmath>','#include <vector>','#include <iterator>',
           'namespace nfs4vita {']
    source=(folder/'PgxpValue.cs').read_text()
    fields=source.split('public struct PgxpValue',1)[1].split('public static class',1)[0].strip()
    # Vita's world renderer tracks camera-space data in its road mesh tables.
    # These two fields are consumed by the PC GL interpolation path.
    fields=re.sub(r'^\s*public (?:System\.Numerics\.Vector3 Camera|bool ScreenSpace);\n','\n',fields,flags=re.M)
    header=['#pragma once','#include "runtime.hpp"','namespace nfs4vita {',
            'struct PgxpValue '+cpp_types(fields.replace('public ',''))+';',
            'struct CpuPrecisionGuard { PgxpValue saved[34]; u32 general,special; CpuPrecisionGuard(); ~CpuPrecisionGuard(); };',
            'namespace PgxpGpu { void CacheVertex(int,int,const PgxpValue&); bool TryGetVertex(u32,u32,bool,PgxpValue&); void Reset(); }',
            'namespace PgxpGte { extern PgxpValue* fifo[3]; inline PgxpValue& screen(unsigned i){return *fifo[i];} void PushVertex(float,float,float,u32,int,float); u32 PackXy(int,int); bool TryNclip(int16_t,int16_t,int16_t,int16_t,int16_t,int16_t,double&); }',
            'namespace PgxpMemory { void Init(u32); void Free(); bool TryProjected(u32,u32,PgxpValue&); }','}']
    write(out/'precision.hpp','\n'.join(header)+'\n')
    parts.insert(0,'#include "projected_state.hpp"')
    wrappers=[]
    for cls in ('PgxpFlags','PgxpMemory','PgxpGte','PgxpCpu'):
        raw=(folder/('PgxpValue.cs' if cls=='PgxpFlags' else cls+'.cs')).read_text()
        s=raw.split('public static class '+cls,1)[1].strip()[1:-1]
        s=re.sub(r'static PgxpCpu\(\)\s*\{\s*Reset\(\);\s*\}','',s)
        if cls=='PgxpCpu':
            # The desktop simulation saves the CPU shadow across worker calls.
            # These Span helpers are not instructions of the translated game.
            s=re.sub(r'    public const int RegisterCount = 34;\s*'
                     r'public static void SaveRegisters\([^)]*\).*?'
                     r'public static void RestoreRegisters\([^)]*\).*?^    }', '', s, flags=re.S|re.M)
        s=s.replace('vs % vt','std::fmod(vs,vt)')
        s=re.sub(r'\s*\[MethodImpl\([^\n]+\]\s*','\n',s)
        s=s.replace('ref readonly var','const auto&')
        s=s.replace('ref var','auto&').replace(' = ref ',' = ').replace('return ref ','return ')
        s=s.replace('ref PgxpValue Data','PgxpValue& Data')
        s=re.sub(r'public static ref PgxpValue (Sxy\d) => ref (\w+);',r'PgxpValue& \1 = \2;',s)
        s=s.replace('public static uint ProjectionOwner { get; set; }','u32 ProjectionOwner;')
        s=s.replace('private static PgxpValue[] _shadow = [];','static std::vector<PgxpValue> _shadow;')
        s=s.replace('_shadow = new PgxpValue[(ramSize + MemoryMap.ScratchpadWindow) >> 2];',
                    '_shadow.assign((ramSize + 0x1000u) >> 2, {});')
        s=s.replace('_shadow = [];','std::vector<PgxpValue>().swap(_shadow);')
        s=s.replace('MemoryMap.ToPhysical(address)','(address & 0x1fffffffu)')
        s=s.replace('MemoryMap.ScratchpadBase','0x1f800000u').replace('MemoryMap.ScratchpadWindow','0x1000u')
        s=re.sub(r'private static readonly PgxpValue\[\] (\w+) = new PgxpValue\[(\d+)\];',r'static PgxpValue \1[\2];',s)
        s=re.sub(r'(\w+)\.Length',r'std::size(\1)',s)
        s=re.sub(r'\b(ref|in|out) (PgxpValue|int|float|double|ushort|uint|bool) (\w+)',
                 lambda m:('const ' if m[1]=='in' else '')+m[2]+'& '+m[3],s)
        s=re.sub(r'\b(ref|in|out) (?=(?:_|[a-z]|PgxpGte\.))','',s)
        s=s.replace('default(PgxpValue)','PgxpValue{}').replace('= default;','= {};')
        s=re.sub(r'\bsigned\b','is_signed',s)
        s=s.replace('dyHigh is 0 or -1','dyHigh == 0 || dyHigh == -1')
        s=s.replace('Math.Floor','std::floor').replace('Math.Abs','std::abs').replace('float.IsFinite','std::isfinite')
        for name,rep in (('ushort.MaxValue','65535'),('short.MaxValue','32767'),('short.MinValue','(-32768)')):
            s=s.replace(name,rep)
        s=s.replace('Pgxp.CpuTracking','Pgxp_CpuTracking').replace('Pgxp.MemoryTracking','Pgxp_MemoryTracking').replace('Pgxp.VertexCache','Pgxp_VertexCache')
        s=re.sub(r'\b(PgxpFlags|PgxpMemory|PgxpGte|PgxpGpu)\.',r'\1::',s)
        s=s.replace('private const ','constexpr ').replace('public const ','constexpr ')
        s=s.replace('private static ','static ').replace('public static ','')
        s=cpp_types(s)
        # ARMv7 provides native 32-bit floating point conversions. Use them for
        # the usual signed/unsigned half-word arithmetic while preserving the full
        # 64-bit conversion for products that span multiple 32-bit words.
        if cls=='PgxpFlags':
            s=s.replace('auto bits = (u32)(int64_t)(value * 65536.0);', """
        double scaled=value*65536.0;
        u32 bits;
        if(scaled>=0.0&&scaled<4294967296.0)bits=static_cast<u32>(scaled);
        else if(scaled<0.0&&scaled>-4294967296.0)bits=0u-static_cast<u32>(-scaled);
        else bits=static_cast<u32>(static_cast<int64_t>(scaled));""")
        if cls=='PgxpGte':
            s=re.sub(r'^\s*_sxy2\.(?:Camera|ScreenSpace) = [^;]+;\n','\n',s,flags=re.M)
            # Projected FIFO registers are copied to the separately writable
            # COP2 data bank only when that independent copy is actually used.
            s=s.replace('static PgxpValue _data[32];','''static PgxpValue _data[32];
    static unsigned pending_screen;
    // Integer COP2 inputs are commonly overwritten again before any precision
    // consumer reads them. Record the architectural value without expanding it.
    static unsigned pending_scalar;
    static u32 scalar_bits[32];
    static void MaterializeScalar(unsigned reg) {
        _data[reg]={};
        PgxpFlags::SetValue(_data[reg],scalar_bits[reg]);
        pending_scalar&=~(1u<<reg);
    }
    static const PgxpValue& PeekData(int reg) {
        reg&=31;
        if(pending_scalar&(1u<<reg))MaterializeScalar(reg);
        if(!(pending_screen&(1u<<reg)))return _data[reg];
        return reg==12?_sxy0:reg==13?_sxy1:_sxy2;
    }''')
            needle='for (auto i = 0; i < std::size(_data); i++) _data[i].Flags = PgxpFlags::None;'
            assert s.count(needle)==1
            s=s.replace(needle,'''for(unsigned bits=pending_scalar;bits;bits&=bits-1)MaterializeScalar(__builtin_ctz(bits));
        '''+needle)
            original='return _data[reg & 31];'
            assert original in s
            s=s.replace(original,'''reg&=31;
        const unsigned bit=1u<<reg;
        if(pending_scalar&bit)MaterializeScalar(reg);
        if(pending_screen&bit){_data[reg]=PeekData(reg);pending_screen&=~bit;}
        return _data[reg];''')
            s,n=re.subn(r'_data\[12\] = _sxy0;\s*_data\[13\] = _sxy1;\s*_data\[14\] = _sxy2;\s*_data\[15\] = _sxy2;', 'pending_screen=0xf000;',s)
            assert n==1
            s=s.replace('_sxy2.SurfaceDecal = _data[14].SurfaceDecal = _data[15].SurfaceDecal = true;', '''_sxy2.SurfaceDecal=true;
        for(int reg=14;reg<=15;++reg)if(!(pending_screen&(1u<<reg))){
            _data[reg].SurfaceDecal=true;_data[reg].WorldDepthBias=bias;
        }''').replace('_data[14].WorldDepthBias = _data[15].WorldDepthBias = bias;', '')
            s+='''\n    const PgxpValue& ValidatedData(int reg,u32 value) {
        const auto& source=PeekData(reg);
        if(source.Value==value)return source;
        auto& writable=Data(reg);PgxpFlags::Validate(writable,value);return writable;
    }\n'''
            s+='''
#ifdef NFS4_DIRECT_DRAWS
    void advance_overwritten_quads(unsigned quads){
        static_assert(!Pgxp_VertexCache);
        _count+=4u*quads;
        // Four FIFO pushes rotate three slots by one. The following full
        // quad replaces all slot contents before the next possible observer.
        for(unsigned i=quads%3;i;--i){
            auto* next=fifo[0];fifo[0]=fifo[1];fifo[1]=fifo[2];fifo[2]=next;
        }
    }
#endif
'''
            # A projection advances three 48-byte values. Rotate their storage
            # instead. Writable COP2 aliases are still independently materialized.
            s,n=re.subn(r'static PgxpValue _sxy0;\s*static PgxpValue _sxy1;\s*static PgxpValue _sxy2;',
                        'static PgxpValue storage[3];\n    PgxpValue* fifo[3]={storage,storage+1,storage+2};',s)
            assert n==1
            s,n=re.subn(r'PgxpValue& Sxy([012]) = _sxy\1;', '',s)
            assert n==3
            s,n=re.subn(r'_sxy0 = _sxy1;\s*_sxy1 = _sxy2;', 'auto* next=fifo[0];fifo[0]=fifo[1];fifo[1]=fifo[2];fifo[2]=next;',s)
            assert n==1
            s=re.sub(r'\b_sxy([012])\b',r'screen(\1)',s)
        if cls=='PgxpCpu':
            s,n=re.subn(r'auto& src = PgxpGte::Data\((rd|rt)\);\s*PgxpFlags::Validate\(src, value\);',r'const auto& src=PgxpGte::ValidatedData(\1,value);',s)
            assert n==2
        if cls=='PgxpMemory':
            def insert(statement,code):
                nonlocal s
                if statement not in s:raise ValueError(statement)
                s=s.replace(statement,'#ifdef NFS4_PROJECTED_PRECISION\n        '+code+'\n#endif\n        '+statement,1)
            insert('_shadow.assign(', 'projection_tags::words.fill(0); projection_tags::regs={};')
            insert('slot = value;', 'projection_tags::word(address) = value.Transform > 0 || ((value.Flags & 0x10000) && value.Z>0);')
            insert('auto srcValid', 'auto& marker=projection_tags::word(address); if(!marker)slot={}; marker |= src.Transform>0 || ((src.Flags & 0x10000) && src.Z>0);')
            # A scalar half-store can retire the last projected lane of this
            # word. Preserve independently valid fractional lanes and depth.
            fragment='if ((src.Flags & PgxpFlags::Valid2) == 0) return;'
            assert s.count(fragment)==1
            s=s.replace(fragment,'''if ((src.Flags & PgxpFlags::Valid2) == 0) {
#ifdef NFS4_PROJECTED_PRECISION
            marker=slot.Transform!=0 ||
                   ((slot.Flags&PgxpFlags::Valid0) && slot.X!=float(int16_t(slot.Value))) ||
                   ((slot.Flags&PgxpFlags::Valid1) && slot.Y!=float(int16_t(slot.Value>>16)));
#endif
            return;
        }''')
            insert('slot.Flags = PgxpFlags::None;', 'projection_tags::word(address)=0;')
            insert('vertex = _shadow[Index(address)];', 'if(!projection_tags::word(address))return false;')
        # The C# methods can reference later definitions.
        methods=re.findall(r'^\s*((?:static )?[\w&]+ \w+\([^)]*\))\s*\{',s,re.M)
        prototypes=[re.sub(r'\s*=\s*0(?=[,)])','',m)+';' for m in methods]
        parts.extend(['namespace '+cls+' {',*prototypes,s,'}'])
        if cls=='PgxpCpu':
            parts.append('namespace { struct ResetPrecision { ResetPrecision(){ PgxpCpu::Reset(); } } initialize_precision; }')
            for method in methods:
                if method.startswith('static '): continue
                result,name,args=re.fullmatch(r'(\w+) (\w+)\((.*?)\)',method,re.S).groups()
                argnames=[a.strip().split()[-1] for a in args.split(',') if a.strip()]
                wrappers.append((name,args,argnames))
                parts.append(f'{result} PgxpCpu_{name}({args}) {{ return PgxpCpu::{name}('+', '.join(argnames)+'); }')
    generate_projected_cpu(out,wrappers)
    parts.append('''static PgxpValue& cpu_shadow(unsigned i){
    return i<32?PgxpCpu::_gpr[i]:i==32?PgxpCpu::_hi:PgxpCpu::_lo;
}
template<class F> static void visit_precise(u32 general,u32 special,F visit){
    for(u32 bits=general;bits;bits&=bits-1)visit(unsigned(__builtin_ctz(bits)));
    if(special&1)visit(32u);
    if(special&2)visit(33u);
}
CpuPrecisionGuard::CpuPrecisionGuard(){
#ifdef NFS4_PROJECTED_PRECISION
    general=projection_tags::regs.general;special=projection_tags::regs.special;
    visit_precise(general,special,[&](unsigned i){saved[i]=cpu_shadow(i);});
#else
    for(unsigned i=0;i<34;++i)saved[i]=cpu_shadow(i);
#endif
}
CpuPrecisionGuard::~CpuPrecisionGuard(){
#ifdef NFS4_PROJECTED_PRECISION
    projection_tags::regs={general,special};
    visit_precise(general,special,[&](unsigned i){cpu_shadow(i)=saved[i];});
#else
    for(unsigned i=0;i<34;++i)cpu_shadow(i)=saved[i];
#endif
}''')
    parts.append('''namespace PgxpMemory {
void correct_road_corner(u32 address,u32 packed,const geometry::Vec3& xyz,int transform,float scale,float bias){
    if(!Pgxp_MemoryTracking||_shadow.empty())return;
    auto& v=_shadow[Index(address)];
#ifdef NFS4_PROJECTED_PRECISION
    auto& tag=projection_tags::word(address);
    if(!tag)v.Count=0;
    tag=transform>0||xyz.Z>0;
#endif
    v.X=xyz.X;v.Y=xyz.Y;v.Z=xyz.Z;v.WorldDepthScale=scale;v.WorldDepthBias=bias;
    v.Transform=transform;v.DepthOwner=0;v.SurfaceDecal=bias!=0;
    v.ProjectedWord=v.Value=packed;v.Flags=0x01010101;
}
const PgxpValue* projected_vertex(u32 address,u32 packed){
    if(!Pgxp_MemoryTracking||_shadow.empty()||!projection_tags::word(address))return nullptr;
    const auto& v=_shadow[Index(address)];
    if(v.ProjectedWord!=packed||v.Value!=packed||v.Transform<=0||(v.Flags&0x10101)!=0x10101||
       !(v.Z>0)||!std::isfinite(v.X)||!std::isfinite(v.Y)||!std::isfinite(v.Z))return nullptr;
    return &v;
}
bool integer_half(u32 address,int16_t integer) {
    if(!projection_tags::word(address))return true;
    const auto& value=_shadow[Index(address)];
    const bool high=(address&2)!=0;
    // LoadHalf consumes one XY lane. A partial store can leave a fractional
    // value in the other lane, or an invalid depth left by an older vertex.
    if(value.Transform!=0 || (value.Flags&PgxpFlags::Valid2))return false;
    const auto lane=high?PgxpFlags::Valid1:PgxpFlags::Valid0;
    const auto bits=u16(high?value.Value>>16:value.Value);
    return (value.Flags&lane) && bits==u16(integer) && (high?value.Y:value.X)==float(integer);
}
}''')
    parts.append("""bool read_fifo_triangle(u32 (&xy)[3]){
    if((PgxpGte::pending_screen&0x7000u)!=0x7000u||PgxpMemory::_shadow.empty())return false;
    for(unsigned i=0;i<3;++i)xy[i]=Gte_Read(12+i);
    for(unsigned i=0;i<3;++i)if(PgxpGte::screen(i).Value!=xy[i])return false;
    return true;
}
void tag_fifo_triangle(u32 address,unsigned stride){
    auto* slots=&PgxpMemory::_shadow[PgxpMemory::Index(address)];
    auto* tags=&projection_tags::word(address);
    for(unsigned i=0;i<3;++i){
        const auto& vertex=PgxpGte::screen(i);
        const bool precise=vertex.Transform>0||((vertex.Flags&0x10000)&&vertex.Z>0);
        tags[i*(stride/4)]=precise;
        if(precise)slots[i*(stride/4)]=vertex;
    }
}
bool store_fifo_triangle(Memory& m,u32 address,unsigned stride){
    if((address&3)||(stride!=4&&stride!=8&&stride!=12))return false;
    u32 xy[3];
    if(!read_fifo_triangle(xy))return false;
    auto* target=m.mapped_span(address,2*stride+4,true);
    if(!target)return false;
    for(unsigned i=0;i<3;++i)std::memcpy(target+i*stride,xy+i,4);
    tag_fifo_triangle(address,stride);
    return true;
}
""")
    parts.append('''// Transfer the four projected stack vertices to the real GT4. The
// guest loads all four registers before writing any packet words.
bool capture_road_positions(Cpu& c,Memory& m,RoadQuadPositions& p,u8* destination){
    const u32 src=c.SP+0x40,dst=c.S1+8;
    if(((src|dst)&3)||PgxpMemory::_shadow.empty())return false;
    const auto* positions=m.mapped_span(src,16,false);
    auto* packet=destination?destination+8:m.mapped_span(dst,40,true);
    if(!positions||!packet)return false;
    const auto a=uintptr_t(positions),b=uintptr_t(packet);
    if(a<b+40&&b<a+16)return false;
    const auto* meta=&PgxpMemory::_shadow[PgxpMemory::Index(src)];
    const auto* tags=&projection_tags::word(src);
    p.destination=packet;p.source_address=src;p.destination_address=dst;p.precise=0;
    std::memcpy(p.xy,positions,16);
    for(unsigned k=0;k<4;++k)if(tags[k]){
        if(meta[k].Value!=p.xy[k])return false;
        p.precise|=1u<<k;
    }
    return true;
}
void apply_road_positions(Cpu& c,const RoadQuadPositions& p,DrawPacket* packet){
    const auto* meta=&PgxpMemory::_shadow[PgxpMemory::Index(p.source_address)];
    auto* out=&PgxpMemory::_shadow[PgxpMemory::Index(p.destination_address)];
    auto* out_tags=&projection_tags::word(p.destination_address);
    u32 mask=0;
    constexpr unsigned order[]={0,1,3,2};
    for(unsigned j=0;j<4;++j){
        const unsigned k=order[j];
        if(packet)packet->vertex[j].xy=p.xy[k];
        else std::memcpy(p.destination+j*12,p.xy+k,4);
        if(p.precise&(1u<<k)){
            const auto& v=meta[k];PgxpCpu::_gpr[2+j]=v;out[j*3]=v;
            mask|=1u<<(2+j);out_tags[j*3]=v.Transform>0||((v.Flags&0x10000)&&v.Z>0);
        }else out_tags[j*3]=0;
    }
    c.V0=p.xy[0];c.V1=p.xy[1];c.A0=p.xy[3];c.A1=p.xy[2];
    projection_tags::regs.general=(projection_tags::regs.general&~0x3cu)|mask;
}
bool copy_road_positions(Cpu& c,Memory& m){
    RoadQuadPositions positions;
    if(!capture_road_positions(c,m,positions))return false;
    apply_road_positions(c,positions,nullptr);
    return true;
}''')
    parts.append('''namespace projection_tags {
void set_vertex_words(const u32 (&words)[6]){
    std::memcpy(PgxpGte::scalar_bits,words,sizeof(words));
    PgxpGte::pending_scalar|=63;
}
void scalar(int reg,u32 bits) {
    if(!reg)return;
    auto& value=PgxpCpu::_gpr[reg];
    value={};
    PgxpFlags::SetValue(value,bits);
}
bool coprocessor_precise(int reg) {
    if(PgxpGte::pending_scalar&(1u<<(reg&31)))return false;
    const auto& value=PgxpGte::PeekData(reg);
    return value.Transform>0 || ((value.Flags&0x10000)&&value.Z>0);
}
void clear_coprocessor(int reg,u32 bits) {
    reg&=31;
    if(reg<12||reg>15){
        PgxpGte::pending_scalar|=1u<<reg;PgxpGte::scalar_bits[reg]=bits;
        return;
    }
    auto& value=PgxpGte::Data(reg);
    value={};
    PgxpFlags::SetValue(value,bits);
}
}''')
    parts.append('}')
    path=out/'precision.cpp'
    write(path,'\n'.join(parts)+'\n')
    return path
