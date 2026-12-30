"""Compile the scalar car callbacks into isolated, bounded transactions.

Use the same fixed-point expressions as the disc translation. No generated
job may dispatch into the game, poll devices, update PGXP or render. Abort a
job on a path requiring one of those operations and retry it on the game CPU.
"""
import re

ROOTS = {
    'func_800ACDF8': 0x800acdf8,
    'AIPhysic_Main__FP8Car_tObj': 0x8006a384,
    'Newton_ApplyTheLawOfGravity__FP13BO_tNewtonObj': 0x800a41d8,
    'Newton_QDUpdateVel__FP13BO_tNewtonObj': 0x800a2974,
    'Newton_UpdateRoadInfo__FP13BO_tNewtonObj': 0x800a2074,
}
# These edges leave the car simulation (audio, reset, logging, or sections
# following a return in the original code). They are never speculated.
BARRIERS = {'initlinkmode','iSNDtimeremaining','memset','sprintf','SetSp','blockmove'}
BARRIER_PREFIXES=('Cars_ResetCollidedCars','AILife_Reencarnate','Newton_SetInitial',
                  'R3DCar_', 'func_800E', '__', 'Audio', 'SetupBlockade', 'HandleSpeech',
                  'CheckForNewLevel', 'HandlePullOver', 'MaintainAvailableCops', 'CleanupBlockaders',
                  'CheckIfABlockadeCanBeSetup', 'SetMurderMode')
DECISIONS='AIHigh_Execute__Fv'
VIRTUAL=('HighExecute__15AIHigh_Opponent','HighExecute__14AIHigh_Traffic',
         'TestForRelease__17AIState_Purgatory','Execute__17AIState_Purgatory',
         'Execute__12AIState_Idle','Execute__14AIState_Normal','Execute__14AIState_Cruise',
         'Execute__21AIState_RovingTraffic','TestForRelease__21AIState_RovingTraffic')
REGS = 'At V0 V1 A0 A1 A2 A3 T0 T1 T2 T3 T4 T5 T6 T7 S0 S1 S2 S3 S4 S5 S6 S7 T8 T9 K0 K1 GP SP FP RA HI LO'.split()
BITS = {reg:1<<i for i,reg in enumerate(REGS)}
CALL = re.compile(r'\bnfs4_(\w+)\(c, m\);')

def registers(body):
    """Reduce register dependencies to masks per straight-line region."""
    out,region=[],[]
    incoming=written=0
    def flush():
        nonlocal incoming,written
        if incoming or written:
            out.append(f'        m.access(0x{incoming:x}ULL,0x{written:x}ULL);')
        out.extend(region)
        region.clear()
        incoming=written=0
    for line in body.splitlines():
        line=line.rstrip()
        if not line: continue
        branch=line.strip().startswith(('if ', '}', 'L8', 'case ', 'default:', 'switch ', 'goto ', 'return', 'nfs4_', 'Interrupts_', 'Bios_'))
        if branch: flush()
        # A checked division conditionally updates HI/LO. Reject an
        # exceptional divisor before declaring the registers written.
        if 'if (_t != 0u)' in line:
            divisor=re.search(r'auto _t = ([^;]+);',line)[1]
            region.append('        if(!('+divisor+'))return false;')
        for statement in line.split(';'):
            writes=[]
            for match in re.finditer(r'\bc\.(\w+)(\s*=(?!=))?',statement):
                bit=BITS[match[1]]
                if match[2]:writes.append(bit)
                elif not written&bit:incoming |= bit
            for bit in writes:written |= bit
        region.append(line)
        if branch:flush()
    flush()
    return '\n'.join(out)

# Fold hot fixed-point loops. Preserve all temporary outputs and the exact
# poll cost. Exceptional divisors use the original controller.
MATH={
'fixedmult': '''
        const int64_t product=int64_t(int32_t(c.A0))*int32_t(c.A1);
        c.LO=u32(product);
        c.HI=u32(uint64_t(product)>>32);
        c.T0=c.LO+0x8000u;
        c.T1=c.HI+(c.T0<0x8000u);
        c.T2=c.T0>>16;
        c.T3=c.T1<<16;
        c.V0=c.T2|c.T3;
''',
'rdiv': '''
        const auto x=int32_t(c.A0)<0?0u-c.A0:c.A0;
        const auto y=int32_t(c.A1)<0?0u-c.A1:c.A1;
        if (!y||y>0x40000000u)return false;
        m.polls+=16;
        const auto scaled=uint64_t(x)<<16;
        const auto q=scaled/y;
        c.T0=0u-((c.A0^c.A1)>>31);
        c.T1=1;
        c.T2=1;
        c.T3=1-(u32(q)&1);
        c.LO=u32(q>>16);
        c.HI=x-c.LO*y;
        c.A0=(u32(scaled)-u32(q)*y)<<1;
        c.A1=y;
        c.V0=(u32(q)^c.T0)-c.T0;
''',
'divu64': '''
        if (c.A1>=c.A2||c.A2>0x80000000u)return false;
        m.polls+=32;
        const auto dividend=(uint64_t(c.A1)<<32)|c.A0;
        c.V0=u32(dividend/c.A2);
        c.A1=u32(dividend-uint64_t(c.V0)*c.A2);
        c.T2=c.A0&1u;
        c.A0=0;
        c.T1=0xffffffffu;
        c.T3=1u-(c.V0&1u);
''',
'fixedsqrt': '''
        c.T1=0x80000000u;
        if (!c.A0){
            c.V0=0;
            return true;
        }
        const unsigned zeros=__builtin_clz(c.A0);
        m.polls+=zeros+1;
        const u32 entry=0x80124858u-4*zeros;
        c.T2=0x80000000u>>zeros;
        c.T3=m.ReadU32(entry);
        c.T4=m.ReadU32(entry+0x84u);
        const int64_t product=int64_t(int32_t(c.A0))*int32_t(c.T3);
        c.LO=u32(product);
        c.HI=u32(uint64_t(product)>>32);
        c.T0=c.LO>>16;
        c.T1=c.HI<<16;
        c.V0=(c.T0|c.T1)+c.T4;
''',
}

