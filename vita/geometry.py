"""Translate the PC geometry unit, including its subpixel projection and transform history."""
import re
from translate import RUNTIME, cpp_types, write


def generate(out):
    s = (RUNTIME / 'Hardware/Gte.cs').read_text().split('public static class Gte',1)[1].strip()[1:-1]
    # Game code uses the fixed-point operations with the PC PGXP projection hook.
    # The separate float-only helper API has no callers in the generated overlays.
    s = re.sub(r'public readonly record struct FloatVertex.*?(?=private const int SnapshotSlots)', '', s, flags=re.S)
    s = re.sub(r'    internal static System\.Numerics\.Vector3 ProjectionFor\(int serial\)\s*\{[^{}]*\}\n', '', s)
    s = re.sub(r'(public static void Rtps\(int sf, bool lm, float worldScale = 0\))\s*=>\s*([^;]+);',
               r'\1 { \2; }',s)
    s = re.sub(r'private static readonly (\w+)\[\] (\w+) = new \w+\[([^]]+)\];',r'static \1 \2[\3];',s)
    s = re.sub(r'public static int TransformSerial\s*\{\s*get\s*(\{.*?return _snapSerial;\s*\})\s*\}',
               r'public static int TransformSerial() \1',s,flags=re.S)
    s = re.sub(r'Span<(\w+)>',r'\1*',s)
    s = s.replace('private static readonly byte[] Unr = BuildUnr();','')
    needle='var div = Divide(H, SZ[3]);'
    assert s.count(needle)==1
    s=s.replace(needle,needle+' projection_divisor=div;')
    s = s.replace('private static byte[] BuildUnr()','static std::array<u8,257> BuildUnr()')
    s = s.replace('var t = new byte[0x101];','std::array<u8,257> t{};')
    s = s.replace('private static void Flag', 'static const auto Unr=BuildUnr();\n    private static void Flag')
    s = s.replace('short[] mx','const short* mx')
    s = s.replace('public static System.Numerics.Vector3 ProjectedCamera { get; private set; }',
                  'Vec3 ProjectedCamera;')
    s = s.replace('public static double ProjectedCameraY { get; private set; }','double ProjectedCameraY;')
    s = s.replace('ProjectedCamera = new(','ProjectedCamera = Vec3(')
    s = s.replace('Vec3((float)(xAcc / 4096.0), (float)ProjectedCameraY, (float)z);',
                  'Vec3{(float)(xAcc / 4096.0), (float)ProjectedCameraY, (float)z};')
    # ARMv7 VFP converts 32-bit integers directly. Widen the signed high and
    # unsigned low words only for accumulators outside that common range.
    s=s.replace('ProjectedCameraY = yAcc / 4096.0;', '''auto as_double = [](int64_t value) {
            const auto low=static_cast<int32_t>(value);
            if(value==low)return static_cast<double>(low);
            return static_cast<double>(static_cast<int32_t>(value>>32))*4294967296.0+
                   static_cast<double>(static_cast<uint32_t>(value));
        };
        const double camera_x=as_double(xAcc),camera_y=as_double(yAcc);
        ProjectedCameraY = camera_y / 4096.0;''')
    s=s.replace('var z = zAcc *','var z = as_double(zAcc) *')
    s=s.replace('(float)(xAcc / 4096.0)','(float)(camera_x / 4096.0)')
    s=s.replace('Math.Clamp(xAcc * unit','Math.Clamp(camera_x * unit')
    s=s.replace('Math.Clamp(yAcc * unit','Math.Clamp(camera_y * unit')
    s=s.replace('double unit = 1.0 / (1 << shift);','double unit = shift==12 ? 1.0/4096.0 : 1.0 / (1 << shift);')
    s = s.replace('reg is 24 or 25 or 26','(reg >= 24 && reg <= 26)')
    s = s.replace('Pgxp.Pgxp.CullingCorrection','Pgxp_Enabled && Pgxp_Culling')
    s = s.replace('if (Pgxp_Enabled && Pgxp_Culling','double precise;\n        if (Pgxp_Enabled && Pgxp_Culling')
    s = s.replace('Pgxp.Pgxp.Enabled','Pgxp_Enabled').replace('Pgxp.PgxpGte.','PgxpGte::')
    # Vita uses the precision build flag for the native projection path.
    projection = '        PushPrecise(m1,'
    if s.count(projection) != 1:
        raise ValueError('Geometry projection call changed')
    s = s.replace(projection, '        if (Pgxp_Enabled)\n    ' + projection)
    s = s.replace('out var precise','precise').replace('TransformSerial, worldScale','TransformSerial(), worldScale')
    s = s.replace('System.Numerics.BitOperations.LeadingZeroCount','__builtin_clz')
    s = s.replace('short.MinValue','(-32768)').replace('short.MaxValue','32767')
    s = s.replace('Math.Clamp','clamp_value').replace('Math.Min','std::min').replace('Math.Max','std::max')
    s = s.replace('case 29:\n                var r','case 29: {\n                var r')
    s = s.replace('case 30: return LZCS;', '} case 30: return LZCS;')
    s = s.replace('case 30:\n                LZCS', 'case 30: {\n                LZCS')
    s = s.replace('case 31: break;', '} case 31: break;')
    s = re.sub(r'\[MethodImpl\([^\n]+\]\s*','',s)
    s = re.sub(r'(?<=[\dA-F])U?L\b', lambda m: 'ULL' if m[0]=='UL' else 'LL',s)
    s = s.replace('private const ', 'constexpr ').replace('private static ','static ').replace('public static ','')
    s = cpp_types(s)
    methods = re.findall(r'^\s*((?:static )?[\w:&<>*,]+ \w+\([^)]*\))\s*\{',s,re.M)
    # Preserve the default worldScale for calls inside the ported GTE implementation.
    declarations = [m+';' for m in methods]
    s = s.replace('float worldScale = 0','float worldScale')
    calls = re.findall(r'^\w+ Gte_(\w+)\(([^()]*)\);', (out/'game.hpp').read_text(),re.M)
    wrappers = []
    for name,declared in calls:
        proto = next(m for m in methods if ' '+name+'(' in m and m.count(',')==declared.count(','))
        ret, args = proto.split(' '+name+'(')
        args = args[:-1].replace(' = 0','')
        inputs = ', '.join(a.split()[-1] for a in args.split(',') if a)
        method={'Rtpt':'MeshRtpt','Dpcs':'MeshDpcs','Dpct':'MeshDpct'}.get(name,name)
        wrappers.append(f'{ret} Gte_{name}({args}) {{ return geometry::{method}({inputs}); }}')
    header = ['#include "game.hpp"','#include "platform.hpp"','#include "precision.hpp"','#include "projection.hpp"','#include "road_mesh.hpp"','#include "projected_state.hpp"','#include <algorithm>','#include <array>','#include <atomic>',
              'namespace nfs4vita {','unsigned available_model_iterations(unsigned); void consume_model_iterations(unsigned);','bool Pgxp_Culling=true;', 'namespace geometry {','static u32 projection_divisor;',
              'template<class V,class L,class H> V clamp_value(V v,L l,H h){return std::clamp(v,V(l),V(h));}']
    # The reciprocal is also used by the native vertex preparation worker.
    start=s.index('        auto z = Clz16(sz3);')
    end=s.index('    }',start)
    if 'n * d + 0x8000' not in s[start:end] or 'Flag(17);' not in s[start-155:start]:
        raise ValueError('Geometry division normalization changed')
    s=s[:start]+'        return projection_quotient(h,sz3,Unr);\n'+s[end:]
    header.insert(0,'#include "projection_divide.hpp"')
    target = out/'geometry.cpp'
    wide_corner='''#ifdef NFS4_WIDE_MESH_PROJECTION
void project_wide_mesh_vertex(float scale,int x,int y,int z){Rtps(12,false,scale,x,y,z);}
#endif'''
    write(target,'\n'.join([*header,*declarations,s,wide_corner,'#include "track_projection.hpp"','}',*wrappers,'}'])+'\n')
    return target
