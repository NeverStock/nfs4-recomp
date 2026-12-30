"""Lower the existing PC motion decoder and its game-facing SDK callbacks."""
import re
from translate import RUNTIME,cpp_types,write

def generate(out):
    s=(RUNTIME/'Hardware/Mdec.cs').read_text().split('public sealed class Mdec',1)[1].strip()
    s=re.sub(r'private static readonly (\w+)\[\] (\w+) =',r'inline static constexpr \1 \2[] =',s)
    s=re.sub(r'unchecked\(\(short\)(\w+)\)',r'(short)\1',s)
    s=re.sub(r'private readonly (\w+)\[\] (\w+) = new \w+\[(\d+)\];',r'\1 \2[\3]{};',s)
    s=re.sub(r'private readonly List<(\w+)> (\w+) = new\(\);',r'std::vector<\1> \2;',s)
    s=s.replace('private readonly Queue<uint> _out = new();','movie_decode::Output _out;\n    movie_decode::Transform transform;')
    s=s.replace('private enum Mode','enum class Mode').replace('Scale\n    }','Scale\n    };')
    s=s.replace('Mode.','Mode::').replace('public bool OutEmpty => _out.Count == 0;','bool OutEmpty(){return _out.empty();}')
    s=s.replace('_out.Dequeue()', '_out.pop()')
    s=s.replace('Array.Copy(DefaultScale, _scale, 64);','std::copy_n(DefaultScale,64,_scale);')
    s=s.replace('Array.Clear(block);','std::fill_n(block,64,0);')
    s=re.sub(r'Log\.Mdec\(\s*\$"[^"]*"\);','',s)
    s=s.replace('.Clear()','.clear()').replace('.Add(','.push_back(').replace('.Enqueue(','.push_back(').replace('.Count','.size()')
    s=re.sub(r'Span<(\w+)> (\w+) = stackalloc \w+\[([\d *]+)\];',r'\1 \2[\3];',s)
    s=s.replace('PackBytes(ReadOnlySpan<byte> bytes)','PackBytes(byte[] bytes)')
    s=s.replace('var bytes = new byte[_depth == 0 ? 32 : 64];','byte bytes[64]{};')
    s=re.sub(r'var (\w+) = new (\w+)\[([\d *]+)\];',r'\2 \1[\3]{};',s)
    s=s.replace('PackBytes(bytes);','PackBytes(bytes,sizeof(bytes));',1)
    s=s.replace('PackBytes(bytes);','PackBytes(bytes,_depth==0?32:64);')
    s=s.replace('PackBytes(byte[] bytes)','PackBytes(byte* bytes,int length)').replace('bytes.Length','length')
    s=re.sub(r'(\w+)\[\] (\w+)',r'\1* \2',s)
    s=s.replace('Math.Clamp','std::clamp').replace('Math.Round','std::nearbyint')
    s=s.replace('private ','').replace('public ','')
    s=s.replace('void DecodeAll()\n    {','''void DecodeAll()
    {
#if defined(__vita__) && defined(NFS4_DIRECT_DRAWS)
        front_profile::Timer timer(front_profile::decode_us);
        if(front_profile::mode)++front_profile::decoded;
#endif
        transform.prepare(_scale);
        _out.compact();''')
    # Keep command parsing and block decoding shared with the PC player.
    start=s.index('void IdctCore(')
    end=s.index('void PushColor(', start)
    s=s[:start]+'''void IdctCore(int* block){transform.idct(block);}
    void YuvToRgb(int* cr,int* cb,int* y,int xx,int yy,byte* dst){
        movie_decode::convert(cr,cb,y,xx,yy,dst,_signed);
    }
    '''+s[end:]
    parts=['#include "game.hpp"','#include "frontend_profile.hpp"','#include <algorithm>','#include <cmath>','#include "movie_decode.hpp"','#include <vector>',
           'namespace nfs4vita {','struct Mdec '+cpp_types(s)+';','static Mdec decoder{};',
           'u32 mdec_read(bool status){return status?decoder.ReadStatus():decoder.ReadData();}',
           'void mdec_write(bool control,u32 v){if(control)decoder.WriteControl(v);else decoder.Write0(v);}']
    lib=(RUNTIME/'sdk/LibPress.cs').read_text().split('public static class LibPress',1)[1].strip()[1:-1]
    lib=lib.replace('var mdec = Runtime.Mdec;','auto& mdec=decoder;')
    lib=re.sub(r'if \(mdec == null\)(?: return;|\s*\{[^}]*\})','',lib)
    lib=lib.replace('private static ','static ').replace('public static void ','void LibPress_')
    lib=lib.replace('Dispatcher.Call(', 'Dispatcher_Call(').replace('c.Snapshot()','c').replace('c.Restore(snap);','c=snap;')
    lib=lib.replace('try','').replace('finally','')
    lib=cpp_types(lib)
    slow='for (auto i = 0u; i < words; i++) m.WriteU32(dst + i * 4u, mdec.ReadData());'
    if slow not in lib: raise ValueError('DecDCTout loop changed')
    lib=lib.replace(slow,'''if (words > 0x80000 || !mdec._out.transfer(m.mapped_span(dst,words*4,true),words))
            '''+slow)
    parts.extend([lib,'}'])
    path=out/'movie.cpp'
    write(path,'\n'.join(parts)+'\n')
    return path
