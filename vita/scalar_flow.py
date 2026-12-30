"""Remove redundant projected-register work inside straight-line guest code."""
import re

HOOK=re.compile(r'if \(Pgxp_CpuTracking\) PgxpCpu_(\w+)\(([^;]*)\);')
UNARY={'Move','Addi','Andi','Ori','Slti','Sltiu','Sll','Sra','Srl'}
BINARY={'Add','Sub','Bitwise','Slt','Sltu'}

# Only fold pairs with exactly the same address and value. The translated
# load using its destination as a base already snapshots load_address.
_ADDR = r'(?:c\.\w+|\(c\.\w+ [+-] 0x[\dA-F]+u\)|load_address|0x[\dA-F]+u)'
_READ = re.compile(
    r'\b(c\.\w+) = (\(u32\)\(int16_t\))?mem\.ReadU(32|16)\(('+_ADDR+r')\); '
    r'(?:if \(Pgxp_CpuTracking\) )?PgxpCpu_(Lw|Lh)\((\d+), \4, \1\);')
_WRITE = re.compile(
    r'\bmem\.WriteU32\(('+_ADDR+r'), (c\.\w+|0u)\); '
    r'if \(Pgxp_CpuTracking\) PgxpCpu_Sw\((\d+), \1, \2\);')

def fuse_tagged_access(body, hot=False):
    """Share one memory and precision operation across frequent guest accesses."""
    def load(match):
        dest,sign,width,address,hook,index=match.groups()
        if (width,hook) not in (('32','Lw'),('16','Lh')) or dest in address:
            return match[0]
        kind='int16_t' if sign else 'u'+width
        return f'{dest} = projected_cpu::read_tagged<{kind}>(mem, {address}, {index});'
    if hot:
        # Avoid a six-argument call (including two stack arguments on ARM)
        # for scalar arithmetic. Include the destination in the mask since
        # a scalar result may be replacing a projected value. Do not apply
        # this to HI/LO, GTE transfers or memory instructions.
        def scalar_guard(match):
            name=match[1]
            if name not in UNARY|BINARY:return match[0]
            indices=match[2].split(', ')[:3 if name in BINARY else 2]
            if not all(s.isdigit() and int(s)<32 for s in indices):return match[0]
            mask=sum(1<<i for i in set(map(int,indices)))
            return (f'if (__builtin_expect((projection_tags::regs.general & 0x{mask:x}u)!=0,0)) '
                    f'PgxpCpu_{name}({match[2]});')
        body=HOOK.sub(scalar_guard,body)
    body=_READ.sub(load,body)
    return _WRITE.sub(r'projected_cpu::write_tagged(mem, \1, \3, \2);',body)

def simplify(body):
    scalar={0}
    lines=[]
    for line in body.splitlines(keepends=True):
        match=HOOK.search(line)
        if not match:
            # Labels, branches, guest/native calls and partial instructions can
            # all enter with different register provenance. Start conservatively.
            if line.strip():scalar={0}
            lines.append(line)
            continue
        name=match[1]
        args=match[2].split(', ')
        if not args[0].isdigit() or len(HOOK.findall(line))!=1:
            scalar={0}
            lines.append(line)
            continue
        dest=int(args[0])
        if name in ('Sw','Sh'):
            lines.append(line)
            continue
        if name in ('Const','Lui','Invalidate'):
            result_scalar=True
        elif name in UNARY and args[1].isdigit():
            result_scalar=int(args[1]) in scalar
        elif name in BINARY and args[1].isdigit() and args[2].isdigit():
            result_scalar=int(args[1]) in scalar and int(args[2]) in scalar
        elif name in ('Lw','Lh','Mfc2','Mfhi','Mflo'):
            result_scalar=False
        else:
            scalar={0}
            lines.append(line)
            continue
        if result_scalar:
            replacement='' if dest in scalar else f'PgxpCpu_Invalidate({dest});'
            line=line[:match.start()]+replacement+line[match.end():]
            scalar.add(dest)
        elif dest:
            scalar.discard(dest)
        lines.append(line)
    return ''.join(lines)


# Keep these patterns deliberately narrower than fuse_tagged_access. Do not
# combine a load that changes the base or span a poll, a label or a branch.
_GPRS = ('Zero At V0 V1 A0 A1 A2 A3 T0 T1 T2 T3 T4 T5 T6 T7 S0 S1 S2 S3 S4 '
         'S5 S6 S7 T8 T9 K0 K1 GP SP FP RA').split()
_WORD_BASE = r'(?:\(c\.(\w+) \+ (0x[\dA-F]+)u\)|c\.(\w+))'
_WORD_READ = re.compile(r' +c\.(\w+) = projected_cpu::read_tagged<u32>\(mem, '+_WORD_BASE+r', (\d+)\);')
_WORD_WRITE = re.compile(r' +projected_cpu::write_tagged\(mem, '+_WORD_BASE+r', (\d+), c\.(\w+)\);')


