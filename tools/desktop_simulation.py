"""Generate native record layouts and complete desktop simulation modules."""
import hashlib
import re

KERNELS = {
    # Name, first and past-last statement in the unmodified method, digest
    'Newton_FindGroundElevationAndNormal__FP13BO_tNewtonObjP8coorddef': ('Contacts', 13, 125, 'e9373a138386e124'),
    'Newton_ApplyTheLawOfGravity__FP13BO_tNewtonObj': ('Gravity', 53, 96, '3ece2efcacb10bf7'),
    'Newton_QDUpdateRot64Hz__FP13BO_tNewtonObj': ('Rotate64', 10, 34, '246999571f60bd90'),
    'Newton_QDUpdateRot32Hz__FP13BO_tNewtonObj': ('Rotate32', 14, 38, '951bb4d573d8bfb9'),
    'Physics_CalculateTireForces__FP8Car_tObjP23Physics_tWheelAccStruct': ('TireLimit', 26, 83, 'c9b003297fb17a67'),
    'Newton_LimitAngularVelocity__FP13BO_tNewtonObj': ('LimitSpin', 1, 50, '8d51e38f2dfe9dfc'),
    'Collide_LimitAngularVel__FP13BO_tNewtonObj': ('LimitImpact', 1, 91, 'a16bfb75c2ffef62'),
    'Collide_CheckMeForCollisions__FP13BO_tNewtonObj': ('Overlapping', 362, 413, '2676aab97bb643d6'),
    'Collide_TestObjectVertices__FP13BO_tNewtonObjT0P8coorddefT2': ('CollisionAxes', 18, 512, 'b0f851bd75a32141'),
    'AIPhysic_CalculateRampedDesiredLatPos__FP8Car_tObj9eRampType': ('Steer', 17, 85, '90f9431ac05e970f'),
    'AIPhysic_CheckDesiredDirection__FP8Car_tObj': ('Direction', 1, 21, 'd7a3486303c730ba'),
    'AI_ChooseBestLane__FP8Car_tObj': ('ChooseLane', 1, 49, 'd39c415034502063'),
}

# Unidentified fields retain their offset rather than guessing their meaning.
WORDS = {
    0x00: 'Index', 0x8c: 'Schedule', 0x94: 'GravityScale',
    0x12c: 'GroundAlignment', 0x140: 'Radius', 0x180: 'GroundHeight',
    0x188: 'GroundValue', 0x190: 'Contact', 0x19c: 'ContactDelay', 0x1bc: 'ContactFlags',
    0x260: 'Flags', 0x464: 'Specs', 0x550: 'Direction', 0x554: 'DesiredDirection',
    0x558: 'DesiredLateral', 0x568: 'Speed', 0x574: 'Lateral',
    0x6c4: 'Lane', 0x704: 'LateralVelocity', 0x718: 'SteeringTarget',
    0x744: 'WipeoutTimer', 0x75c: 'ScheduleFlags',
}
for offset, label in [(0xa0,'Position'), (0xac,'Velocity'), (0xf0,'Right'), (0xfc,'Up'),
                      (0x108,'Forward'), (0x114,'Angular'), (0x134,'Extent'), (0x144,'RoadRight'),
                      (0x418,'LocalVelocity'), (0x424,'LocalAngular')]:
    for i, axis in enumerate('XYZ'):
        WORDS[offset+4*i] = label + axis

TYPES = {8:'byte', 16:'ushort', 32:'uint'}
HEADER = re.compile(r'    public static void (\w+)_Orig\(CpuContext c, IMemory m\)\n    \{\n(.*?)\n    }', re.S)
CALL = '#if NFS4_DESKTOP_RENDERER\n        if (Nfs4Port.DesktopVehicles.Enabled(m)) { Sim_%s(c, m); return; }\n#endif\n'


def field(bits, off):
    if bits == 32 and off in WORDS:
        return WORDS[off]
    if bits == 8 and off == 0x91:
        return 'Active'
    if bits == 8 and off == 0x442:
        return 'Gear'
    return ('Body' if off < 0x200 else 'Drive' if off < 0x500 else 'Driver') + f'{bits}_{off:03X}'


