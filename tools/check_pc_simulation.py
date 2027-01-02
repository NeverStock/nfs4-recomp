"""Generate the reference bodies from the untouched game methods for check_pc_runtime.ps1."""
from pathlib import Path
import sys
import re
sys.path.insert(0, str(Path(__file__).resolve().parent))
from desktop_simulation import HEADER, KERNELS, CALL

root = Path(__file__).resolve().parent.parent
src = (root / 'generated/nfs4.cs').read_text(encoding='utf-8-sig')
methods = dict(HEADER.findall(src))
# LAN instrumentation is injected after native simulation generation. Require
# the exact prologue in these methods and check the native call after it.
LAN_PROLOGUES = {
    'Stats_TrackEndGame__Fv': 'if (Nfs4Port.Lan.FinishPursuit(c, m)) return;',
    'SetupBlockadeElements__15AIHigh_BasicCopP10blockade_t': 'Nfs4Port.Lan.Step(Nfs4Port.Lan.Hook.Blockade, m, c.A1);',
    'func_800644B4': 'if (Nfs4Port.Lan.RemotePursuit()) return;',
    'HandleCops__13AIHigh_Player': 'if (Nfs4Port.Lan.RemotePursuit()) return;',
    'Newton_CheckForSpikeBelts__FP13BO_tNewtonObj': 'if (Nfs4Port.Lan.RemotePursuit()) return;',
    'HighExecute__14AIHigh_Traffic': 'if (Nfs4Port.Lan.RemoteTraffic(m.ReadU32(c.A0))) return;',
    'AIPhysic_Main__FP8Car_tObj': 'if (Nfs4Port.Lan.RemoteTraffic(c.A0)) return;',
    'Control_Human__FP8Car_tObj': 'if (Nfs4Port.Lan.Input(m, c.A0)) return;',
    'Cars_InitializeCarTablesFlagsAndCounters__FP8Car_tObj': 'Nfs4Port.Lan.Step(Nfs4Port.Lan.Hook.Car, m, c.A0);',
    'Cars_CleanUp__Fv': 'Nfs4Port.Lan.Step(Nfs4Port.Lan.Hook.Cleanup, m, c.A0);',
    'Physics_RampCarControlValues__FP8Car_tObj': 'Nfs4Port.Lan.Step(Nfs4Port.Lan.Hook.Controls, m, c.A0);',
    'Collide_DoObjectObjectCollision__FP13BO_tNewtonObjT0P8coorddefT2': 'Nfs4Port.Lan.Pair(m, c.A0, c.A1, true);',
    'Collide_CheckForCollisionBetween__FP13BO_tNewtonObjT0':
        'if (Nfs4Port.Lan.Pair(m, c.A0, c.A1, false)) { c.V0 = 0; return; }',
}

# Compare the actual address and width of every data reference to the
# unmodified program, independently of the native field selection logic.
def check_records():
    from desktop_simulation import simulation_modules
    generated = (root / 'generated/DesktopSimulation.cs').read_text(encoding='utf-8-sig')
    bodies = dict(re.findall(r'    private static void Sim_(\w+)\(CpuContext c, IMemory m\)\n    \{\n(.*?)\n    }', generated, re.S))
    fields = {}
    for record, layout in re.findall(r'internal struct (\w+)Record\n\{(.*?)\n}', generated, re.S):
        for off, typ, field in re.findall(r'\[FieldOffset\((0x\w+)\)\] public (\w+) (\w+);', layout):
            fields[record+'_'+field] = (int(off,16), {'uint':32, 'ushort':16, 'byte':8}[typ])
    total = 0
    for name in simulation_modules(list(methods)):
        original = methods[name]
        if not re.search(r'\b(?:mem|m)\.\w+', original):
            continue
        actual = bodies.pop(name)
        entry = CALL % name
        if name in LAN_PROLOGUES:
            entry = f'#if NFS4_DESKTOP_RENDERER\n        {LAN_PROLOGUES[name]}\n#endif\n' + entry
        if not original.startswith(entry) or re.search(r'\b(?:mem|m)\.', actual):
            raise ValueError(f'Missing native entry or unconverted access in {name}')

        def expand(match):
            action, key, base, sign, page = match.groups()
            offset, width = fields[key]
            offset += (-1 if sign == '-' else 1) * int(page or '0', 16)
            if offset:
                base = f'({base} {"+" if offset>0 else "-"} 0x{abs(offset):X}u)'
            return f'mem.{action}U{width}({base}'

        restored = re.sub(r'SimulationState\.(Read|Write)(\w+_\w+)\(mem, (c\.\w+)(?: ([+-]) 0x([a-f0-9]+)u)?', expand, actual)
        restored = re.sub(r'SimulationState\.((?:Read|Write)Word(?:Left|Right))\(mem, ', r'mem.\1(', restored)
        refs = lambda code: [line for line in code.splitlines() if 'mem.' in line]
        if refs(original) != refs(restored) or 'SimulationState.' in restored:
            raise ValueError('Native reference mismatch in ' + name)
        total += len(refs(original))
    if bodies:
        raise ValueError('Unexpected native functions: ' + str(list(bodies)))
    print(f'Checked addresses, widths and values at {total} simulation sites, {len(fields)} typed fields')