def group_register_spans(body):
    output, run = [], []

    def flush():
        if not run:
            return
        original = ''.join(item[-1] for item in run)
        saving, base = run[0][:2]
        ordered = sorted(run, key=lambda item: item[2])
        indices = [item[3] for item in ordered]
        if len(run) >= 3 and (saving or len(set(indices)) == len(run)):
            args = ','.join([str(saving).lower(), *map(str, indices)])
            first = ordered[0][2]
            output.append(f'        if(!projected_cpu::register_span<{args}>(c,mem,c.{base}+0x{first:x}u)){{\n')
            output.append(original)
            output.append('        }\n')
        else:
            output.append(original)
        run.clear()

    packed_stack = False
    for line in body.splitlines(keepends=True):
        # pack_stack_runs already guarded this block. Leave its fallback alone.
        if line.startswith('        {const u32 start=c.SP+'):
            packed_stack = True
        text = line.rstrip()
        match = None if packed_stack else _WORD_READ.fullmatch(text)
        saving = False
        if match:
            reg, base, offset, plain, index = match.groups()
        elif not packed_stack and (match := _WORD_WRITE.fullmatch(text)):
            base, offset, plain, index, reg = match.groups()
            saving = True
        else:
            flush()
            output.append(line)
            if text.strip() == '}}':
                packed_stack = False
            continue
        base = base or plain
        offset, index = int(offset or '0', 16), int(index)
        if (not 0 < index < 32 or _GPRS[index] != reg or offset & 3 or
                (not saving and reg == base)):
            flush()
            output.append(line)
            continue
        if run and (run[-1][:2] != (saving, base) or len(run) == 10 or
                    abs(run[-1][2]-offset) != 4 or
                    (len(run) > 1 and 2*run[-1][2] != run[-2][2]+offset)):
            flush()
        run.append((saving, base, offset, index, line))
    flush()
    return ''.join(output)


def pack_stack_runs(body):
    """Use one bounded memory and provenance check for adjacent stack saves/restores."""
    lines=body.splitlines(keepends=True)
    store=re.compile(r'\s*mem\.WriteU32\(\(c\.SP \+ (0x[\dA-F]+)u\), c\.(\w+)\); '
                     r'if \(Pgxp_CpuTracking\) PgxpCpu_Sw\((\d+), \(c\.SP \+ \1u\), c\.\2\);\s*')
    load=re.compile(r'\s*c\.(\w+) = mem\.ReadU32\(\(c\.SP \+ (0x[\dA-F]+)u\)\); '
                    r'if \(Pgxp_CpuTracking\) PgxpCpu_Lw\((\d+), \(c\.SP \+ \2u\), c\.\1\);\s*')
    output=[]
    group=[]
    def emit():
        if not group:return
        original=''.join(v[4] for v in group)
        offsets=[v[0] for v in group]
        begin,end=min(offsets),max(offsets)
        n=len(group)
        if n<4 or len(set(offsets))!=n or end-begin!=4*(n-1) or (begin&3):
            output.append(original);group.clear();return
        saving=group[0][3]
        mask=0
        for _,_,reg,_,_ in group:mask|=1<<reg
        expr=f'c.SP+0x{begin:x}u'
        output.append(f'        {{const u32 start={expr};auto* stack=m.mapped_span(start,{n*4},{str(saving).lower()});\n')
        guard=f'!(projection_tags::regs.general&0x{mask:x}u)' if saving else f'projection_tags::scalar_words<{n}>(start)'
        output.append(f'        if(stack&&!(start&3)&&{guard}){{\n')
        for off,reg,_,_,_ in group:
            field=f'&c.{reg}';slot=f'stack+{off-begin}'
            a,b=(slot,field) if saving else (field,slot)
            output.append(f'            std::memcpy({a},{b},4);\n')
        clear=f'std::memset(&projection_tags::word(start),0,{n})' if saving else f'projection_tags::regs.general&=~0x{mask:x}u'
        output.extend([f'            {clear};\n','        }else{\n',original,'        }}\n'])
        group.clear()
    for line in lines:
        match=store.fullmatch(line)
        saving=bool(match)
        if not match:match=load.fullmatch(line)
        if not match:
            emit();output.append(line);continue
        a,b,register=match.groups()
        offset,field=(int(a,16),b) if saving else (int(b,16),a)
        if field=='SP':
            emit();output.append(line);continue
        if group and saving!=group[0][3]:emit()
        group.append((offset,field,int(register),saving,line))
    emit()
    return ''.join(output)