# Named module boundaries include the anonymous tick callbacks and C++ virtual
# methods between symbols. The end symbol is exclusive.
MODULES = (
    ('AI', 'AI_CarAvoidance__', 'Anim_Restart__'),
    ('Road', 'BWorldSm_Init__', 'EulerToMat__'),
    ('Vehicle', 'Cars_DoGravityEffectsOnAcc__', 'Clock_MasterInterruptHandler__'),
    ('Collision', 'CHECK_CENTER_VERTEX_WITH_DIRS__', 'IsNumChar__'),
    ('Vector', 'Math_DistXZ__', '__14tPauseMenuDefs'),
    ('Body', 'Newton_AddDamageZone__', 'Nfs2_SystemNLibStartUp__'),
    ('Object', 'CalcObjYawAngle__', '__15ObjectMultiAnimP'),
    ('Physics', 'Physics_InitCarSpecs__', 'R3DCar_ChangeTrafficColor__'),
    ('Schedule', 'Sched_ExecuteCheck__', 'Sim_ProcessPause__'),
)


def simulation_modules(names):
    def start(prefix):
        index, = (i for i, n in enumerate(names) if n.startswith(prefix))
        return index
    modules = {}
    for domain, first, stop in MODULES:
        group = names[start(first):start(stop)]
        if not group:
            raise ValueError('Missing simulation module: ' + domain)
        modules.update(dict.fromkeys(group, domain))
    for name in names:
        if name.startswith(('Control_Human__', 'Stats_', 'Force_Update__', 'Force_IsForceOn__')):
            modules[name] = 'Vehicle'
        if name.startswith(('AI', 'Newton_', 'Netwon_', 'Cars_', 'Car_', 'Physics_', 'Collide_', 'CHECK_')) and name not in modules:
            raise ValueError('Unbound simulation procedure: ' + name)
    return modules


def layout_name(layout, bits, offset):
    if layout == 'Vehicle':
        return field(bits, offset)
    known = {
        ('Vehicle', 32, 0x188): 'GroundValue',
        ('Race', 32, 0x50): 'SteerStep', ('Race', 32, 0xd9c): 'Traction',
        ('Word', 32, 0): 'Bits', ('Setup', 32, 0): 'Mode', ('Setup', 32, 0x38): 'Options',
        ('Wheel', 32, 0): 'Requested', ('Wheel', 32, 0x18): 'Longitudinal',
    }
    return known.get((layout, bits, offset), f'Value{bits}_{offset:03X}')


# Entries used by the hand-written kernels in addition to the generated code.
CORE_FIELDS = {
    'Vehicle': {(8, 0x91), (8, 0x442)} | {(32, i) for i in WORDS} | {(32, 0x188)},
    'Race': {(32, 0x50), (32, 0xd9c)}, 'Frame': {(32, 0x50), (32, 0x54)},
    'Setup': {(32, 0), (32, 0x38)}, 'Wheel': {(32, 0), (32, 0x18)},
    'Word': {(32, 0)},
}
# All compiler-generated address expressions are register relative. Reject
# unknown syntax, including packed copies, instead of silently missing a site.
ACCESS = re.compile(r'mem\.(Read|Write)U(8|16|32)\((?:\(c\.(\w+) ([+-]) 0x([0-9A-F]+)u\)|c\.(\w+))(\)|, [^;]+?\);)')


def bind_statements(domain, name, body, layouts, counts):
    # Indirect objects can change at any call, even when the register name
    # stays the same. Bind the current base, never a cached first argument.
    car_args = set()
    if re.search(r'__FP(?:8Car_tObj|13BO_tNewtonObj)', name) or name == 'func_800ACDF8':
        car_args.add('A0')
        if re.search(r'__FP(?:8Car_tObj|13BO_tNewtonObj)T0', name):
            car_args.add('A1')
    aliases = dict(re.findall(r'c\.(S\d|FP|A[23]|T\d) = c\.(A[01]);', body))
    car_regs = car_args | {r for r, a in aliases.items() if a in car_args}
    wheel_regs = {'A1'} | {r for r, a in aliases.items() if a == 'A1'}
    wheel = 'P8Car_tObjP23Physics_tWheelAccStruct' in name

    def bind(op):
        action, width, reg, sign, hexoff, plain, tail = op.groups()
        reg = reg or plain
        base = f'c.{reg}'
        off = int(hexoff or '0', 16) * (-1 if sign == '-' else 1)
        bits = int(width)
        if (action == 'Read') != (tail == ')'):
            raise ValueError(f'Unrecognized access in {name}: {op[0]}')
        if off < 0 or off >= 0x900 and reg != 'GP':
            # Absolute and table references use a signed displacement. Keep
            # the page base in the address, and the byte within it in the layout.
            delta, off = divmod(off, 256)
            base += f' {"+" if delta >= 0 else "-"} 0x{abs(delta)*256:x}u'
            layout = 'Table'
        elif reg == 'GP':
            layout = 'Race'
        elif reg == 'SP':
            layout = 'Frame'
        elif wheel and reg in wheel_regs:
            layout = 'Wheel'
        elif reg in car_regs:
            layout = 'Vehicle'
        else:
            layout = domain + 'Data'
        layouts.setdefault(layout, set()).add((bits, off))
        counts[action] += 1
        key = layout_name(layout, bits, off)
        return f'SimulationState.{action}{layout}_{key}(mem, {base}{tail}'

    result = ACCESS.sub(bind, body)
    result, packed = re.subn(r'mem\.((?:Read|Write)Word(?:Left|Right))\(', r'SimulationState.\1(mem, ', result)
    counts['Packed'] += packed
    if re.search(r'\b(?:mem|m)\.\w+', result):
        raise ValueError('Unbound memory access in ' + name)
    return result