def generate(bodies,entries):
    if any((addr,'nfs4_'+name) not in entries for name,addr in ROOTS.items()):
        raise ValueError('Vehicle scheduler addresses changed')
    jobs={}
    def visit(name):
        if name in jobs or name in BARRIERS or name.startswith(BARRIER_PREFIXES):return
        body=bodies[name]
        # The controller, including replay input and recovery, must run
        # exactly once on the owner thread before the tire forces.
        if name=='func_800ACDF8':
            _,body=body.split('nfs4_Physics_RampCarControlValues__FP8Car_tObj(c, m);')
        if name==DECISIONS:
            # One complete loop iteration including the eligibility test.
            # The parent retains the prologue, last count test and epilogue.
            body=body.split('L8005BA2C: ;')[1].split('L8005BAEC: ;')[0]
            if body.count('Dispatcher_Call(c, m, c.V0);')!=1 or body.count('goto L8005BA2C;')!=1:
                raise ValueError('AI loop changed')
            body=body.replace('goto L8005BA2C;','return;')
        if body.count('mem.WriteU32(')!=body.count('PgxpCpu_Sw('):
            raise ValueError('Unexpected scalar store in '+name)
        if name in MATH:
            jobs[name]=registers(MATH[name])
            return
        jobs[name]=None
        for child in CALL.findall(body):visit(child)
        body=re.sub(r'(?:if \(Pgxp_CpuTracking\) )?PgxpCpu_\w+\([^;]*\);','',body)
        body=body.replace('auto& mem = m;', '')
        # Remove shadow operands that are used only for precision tracking.
        body=re.sub(r'auto _v = [^;]+; (?=[^{}\n]*\})',lambda x:x[0] if '_v' in x.string[x.end():x.string.index('}',x.end())] else '',body)
        body=body.replace('mem.','m.')
        calls=set(re.findall(r'\b(\w+)\(',body))
        bad={f for f in calls if not f.startswith('nfs4_')} - {
            'ReadU8','ReadU16','ReadU32','WriteU8','WriteU16','WriteU32',
            'Interrupts_Poll','Dispatcher_Call','Bios_Break'}
        if bad or 'Pgxp' in body:raise ValueError((name,bad))
        body=registers(body).replace('return;', 'return true;')
        if name==DECISIONS:
            body=body.replace('goto L8005BAEC;','return false;')
        if name in (DECISIONS,'HighExecute__14AIHigh_Traffic','StateExecute__12AIState_Base'):
            high='true' if name==DECISIONS else 'false'
            body=body.replace('Dispatcher_Call(c, m, c.V0);',f'if(!behavior(c,m,c.V0,{high}))return false;')
        body=re.sub(r'(Dispatcher_Call|Bios_Break)\([^;]*\);','return false;',body)
        body=body.replace('Interrupts_Poll(c, m);','if(!m.poll())return false;')
        def call(match):
            fun=match[1]
            return ('if(!step_'+fun+'(c,m))return false;' if fun in jobs else 'return false;')
        body=CALL.sub(call,body)
        if 'nfs4_' in body:raise ValueError('Unhandled car call '+name)
        jobs[name]=body
    for name in ROOTS:visit(name)
    visit(DECISIONS)
    for name in VIRTUAL:visit(name)
    def signature(name):
        return f'static bool step_{name}(Cpu& c, Lane& m)'
    lines=['#include "vehicle_step.hpp"','namespace nfs4vita::vehicles {']
    lines.extend(signature(n)+';' for n in jobs)
    lines+=['static bool behavior(Cpu& c,Lane& m,u32 callback,bool high){','    switch(callback){']
    addresses={name:addr for addr,name in entries}
    for name in VIRTUAL:
        addr=addresses['nfs4_'+name]
        # State dispatch cannot recursively enter a high-level controller.
        gate='if(high)return false;'
        if name.startswith('HighExecute'):
            counter='traffic' if 'Traffic' in name else 'opponents'
            gate=f'if(!high)return false;++m.{counter};'
        lines.append(f'    case 0x{addr:x}u:{gate}return step_{name}(c,m);')
    lines+=['    default:return false;','    }','}']
    for n,body in jobs.items():
        lines.extend([signature(n)+' {',body,'    return true;','}'])
    lines.extend(['bool simulate(Cpu& c,Lane& m,u32 callback){','    switch(callback){'])
    lines.append(f'    case 0x8005ba2cu:return step_{DECISIONS}(c,m);')
    for n,addr in ROOTS.items():lines.append(f'    case 0x{addr:x}u:return step_{n}(c,m);')
    lines.extend(['    default:return false;','    }','}','}'])
    return '\n'.join(lines)+'\n'