def fuse_order_packets(body):
    """Recognize the SDK's aligned packet allocation and shared OT linking idiom."""
    lines=body.splitlines(keepends=True)
    instructions=[line.strip().split(' if (Pgxp_CpuTracking)')[0] for line in lines]
    for i,line in enumerate(instructions):
        if i<7 or i+6>=len(lines) or not line.startswith('c.T6 = mem.ReadWordLeft('):continue
        block=instructions[i-7:i+7]
        loads=[re.fullmatch(r'c\.(\w+) = mem.ReadU32\((.*)\);',v) for v in block[:3]]
        tag=re.fullmatch(r'c.T4 = (0x[\dA-F]+u);',block[8])
        if not all(loads) or not tag:continue
        (packet,cursor),(idxreg,index),(basereg,table)=[v.groups() for v in loads]
        names={'A1':5,'A2':6,'A3':7,'S0':16,'S1':17,'S3':19,'V1':3}
        if packet not in names or (idxreg,basereg)!=('T4','T5'):continue
        amount=re.fullmatch(r'\{ auto _v = c\.'+packet+r'; c.T6 = c\.'+packet+r' \+ (0x\w+u);',block[3])
        if not amount:continue
        # Check instructions and provenance hooks before lowering the whole sequence.
        expected=[
          '{ auto _v = c.T4; c.T4 = c.T4 << 2;',
          '{ auto _s = c.T5; auto _t = c.T4; c.T5 = _s + _t;',
          f'mem.WriteU32({cursor}, c.T6);','c.T6 = mem.ReadWordLeft(c.T6, (c.T5 + 0x2u));',block[8],
          '{ auto _v = c.T6; c.T6 = c.T6 >> 8;',
          '{ auto _s = c.T6; auto _t = c.T4; c.T6 = _s | _t;',
          f'{{ auto _v = c.{packet}; c.T4 = c.{packet} << 8;',f'mem.WriteU32(c.{packet}, c.T6);',
          'mem.WriteWordLeft((c.T5 + 0x2u), c.T4);']
        if block[4:]!=expected:continue
        hooks=tuple(re.findall(r'PgxpCpu_(\w+)\(',''.join(lines[i-7:i+7])))
        if hooks!=('Lw','Lw','Lw','Addi','Sll','Add','Sw','Invalidate','Lui','Srl','Bitwise','Sll','Sw','InvalidateMem'):continue
        # Earlier assignments must not redefine the address of a later source.
        if re.search(r'c\.(?:'+packet+r'|T4|T5|T6)\b',cursor+' '+index+' '+table):continue
        mask=(1<<names[packet])|(1<<12)|(1<<13)|(1<<14)
        fast=(f'        if(build_order_packet(m,{cursor},{index},{table},{amount[1]},{tag[1]},c.{packet},c.T5,c.T6)){{\n'
              f'            c.T4=c.{packet}<<8;projection_tags::regs.general&=~0x{mask:x}u;\n'
              '        }else{\n')
        lines[i-7]=fast+lines[i-7]
        lines[i+6]+='        }\n'
    return ''.join(lines)


def group_arithmetic(body):
    """Use one incoming provenance test for long runs of pure register arithmetic."""
    output=[]
    group=[]
    allowed=UNARY|BINARY|{'Const','Lui','Invalidate'}

    def emit():
        if not group:return
        original=''.join(line for line,_,_,_ in group)
        # Keep short runs compact. simplify() will remove statically redundant hooks.
        if len(group)<4 or len(HOOK.findall(simplify(original)))<3:
            output.append(original)
        else:
            inputs=0
            written=0
            scalar_lines=[]
            for line,dest,sources,match in group:
                for src in sources:
                    if src:inputs|=(1<<src)&~written
                if dest:written|=1<<dest
                scalar_lines.append('    '+line[:match.start()]+line[match.end():])
            indent=group[0][0][:len(group[0][0])-len(group[0][0].lstrip())]
            output.append(f'{indent}if(!(projection_tags::regs.general & 0x{inputs:x}u)){{\n')
            output.extend(scalar_lines)
            output.append(f'{indent}    projection_tags::regs.general &= ~0x{written:x}u;\n')
            output.append(indent+'}else{\n')
            output.extend('    '+line for line,_,_,_ in group)
            output.append(indent+'}\n')
        group.clear()

    for line in body.splitlines(keepends=True):
        match=HOOK.search(line)
        # Memory, control-flow labels and other calls can observe architectural or
        # shadow state; only join complete, straight-line arithmetic instructions.
        pure=match and match[1] in allowed and re.match(r'\s*(?:\{ auto _[vst] = |c\.\w+ = )',line)
        if not pure or 'mem.' in line or 'Gte_' in line or line.count('PgxpCpu_')!=1:
            emit();output.append(line);continue
        args=match[2].split(', ')
        n=2 if match[1] in BINARY else 1 if match[1] in UNARY else 0
        if not all(a.isdigit() for a in args[:1+n]):
            emit();output.append(line);continue
        group.append((line,int(args[0]),[int(a) for a in args[1:1+n]],match))
    emit()
    return ''.join(output)