def emit_record(layouts):
    structs, ops = [], []
    for kind, fields in sorted(layouts.items()):
        record = kind + 'Record'
        structs += ['[StructLayout(LayoutKind.Explicit, Pack = 1)]', f'internal struct {record}', '{']
        for bits, offset in sorted(fields, key=lambda f:(f[1], f[0])):
            prop = layout_name(kind, bits, offset)
            typ = TYPES[bits]
            structs.append(f'    [FieldOffset(0x{offset:x})] public {typ} {prop};')
            addr = f'address + 0x{offset:x}u'
            key = kind + '_' + prop
            ops.extend([
                '    [MethodImpl(MethodImplOptions.AggressiveInlining)]',
                f'    internal static {typ} Read{key}(PSMemory mem, uint address)',
                '    {',
                f'        var record = mem.BindSimulation<{record}>(address);',
                f'        return record.Mapped ? record.Data.{prop} : Load{bits}(mem, {addr});',
                '    }',
                '    [MethodImpl(MethodImplOptions.AggressiveInlining)]',
                f'    internal static void Write{key}(PSMemory mem, uint address, {typ} value)',
                '    {',
                f'        var record = mem.BindSimulation<{record}>(address);',
                f'        if (record.Mapped) record.Store(in record.Data.{prop}, value);',
                f'        else Store{bits}(mem, {addr}, value);',
                '    }',
            ])
        structs.append('}')
    return '\n'.join([*structs, 'internal static partial class SimulationState', '{', *ops, '}'])



def results_audio(source):
    """Yield at the two audio retry edges when resetting into race results."""
    prefix = 'Nfs4Port.ResultsAudio.'
    changes = {
        'func_800775EC': ('8980ec6323e83729', {
            12: 'if (@Begin(mem)) goto ResumeSounds;',
            51: 'ResumeSounds: ;\n        if (!@Engines) goto L800777EC;',
            85: 'if (@DeferEngines(c.S1)) goto L800777EC;',
            139: 'if (@DeferEngines(c.S1)) goto L800777EC;',
            186: 'if (!@Track) goto L800778D4;',
            188: 'if (@Resuming) goto L800778D4;',
            # Music playback has already started. The normal audio thread can
            # fill the buffer while the score screen is running.
            203: 'if (@Active) goto L800778BC;',
            261: '@End();',
        }),
        'AudioTrk_PreLoad__Fv': ('d9d556b5625a9d40', {
            133: 'if (@DeferTrack(c.S3)) goto L8007DE9C;',
        }),
        'Hud_RenderStatsView__Fv': ('3136f32e94d44871', {1: '@Pump(c, mem);'}),
    }
    for name, (digest, edits) in changes.items():
        header = f'    public static void {name}_Orig(CpuContext c, IMemory m)\n    {{\n'
        start = source.index(header) + len(header)
        end = source.index('\n    }', start)
        raw = re.sub(r'#if NFS4_DESKTOP_RENDERER\n        // results audio\n.*?#endif\n', '',
                     source[start:end], flags=re.S)
        if hashlib.sha256(raw.encode()).hexdigest()[:16] != digest:
            raise ValueError('Results audio method changed: ' + name)
        lines = raw.splitlines()
        for index, code in sorted(edits.items(), reverse=True):
            lines.insert(index, '#if NFS4_DESKTOP_RENDERER\n        // results audio\n        ' +
                         code.replace('@', prefix) + '\n#endif')
        source = source[:start] + '\n'.join(lines) + source[end:]
    return source