check_records()

refs, tests = [], []
for name, (kernel, first, last, _) in KERNELS.items():
    body = methods[name].removeprefix(CALL % name).splitlines()
    block = '\n'.join(body[first:last])
    labels = set(re.findall(r'goto (L\w+);', block)) - set(re.findall(r'(L\w+): ;', block))
    for label in sorted(labels):
        block += f'\n        {label}: ;'
    refs.append('    static void Ref' + kernel + '(CpuContext c, PSMemory mem) { IMemory m = mem;\n' + block + '\n    }')
    tests.append(f'        Compare("{kernel}", Ref{kernel});')

code = r'''
using System;
using System.Reflection;
using RecompOne.Runtime.Context;
using RecompOne.Runtime.Memory;
using RecompOne.Runtime.Pgxp;
using nfs4_nfs4 = Recompiled.nfs4_nfs4;
static class VerifySimulation {
    const uint a=0x80040000, b=0x80044000, sp=0x801fc000, gp=0x800c0000;
    static PSMemory x = new(), y = new();
    static Random rng = new(483);
    static uint Next() => (uint)rng.NextInt64(0x100000000L);
    static void Put(uint address,uint v) { x.WriteU32(address,v); y.WriteU32(address,v); }
    static void Fill(uint address,int bytes) { for(uint j=0;j<bytes;j+=4) Put(address+j,Next()); }
    static bool Same(uint address,int bytes) => x.Ram.Slice((int)(address & 0x1fffffff), bytes)
        .SequenceEqual(y.Ram.Slice((int)(address & 0x1fffffff), bytes));
    static void Compare(string name, Action<CpuContext,PSMemory> reference) {
        var type=typeof(nfs4_nfs4).Assembly.GetType("Nfs4Port.DesktopVehicles",true);
        var fast=type.GetMethod(name).CreateDelegate<Func<CpuContext,PSMemory,bool>>();
        if(name=="PartTransform") {
            // Unsupported destinations must fall back before any stack write.
            foreach(uint dest in new uint[]{sp+28, b+1, 0x1f801234, 0x801ffffc}) {
                var probe=new CpuContext{SP=sp+56,A0=a,A1=b,A2=dest,S0=1234};
                var snapshot=probe.Snapshot();
                if(fast(probe,y)||!probe.Snapshot().Equals(snapshot)||!Same(sp,56))
                    throw new Exception("Part transform modified state on fallback");
            }
        }
        for(int i=0;i<4096;i++) {
            var c=new CpuContext{SP=sp,GP=gp,A0=a,A1=Next(),A2=Next(),A3=Next(),V0=Next(),V1=Next(),
                S0=a,S1=a,S2=a,S3=b,S4=a,S5=Next(),S7=Next(),FP=Next(),HI=Next(),LO=Next(),RA=Next(),T7=Next()};
            Fill(a+0x90,0x110); Fill(b+0x90,0x110); Fill(sp,0xa0);
            bool scratch = i%2==1;
            if(scratch) {
                c.SP=0x1f800200;
                Fill(c.SP,0x1c0);
            }
            switch(name) {
                case "PartTransform":
                    c.SP+=56;
                    c.A0=a+0x90;
                    c.A1=a+0xb0;
                    c.A2=i%3==0?c.A0:b+0xb0;
                    if (i%7==1) c.A1=0x1f800280;
                    if (i%5==2) c.A2=0x1f800310;
                    break;
                case "Gravity": c.S5=0x4800; break;
                case "CollisionAxes": c.A1=0x80140000; Fill(0x8013f310,36); break;
                case "Overlapping": c.S0=b; if ((i&1)==0) { Put(b+0x140,100); Put(a+0x140,100);
                    for (uint j=0xa0;j<=0xa8;j+=4) Put(b+j,x.ReadU32(a+j)+(i%4==0 ? 200u:199u)); } break;
                case "Steer": Put(gp+0x50, i%3==0 ? Next() : (uint)(i%6)); Put(a+0x558,Next()); Put(a+0x574,Next());
                    Put(a+0x718, i%4==0 ? x.ReadU32(a+0x558) : Next()); break;
                case "TireLimit": c.S1=scratch?c.SP+0x30:b; c.S0=0; Put(c.S1, i%5==0?0:Next()); Put(c.S1+0x18,Next());
                    Put(a+0x440,(uint)(i%7)<<16); Put(gp+0xd9c,i%3==0?16384u:16385u); break;
                case "Direction": Fill(a+0x550,0x20); Put(a+0x260,Next()); Put(0x801144a4,Next()); break;
                case "ChooseLane": Fill(0x8010d97c,20); Put(a+0x6c4,(uint)(i%18)-2);
                    if(i%4==0) {Put(0x8010d97c,100); Put(0x8010d980,100); Put(0x8010d984,100);} break;
            }
            if(i%11==0) { Put(a+0x114,0x18000); Put(a+0x118,0xfffe8000); Put(a+0x11c,0x80000000); }
            var d = new CpuContext();
            d.Restore(c.Snapshot());
            reference(c,x);
            if(!fast(d,y))throw new Exception(name+" unexpected fallback");
            if(!c.Snapshot().Equals(d.Snapshot())) {
                foreach(var f in typeof(CpuContext).GetFields())
                    if(f.FieldType==typeof(uint)&&!Equals(f.GetValue(c),f.GetValue(d)))
                        Console.WriteLine($"{name} #{i} {f.Name} expected {f.GetValue(c):x8} actual {f.GetValue(d):x8}");
                throw new Exception(name+" registers");
            }
            if(!x.Scratchpad.SequenceEqual(y.Scratchpad)||!Same(a,0x900)||!Same(b,0x900)||!Same(sp,0x200)||!Same(0x8013f310,36)||!Same(0x8010d97c,20))
                throw new Exception(name+" memory "+i);
        }
        Console.WriteLine(name+" matched 4096 original states");
    }
    static void TestBinding<T>(MethodInfo method, int offset) where T : unmanaged {
        const BindingFlags flags=BindingFlags.Static|BindingFlags.NonPublic;
        var load=method.CreateDelegate<Func<PSMemory,uint,T>>();
        var store=method.DeclaringType.GetMethod("Write"+method.Name.Substring(4),flags)
            .CreateDelegate<Action<PSMemory,uint,T>>();
        uint off=(uint)offset;
        // Include a mirrored address, an unaligned record, scratchpad and
        // a valid field at the very end of RAM where the record may not fit.
        foreach(uint addr in new[]{a, a+1, a+0x20200000u, 0x801ffffcu-off, 0x1f800050u-off}) {
            uint target=addr+off;
            uint initial=Next(), update=Next();
            Put(target,initial);
            uint read=Convert.ToUInt32(load(x,addr));
            uint expected=typeof(T)==typeof(uint)?initial:typeof(T)==typeof(ushort)?(ushort)initial:(byte)initial;
            if (read!=expected) throw new Exception("load "+method.Name);
            if(typeof(T)==typeof(uint)) x.WriteU32(target,update);
            else if(typeof(T)==typeof(ushort)) x.WriteU16(target,(ushort)update);
            else x.WriteU8(target,(byte)update);
            uint mask=typeof(T)==typeof(uint)?uint.MaxValue:typeof(T)==typeof(ushort)?65535u:255u;
            store(y,addr,(T)Convert.ChangeType(update & mask,typeof(T)));
            if(x.ReadU32(target)!=y.ReadU32(target)) throw new Exception("store "+method.Name);
        }
    }

    static void VerifyBindings() {
        var lib=typeof(nfs4_nfs4).Assembly;
        var state=lib.GetType("Recompiled.SimulationState",true);
        const BindingFlags flags=BindingFlags.Static|BindingFlags.NonPublic;
        int count=0;
        foreach(var read in state.GetMethods(flags)) {
            int split=read.Name.IndexOf('_');
            if (!read.Name.StartsWith("Read") || split<0) continue;
            var record=lib.GetType("Recompiled."+read.Name.Substring(4,split-4)+"Record",true);
            string field=read.Name.Substring(split+1);
            int offset=(int)System.Runtime.InteropServices.Marshal.OffsetOf(record,field);
            if(read.ReturnType==typeof(uint)) TestBinding<uint>(read,offset);
            else if(read.ReturnType==typeof(ushort)) TestBinding<ushort>(read,offset);
            else if(read.ReturnType==typeof(byte)) TestBinding<byte>(read,offset);
            else throw new Exception("Unsupported field type");
            ++count;
        }
        if(count==0) throw new Exception("No simulation bindings found");
        foreach(string side in new[]{"Left","Right"}) {
            var read=state.GetMethod("ReadWord"+side,flags).CreateDelegate<Func<PSMemory,uint,uint,uint>>();
            var write=state.GetMethod("WriteWord"+side,flags).CreateDelegate<Action<PSMemory,uint,uint>>();
            for(uint i=0;i<256;i++) {
                uint addr=a+(i & 3), v=Next();
                Put(a,Next());
                if(read(y,v,addr)!=(side=="Left"?x.ReadWordLeft(v,addr):x.ReadWordRight(v,addr)))throw new Exception("packed read");
                write(y,addr,v);
                if(side=="Left")x.WriteWordLeft(addr,v);else x.WriteWordRight(addr,v);
                if(x.ReadU32(a)!=y.ReadU32(a))throw new Exception("packed write");
            }
        }
        Console.WriteLine($"{count} native fields passed five address cases each, plus 512 packed transfers");
    }

    static void Main(){
        VerifyBindings();
        Compare("PartTransform",(c,mem)=>nfs4_nfs4.transform_Orig(c,mem));
        TESTS
    }
    REFS
}
'''
(root/'build/pc-simulation-checks.cs').write_text(code.replace('TESTS','\n'.join(tests)).replace('REFS','\n'.join(refs)),encoding='utf8')