def generate(source, dest, log):
    source = results_audio(source)
    layouts = {name: set(fields) for name, fields in CORE_FIELDS.items()}
    methods, found = [], set()
    modules = simulation_modules([name for name, _ in HEADER.findall(source)])
    counts = {'Read':0, 'Write':0, 'Packed':0}
    totals = {}
    slot, = re.findall(r'public static void fixedmult\(CpuContext c, IMemory m\)\s*{\s*var hook = __HookSlots\[(\d+)]', source)

    def one(match):
        name, original = match.groups()
        if name not in modules:
            return match[0]
        domain = modules[name]
        call = CALL % name
        original = original.removeprefix(call)
        if not re.search(r'\b(?:mem|m)\.\w+', original):
            return match[0]
        if not original.startswith('        var mem = (PSMemory)m;'):
            raise ValueError('Unexpected prologue: ' + name)
        body = original.splitlines()
        if name in KERNELS:
            kernel, first, last, expected = KERNELS[name]
            reference = '\n'.join(x.strip() for x in body[first:last])
            if hashlib.sha256(reference.encode()).hexdigest()[:16] != expected:
                raise ValueError('Changed simulation kernel: ' + kernel)
            found.add(name)
            condition = f'Nfs4Port.DesktopVehicles.Accepted(Nfs4Port.DesktopVehicles.{kernel}(c, mem), "{kernel}")'
            if 'nfs4_nfs4.fixedmult(' in reference:
                condition = f'__HookSlots[{slot}] == null && ' + condition
            if last == len(body):
                action = 'return;'
            else:
                action = f'goto {kernel}Done;'
                body.insert(last, f'        {kernel}Done: ;')
            if kernel == 'Overlapping':
                action = '{ if (c.V0 == 0) goto L80092960; ' + action + ' }'
            body.insert(first, f'        if ({condition}) {action}')

        translated = bind_statements(domain, name, '\n'.join(body[1:]), layouts, counts)
        methods.append('\n'.join([f'    private static void Sim_{name}(CpuContext c, IMemory m)',
                                  '    {', body[0], translated, '    }']))
        totals[domain] = totals.get(domain, 0) + 1
        return match[0][:match.start(2)-match.start()] + call + original + '\n    }'

    # This loop lives for the entire race. Compile it optimized during
    # warm-up instead of replacing the live loop on the starting grid.
    attr = "    [System.Runtime.CompilerServices.MethodImpl(System.Runtime.CompilerServices.MethodImplOptions.NoInlining)]"
    loop = "    public static void Sim_MainGameLoop__Fv_Orig(CpuContext c, IMemory m)"
    fast = attr[:-2] + " | System.Runtime.CompilerServices.MethodImplOptions.AggressiveOptimization)]"
    marker = f"#if NFS4_DESKTOP_RENDERER\n{fast}\n#else\n{attr}\n#endif\n{loop}"
    if marker not in source:
        if source.count(attr + "\n" + loop) != 1:
            raise ValueError('Simulation loop has changed')
        source = source.replace(attr + "\n" + loop, marker)
    source = HEADER.sub(one, source)
    if found != set(KERNELS):
        raise ValueError('Missing simulation routines: ' + str(set(KERNELS) - found))
    dest.write_text('\n'.join(['// Generated by tools/desktop_simulation.py', '#if NFS4_DESKTOP_RENDERER',
                              'using RecompOne.Runtime.Context;', 'using RecompOne.Runtime.Memory;',
                              'using RecompOne.Runtime.Dispatch;', 'using System.Runtime.CompilerServices;',
                              'using System.Runtime.InteropServices;', 'namespace Recompiled;', emit_record(layouts),
                              'public static partial class nfs4_nfs4', '{', *methods, '}', '#endif', '']), encoding='utf-8')
    log.append(f'Desktop simulation: {totals}, {sum(map(len, layouts.values()))} typed fields, {len(found)} kernels')
    log.append(f'Desktop state: {len(methods)} methods with data / {len(modules)} selected, {counts}')
    return source

